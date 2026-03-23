#pragma once
#include <string>
#include <memory>
#include <unordered_map>
#include <functional>
#include <atomic>
#include "EventLoop.hpp"
#include "TcpConnection.hpp"
#include "Socket.hpp"
#include "Channel.hpp"
#include "InetAddress.hpp" // 【新增】需要包含这个头文件

class TcpServer {
public:
    using ConnectionCallback = std::function<void(const TcpConnectionPtr&)>;
    using MessageCallback = std::function<void(const TcpConnectionPtr&, Buffer*)>;

    // 【修改】构造函数改为接收 InetAddress 和 name
    TcpServer(EventLoop* loop, const InetAddress& listenAddr, const std::string& nameArg);
    ~TcpServer();

    void start();
    void setConnectionCallback(const ConnectionCallback& cb) { connectionCallback_ = cb; }
    void setMessageCallback(const MessageCallback& cb) { messageCallback_ = cb; }
    void setThreadNum(int numThreads);

private:
    void handleNewConnection();
    void removeConnection(const TcpConnectionPtr& conn);
    void removeConnectionInLoop(const TcpConnectionPtr& conn);

    EventLoop* loop_;
    const std::string name_; // 【新增】保存服务器名字
    const std::string ipPort_; // 【新增】保存 IP:Port 字符串
    
    std::unique_ptr<Socket> serverSocket_;
    std::unique_ptr<Channel> serverChannel_;
    std::unordered_map<std::string, TcpConnectionPtr> connections_;

    ConnectionCallback connectionCallback_;
    MessageCallback messageCallback_;

    std::atomic<bool> started_;
    int nextConnId_;
};