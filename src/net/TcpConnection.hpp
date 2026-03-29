#pragma once

#include <memory>
#include <string>
#include <atomic>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "Buffer.hpp"
#include "Socket.hpp"
#include "Callbacks.hpp"

class EventLoop;
class Channel;

// 继承 enable_shared_from_this，允许在成员函数中获取自己的 shared_ptr
class TcpConnection : public std::enable_shared_from_this<TcpConnection> {
public:
    TcpConnection();
    ~TcpConnection();
    //重新初始化
    void reset(EventLoop* loop,
               const std::string& nameArg,
               int sockfd,
               const struct sockaddr_in& localAddr,
               const struct sockaddr_in& peerAddr);
    //清理方法
    void clear();
    EventLoop* getLoop() const { return loop_; }
    const std::string& name() const { return name_; }
    const struct sockaddr_in& localAddr() const { return localAddr_; }
    const struct sockaddr_in& peerAddr() const { return peerAddr_; }
    
    bool connected() const { return state_ == kConnected; }

    // 发送数据 (线程安全，用户调用)
    void send(const std::string& message);
    void send(Buffer* buf);

    // 关闭连接 (线程安全)
    void shutdown(); 
    void forceClose();

    // 设置回调
    void setConnectionCallback(const ConnectionCallback& cb) { connectionCallback_ = cb; }
    void setMessageCallback(const MessageCallback& cb) { messageCallback_ = cb; }
    void setWriteCompleteCallback(const WriteCompleteCallback& cb) { writeCompleteCallback_ = cb; }
    void setCloseCallback(const CloseCallback& cb) { closeCallback_ = cb; }

    // 供 TcpServer 调用
    void connectEstablished(); // 连接建立
    void connectDestroyed();   // 连接销毁
    int fd() const { return socket_->getFd(); } //
private:
    enum StateE { kDisconnected, kConnecting, kConnected, kDisconnecting };

    // Channel 的事件回调
    void handleRead();
    void handleWrite();
    void handleClose();
    void handleError();

    // 在 Loop 线程执行的动作
    void sendInLoop(const void* message, size_t len);
    void shutdownInLoop();
    void forceCloseInLoop();

    void setState(StateE s) { state_ = s; }
    
    EventLoop* loop_;
    std::string name_;
    std::atomic<int> state_;
    bool reading_;

    // 资源句柄
    std::unique_ptr<Socket> socket_;
    std::unique_ptr<Channel> channel_;

    struct sockaddr_in localAddr_;
    struct sockaddr_in peerAddr_;

    // 缓冲区
    Buffer inputBuffer_;
    Buffer outputBuffer_;

    // 业务回调
    ConnectionCallback connectionCallback_;
    MessageCallback messageCallback_;
    WriteCompleteCallback writeCompleteCallback_;
    CloseCallback closeCallback_;
};