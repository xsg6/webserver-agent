#ifndef HTTP_SERVER_HPP
#define HTTP_SERVER_HPP

#include <string>
#include <unordered_map>
#include <functional>
#include <memory>
#include <atomic> // 新增

#include "TcpServer.hpp" // 使用你新写的 TcpServer
#include "TcpConnection.hpp" 
#include "Buffer.hpp"
#include "EventLoop.hpp"
#include "ThreadPool.hpp"
// ===================== HTTP 请求/响应结构体 (保留) =====================
struct HttpRequest {
    std::string method;
    std::string path;
    std::string version;
    std::unordered_map<std::string, std::string> headers;
    std::string body;
    
    // 辅助函数：重置请求对象（用于 Keep-Alive 复用）
    void reset() {
        method.clear();
        path.clear();
        version.clear();
        headers.clear();
        body.clear();
    }
    //获取header
};

struct HttpResponse {
    std::string version = "HTTP/1.1";
    int status_code = 200;
    std::string status_msg = "OK";
    std::unordered_map<std::string, std::string> headers;
    std::string body;

    void setContent(const std::string& content, const std::string& type = "text/html") {
        body = content;
        headers["Content-Type"] = type;
        headers["Content-Length"] = std::to_string(body.size());
    }
    
    // 序列化为字符串
    std::string toString() const {
        std::string output;
        output.reserve(body.size() + 256);
        output += version + " " + std::to_string(status_code) + " " + status_msg + "\r\n";
        for (const auto& [key,val] : headers) {
            output += key + ": " + val + "\r\n";
        }
        output += "\r\n";
        output += body;
        return output;
    }
};

// ===================== HttpServer 类 =====================
class HttpServer {
public:
    using HandlerFunc = std::function<void(const HttpRequest&, HttpResponse&)>;
    // 构造函数增加线程数参数
    HttpServer(EventLoop* loop, int port, int threadNum = 4);
    ~HttpServer();

    // 启动服务器
    void start();

    // 路由注册接口 (保留)
    void get(const std::string& path, HandlerFunc handler);
    void post(const std::string& path, HandlerFunc handler);
    void any(const std::string& path, HandlerFunc handler);

    // 【新增】供 Agent 拉取指标的接口
    uint64_t getTotalReqs() const { return m_total_reqs.load(); }
    int getActiveConns() const { return m_active_conns.load(); }
private:
    // ===================== 回调函数 (对接 TcpServer) =====================
    // 处理新连接建立/断开
    void onConnection(const TcpConnectionPtr& conn);
    
    // 处理消息到达 (核心业务入口)
    void onMessage(const TcpConnectionPtr& conn, Buffer* buf);

    // ===================== 内部 HTTP 处理逻辑 =====================
    // 解析 HTTP (从 Buffer 中尝试解析一个完整的请求)
    // 如果解析成功返回 true，并填充 req
    bool parseHttp(Buffer* buf, HttpRequest& req);
    
    // 处理请求并生成响应
    void processRequest(const HttpRequest& req, HttpResponse& resp);

    // 查找路由
    HandlerFunc findRouteHandler(const HttpRequest& req);
    //是否保持连接
    bool shouldKeepAlive(const HttpRequest& req);
    // ===================== 成员变量 =====================
    TcpServer server_; // 核心：只持有 TcpServer，不再持有 socket/epoll
    // 【新增】原子计数器
    EventLoop* loop_; // 保存 loop 指针以供定时器使用
    std::atomic<uint64_t> m_total_reqs{0};
    std::atomic<int> m_active_conns{0};
    uint64_t m_last_total_reqs{0}; // 上一秒的请求总数
    int m_cooldown{0};             // 报警冷却倒计时
    // 【新增】独立的物理哨兵线程和运行标志
    std::thread monitorThread_;
    std::atomic<bool> isRunning_{false};
    
    // 【新增】独立线程函数
    void monitorLoop();
    // 路由表
    std::unordered_map<std::string, HandlerFunc> m_get_routes;
    std::unordered_map<std::string, HandlerFunc> m_post_routes;
    std::unordered_map<std::string, HandlerFunc> m_any_routes;
    std::unique_ptr<ThreadPool> threadPool_; // 【新增】持有线程池
};

#endif // HTTP_SERVER_HPP