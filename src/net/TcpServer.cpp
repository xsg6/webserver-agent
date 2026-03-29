#include "TcpServer.hpp"
#include "logger.hpp"
#include "InetAddress.hpp" 
#include"TslObjectPool.hpp"
#include <cstring>
#include <netinet/in.h>

// [MOD] 构造函数适配 HttpServer 的调用方式
TcpServer::TcpServer(EventLoop* loop, const InetAddress& listenAddr, const std::string& nameArg)
    : loop_(loop),
      name_(nameArg),               // 初始化名字
      ipPort_(listenAddr.toIpPort()), // 保存 IP:Port 字符串
      // [FIX] 调整初始化顺序，匹配头文件声明顺序 (serverSocket -> serverChannel -> started -> nextConnId)
      serverSocket_(new Socket()),
      serverChannel_(nullptr),
      started_(false),
      nextConnId_(1)
{
    // 配置监听 Socket
    if (!serverSocket_->setReuseAddr()) {
        AsyncLogger::getInstance().error("TcpServer::setReuseAddr failed");
    }
    
    // [MOD] 使用传入的 InetAddress 进行绑定
    if (!serverSocket_->bind(listenAddr.toIp(), listenAddr.toPort())) {
        AsyncLogger::getInstance().error("TcpServer::bind failed " + listenAddr.toIpPort());
    }
    
    if (!serverSocket_->listen()) {
        AsyncLogger::getInstance().error("TcpServer::listen failed");
    }
    
    serverSocket_->setNonBlocking();

    // 注册到 EventLoop
    serverChannel_.reset(new Channel(loop, serverSocket_->getFd()));
    serverChannel_->setReadCallback(std::bind(&TcpServer::handleNewConnection, this));
    
    AsyncLogger::getInstance().info("TcpServer [" + name_ + "] created on " + ipPort_);
}

TcpServer::~TcpServer() {
    // serverSocket_ 和 serverChannel_ 智能指针会自动释放
    // Channel 析构时会自动调用 remove()，无需手动操作
}

void TcpServer::start() {
    if (!started_) {
        started_ = true;
        serverChannel_->enableReading(); // 开始监听新连接
        AsyncLogger::getInstance().info("TcpServer [" + name_ + "] started listening on " + ipPort_);
    }
}

void TcpServer::handleNewConnection() {
    while (true) {
        // 1. Accept 获取新连接
        std::unique_ptr<Socket> clientSock = serverSocket_->acceptUnique();
        if (!clientSock) {
            // accept 失败可能是惊群或资源耗尽，记录日志但不退出
            return;
        }

        // 2. 【关键】转移 FD 所有权
        // 我们从 clientSock 中拿出 fd，交给 TcpConnection 管理
        // 如果不 releaseFd，clientSock 析构时会关闭 fd
        int sockfd = clientSock->releaseFd(); 
        
        // 获取对端地址
        struct sockaddr_in peerAddr; 
        socklen_t len = sizeof(peerAddr);
        ::getpeername(sockfd, (struct sockaddr*)&peerAddr, &len);
        
        // 获取本地地址
        struct sockaddr_in localAddr;
        socklen_t len2 = sizeof(localAddr);
        ::getsockname(sockfd, (struct sockaddr*)&localAddr, &len2);

        // 3. 创建 Connection 对象
        std::string connName = name_ + "-" + std::to_string(nextConnId_++);
        AsyncLogger::getInstance().info("TcpServer::newConnection [" + name_ + "] - new connection [" + connName + "]");

        TcpConnectionPtr conn=TlsObjectPool<TcpConnection>::get(loop_, connName, sockfd, localAddr, peerAddr);
        connections_[connName] = conn;

        // 4. 设置回调
        conn->setConnectionCallback(connectionCallback_);
        conn->setMessageCallback(messageCallback_);
        conn->setWriteCompleteCallback(nullptr); // 如果需要流控，这里设置
        // 设置关闭回调：当 TcpConnection 断开时，通知 TcpServer 把它从 map 中移除
        conn->setCloseCallback(std::bind(&TcpServer::removeConnection, this, std::placeholders::_1));

        // 5. 启动连接 (注册到 epoll)
        loop_->runInLoop(std::bind(&TcpConnection::connectEstablished, conn));
    }
}

void TcpServer::removeConnection(const TcpConnectionPtr& conn) {
    loop_->runInLoop(std::bind(&TcpServer::removeConnectionInLoop, this, conn));
}

void TcpServer::removeConnectionInLoop(const TcpConnectionPtr& conn) {
    AsyncLogger::getInstance().info("TcpServer::removeConnectionInLoop [" + name_ + "] - connection " + conn->name());
    
    size_t n = connections_.erase(conn->name());
    (void)n; // 消除未使用变量警告
    
    // 延迟销毁：确保 TcpConnection 的清理工作完成
    // 这里的 conn 是 shared_ptr，出了这个函数引用计数 -1，但 bind 绑定了它到 queueInLoop，所以还是安全的
    loop_->queueInLoop(std::bind(&TcpConnection::connectDestroyed, conn));
}

void TcpServer::setThreadNum(int numThreads) {
    // 多线程 Reactor 扩展点，暂时留空
    (void)numThreads; // [FIX] 消除未使用参数警告
}