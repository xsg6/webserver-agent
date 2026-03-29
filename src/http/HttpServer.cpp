#include "HttpServer.hpp"
#include "logger.hpp"
#include <iostream>
#include <sstream>
#include "InetAddress.hpp"
#include<string_view>
#include "AIDiagnostics.hpp"
// ===================== 构造与析构 =====================

HttpServer::HttpServer(EventLoop* loop, int port, int threadNum)
    : server_(loop, InetAddress(port), "HttpServer"),
      threadPool_(new ThreadPool(threadNum)),loop_(loop) // 初始化
{
    // 注册回调：把 TcpServer 的网络事件映射到 HttpServer 的业务函数
    server_.setConnectionCallback(
        std::bind(&HttpServer::onConnection, this, std::placeholders::_1));
        
    server_.setMessageCallback(
        std::bind(&HttpServer::onMessage, this, std::placeholders::_1, std::placeholders::_2));
    // 🌟 【新增】注册内部高优先级监控探针 API
    this->get("/metrics", [this](const HttpRequest& req, HttpResponse& resp) {
        // 让 C++ 在底层算好瞬时 QPS，直接喂给大模型
        uint64_t qps = this->m_total_reqs.load() - this->m_last_total_reqs;
        int conns = this->m_active_conns.load();
        
        // 组装成 JSON 格式
        std::string body = "{\"qps\": " + std::to_string(qps) + 
                           ", \"active_conns\": " + std::to_string(conns) + "}";
        resp.setContent(body, "application/json");
    });
    // 【新增】启动独立哨兵线程
    isRunning_ = true;
    monitorThread_ = std::thread(&HttpServer::monitorLoop, this);
}

HttpServer::~HttpServer() {
    // 资源由 TcpServer 自动释放
    isRunning_ = false;
    if (monitorThread_.joinable()) {
        monitorThread_.join();
    }
}

void HttpServer::start() {
    AsyncLogger::getInstance().info("HttpServer starting...");
    server_.start();
}

// ===================== 回调函数实现 =====================

// 当有新连接建立或断开时调用
void HttpServer::onConnection(const TcpConnectionPtr& conn) {
    if (conn->connected()) {
        // 【修改】显式构造 std::string，避免 "const char*" + "char*" 的指针相加错误
        m_active_conns++;
        loop_->addTimer(conn->fd(), 5000, [conn]() {
            if (conn->connected()) {
                AsyncLogger::getInstance().warning("Kick idle connection: " + conn->name());
                conn->forceClose(); // 物理清理
            }
        });
        AsyncLogger::getInstance().info(std::string("New Connection from ") + 
            inet_ntoa(conn->peerAddr().sin_addr) + ":" + 
            std::to_string(ntohs(conn->peerAddr().sin_port)));
    } else {
        m_active_conns--;
        AsyncLogger::getInstance().info("Connection disconnected: " + conn->name());
    }
}

// 修改 onMessage
void HttpServer::onMessage(const TcpConnectionPtr& conn, Buffer* buf) {
    HttpRequest req;
    // 循环解析
    while (parseHttp(buf, req)) {
        // 【关键】将耗时的业务逻辑放入线程池
        // 注意：必须捕获 conn 的 shared_ptr，保证在线程池执行时连接不被销毁
        // 注意：req 需要拷贝一份（或者移动），因为外层的 req 会被 reset
        
        threadPool_->add([this, conn, req]() { // lambda 捕获
            HttpResponse resp;
            bool keepAlive = shouldKeepAlive(req);
            
            // 1. 计算/业务处理 (在 Worker 线程执行)
            this->processRequest(req, resp);
            
            resp.headers["Connection"] = keepAlive ? "keep-alive" : "close";
            
            // 2. 发送响应 (调用 TcpConnection::send)
            // TcpConnection::send 内部通过 runInLoop 保证了线程安全
            // 所以这里可以在 Worker 线程直接调
            conn->send(resp.toString());
            
            if (!keepAlive) {
                conn->shutdown();
            }
        });
        
        req.reset();
    }
}
// ===================== 内部逻辑实现 (从旧代码迁移并净化) =====================

