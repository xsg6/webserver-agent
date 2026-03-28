#include "HttpServer.hpp"
#include "EventLoop.hpp"
#include "logger.hpp"
#include "AIDiagnostics.hpp"
#include <iostream>

int main() {
    // 1. 初始化日志
    AsyncLogger::getInstance().init("webserver.log");
    AsyncLogger::getInstance().info("Starting WebServer System...");

    // 2. 初始化 AI 诊断客户端
    AIDiagnostics::getInstance().init();
    
    // 3. 创建 EventLoop (Reactor 核心)
    EventLoop loop;
    
    // 4. 创建 HttpServer (业务层)
    HttpServer server(&loop, 8080);
    
    // 5. 注册路由
    server.get("/", [](const HttpRequest& req, HttpResponse& resp){
        (void)req; 
        resp.status_code = 200;
        resp.setContent("<h1>Hello from Reactor Server!</h1>");
    });
    
    server.get("/hello", [](const HttpRequest& req, HttpResponse& resp){
        (void)req; 
        resp.status_code = 200;
        resp.setContent("Hello World");
    });

    server.post("/echo", [](const HttpRequest& req, HttpResponse& resp){
        (void)req; 
        resp.status_code = 200;
        resp.setContent("Echo: " + req.body);
    });

    // 6. 专门触发 AI 诊断的测试路由
    server.get("/trigger_ai", [](const HttpRequest& req, HttpResponse& resp) {
        (void)req;
        // 主动向 AI 发送风险审计任务
        AIDiagnostics::getInstance().pushTask({
            AIMsgType::RISK_AUDIT,
            "Manual AI Trigger Test",
            AsyncLogger::getInstance().getRecentLogs(20), // 附带最近的 20 条日志给大模型做上下文
            "Triggered via HTTP /trigger_ai"
        });
        
        resp.status_code = 200;
        resp.setContent("<h1>AI Diagnostic task submitted!</h1><p>Please check the terminal of ai_server or ai_diagnosis.log for results.</p>");
    });
    server.get("/test_poison", [](const HttpRequest& req, HttpResponse& resp) {
        (void)req;
        
        // 1. 故意往系统日志里疯狂写入一堆逼真的报错信息
        AsyncLogger::getInstance().error("[DB_Pool] Thread-3 FATAL ERROR: Deadlock detected while acquiring lock for Transaction ID #8848");
        AsyncLogger::getInstance().warning("[TcpConnection] FD 15 socket unexpectedly closed by peer.");
        AsyncLogger::getInstance().error("[EventLoop] epoll_wait interrupted by system signal");
        AsyncLogger::getInstance().error("[Worker] Core Dumped! Segmentation fault (core dumped) at 0x0000000000000008 in TcpConnection::handleRead()");
        
        // 2. 将最近的 20 条日志（刚好包含了上面这些报错）打包，并标记为 FAULT_ANALYSIS (故障分析) 发给 AI
        AIDiagnostics::getInstance().pushTask({
            AIMsgType::FAULT_ANALYSIS, // 注意这里改成了 FAULT_ANALYSIS，触发 C++ 专家身份
            "Production Server Crash Incident",
            AsyncLogger::getInstance().getRecentLogs(20), 
            "Triggered via HTTP /test_poison"
        });
        
        resp.status_code = 500; // 模拟服务器内部错误
        resp.setContent("<h1>500 Internal Server Error</h1><p>System crashed. AI is analyzing the core dump...</p>");
    }); 
    // 真实的 C++ 代码级 Bug 测试
    server.get("/real_bug", [](const HttpRequest& req, HttpResponse& resp) {
        (void)req;
        try {
            // 【这是真实的 Bug 代码】
            // 假设我们在解析 HTTP Header，但由于逻辑错误，试图访问越界的字符
            std::string fake_header = "Host: 127.0.0.1";
            
            // 故意访问第 99 个字符，字符串根本没这么长，这会触发底层抛出 std::out_of_range
            char c = fake_header.at(99); 
            
            resp.setContent("Success: " + std::string(1, c)); // 这行永远不会执行
            
        } catch (const std::exception& e) {
            // 1. 系统真实捕获到了异常！我们把它记录到日志里，并附带当前所在的文件名 main.cpp
            std::string err_msg = "[Exception] in main.cpp /real_bug handler: ";
            err_msg += e.what(); // e.what() 会输出真实的底层报错，比如 "basic_string::at"
            
            AsyncLogger::getInstance().error(err_msg);
            
            // 2. 召唤 AI 大脑进行抢救
            AIDiagnostics::getInstance().pushTask({
                AIMsgType::FAULT_ANALYSIS, 
                "Real Code Exception Incident",
                AsyncLogger::getInstance().getRecentLogs(20), 
                "Triggered via HTTP /real_bug"
            });
            
            resp.status_code = 500;
            resp.setContent("<h1>500 Internal Error</h1><p>Real exception caught: " + std::string(e.what()) + "</p>");
        }
    });
    server.get("/metrics", [&server](const HttpRequest& req, HttpResponse& resp) {
        (void)req;
        std::string json = "{\"total_reqs\":" + std::to_string(server.getTotalReqs()) + 
                           ", \"active_conns\":" + std::to_string(server.getActiveConns()) + "}";
        resp.status_code = 200;
        resp.setContent(json, "application/json");
    });
    // 7. 启动服务器
    server.start();
    
    // 8. 开始事件循环 (死循环，直到 quit)
    loop.loop();

    return 0;
}