// 解析 HTTP：逻辑完全复用你之前的 tryParseOneRequest，但参数变了
bool HttpServer::parseHttp(Buffer* buf, HttpRequest& req) {
    const char* data = buf->peek();
    size_t len = buf->readableBytes();
    
    // 1. 找 HTTP 头结束符
    const char* crlf = "\r\n\r\n";
    auto it = std::search(data, data + len, crlf, crlf + 4);
    
    if (it == data + len) return false; // 头还没收全
    
    size_t header_len = (it - data) + 4;
    
    // 2. 解析 Header
    std::string header_part(data, header_len); 
    std::istringstream iss(header_part);
    std::string line;
    
    // 解析请求行
    if (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream line_ss(line);
        line_ss >> req.method >> req.path >> req.version;
    }

    // 解析 Headers
    while (std::getline(iss, line) && line != "\r") {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string_view sv_line(line);//将string转成string_view
            //仅做指针偏移，不做内存拷贝
            std::string_view key = sv_line.substr(0, colon);
            std::string_view val = sv_line.substr(colon + 1);
            size_t first_not_space = val.find_first_not_of(' ');
            if (first_not_space != std::string::npos) val = val.substr(first_not_space);
            req.headers.emplace(key, val);
        }
    }
    
    // 3. 解析 Body 长度
    size_t body_len = 0;
    auto cl_it = req.headers.find("Content-Length");
    if (cl_it != req.headers.end()) {
        try { body_len = std::stoul(cl_it->second); } catch (...) {}
    }
    
    // 4. 检查完整性
    if (len < header_len + body_len) return false; // Body 还没收全
    
    // 5. 提取 Body
    req.body.assign(data + header_len, body_len);
    
    // 6. 关键：消费 Buffer (移动读指针)
    buf->retrieve(header_len + body_len);
    
    return true;
}

// 业务路由处理
void HttpServer::processRequest(const HttpRequest& req, HttpResponse& resp) {
    m_total_reqs++;
    resp.version = "HTTP/1.1";
    resp.headers["Server"] = "Muduo-Like/1.0";
    
    HandlerFunc handler = findRouteHandler(req);
    if (handler) {
        handler(req, resp);
    } else {
        resp.status_code = 404;
        resp.status_msg = "Not Found";
        resp.setContent("<html><body><h1>404 Not Found</h1></body></html>");
    }
}

// 路由查找 (保持不变)
HttpServer::HandlerFunc HttpServer::findRouteHandler(const HttpRequest& req) {
    if (req.method == "GET") {
        auto it = m_get_routes.find(req.path);
        if (it != m_get_routes.end()) return it->second;
    } else if (req.method == "POST") {
        auto it = m_post_routes.find(req.path);
        if (it != m_post_routes.end()) return it->second;
    }
    auto it = m_any_routes.find(req.path);
    if (it != m_any_routes.end()) return it->second;
    return nullptr;
}

bool HttpServer::shouldKeepAlive(const HttpRequest& req) {
    auto it = req.headers.find("Connection");
    if (it != req.headers.end()) {
        std::string v = it->second;
        // 简单转小写
        std::transform(v.begin(), v.end(), v.begin(), ::tolower);
        if (v == "close") return false;
        if (v == "keep-alive") return true;
    }
    return req.version != "HTTP/1.0";
}

// 路由注册接口
void HttpServer::get(const std::string& path, HandlerFunc handler) { m_get_routes[path] = handler; }
void HttpServer::post(const std::string& path, HandlerFunc handler) { m_post_routes[path] = handler; }
void HttpServer::any(const std::string& path, HandlerFunc handler) { m_any_routes[path] = handler; }

// 3. 【全新哨兵雷达】：生产环境极简静默版
void HttpServer::monitorLoop() {
    // 启动时报个道，然后立刻进入静默潜行
    AsyncLogger::getInstance().info("🛸 [内部哨兵] 独立监控线程已启动，进入静默巡航模式...");
    
    while (isRunning_) {
        // 雷打不动沉睡 1 秒，0% CPU 损耗
        std::this_thread::sleep_for(std::chrono::seconds(1));
        
        uint64_t curr_reqs = m_total_reqs.load();
        int conns = m_active_conns.load();
        uint64_t qps = curr_reqs - m_last_total_reqs;
        m_last_total_reqs = curr_reqs;

        // 处理冷却期
        if (m_cooldown > 0) {
            // 如果活跃连接数已经掉下去了，说明系统已自愈或剔除成功
            // 此时提前结束冷却，让哨兵恢复敏锐度
            if (m_active_conns.load() < 2) { 
                m_cooldown = 0; 
                AsyncLogger::getInstance().info("🛸 [哨兵] 系统指标恢复正常，提前解除静默模式。");
            } else {
                m_cooldown--;
            }
        } 
        // 🚨 黄金法则：平时闭嘴，只有满足高危条件时才发声！
        else if (qps == 0 && conns >= 2) {
            AsyncLogger::getInstance().warning("🚨 [网关哨兵] 探测到严重拥塞 (QPS=0, 活跃连接=" + std::to_string(conns) + ")！正在跨进程唤醒 AI Agent...");
            
            AIDiagnostics::getInstance().pushTask({
                AIMsgType::FAULT_ANALYSIS,
                "Gateway Alert",
                AsyncLogger::getInstance().getRecentLogs(30),
                "【系统警报】内部哨兵探测到网络异常阻塞。请你立刻排查当前状态！" 
            });
            
            m_cooldown = 5; // 触发后，保持 5 秒静默冷却
        }
    }
}