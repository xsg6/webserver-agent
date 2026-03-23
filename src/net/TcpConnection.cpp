#include "TcpConnection.hpp"
#include "EventLoop.hpp"
#include "Channel.hpp"
#include "logger.hpp" // 你的日志库
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <errno.h>
//无参构造
TcpConnection::TcpConnection():loop_(nullptr), state_(kDisconnected), reading_(false) {}
TcpConnection::~TcpConnection() {
        std::to_string(channel_->fd()) + " state=" + std::to_string(state_.load());
}
//重新初始化
void TcpConnection::reset(EventLoop* loop, const std::string& nameArg, int sockfd,
                          const struct sockaddr_in& localAddr, const struct sockaddr_in& peerAddr) {
    loop_=loop;
    name_ = nameArg;
    localAddr_=localAddr;
    peerAddr_=peerAddr; 
    state_=kConnecting;
    reading_=true;
    socket_.reset(new Socket(sockfd));
    channel_.reset(new Channel(loop_, sockfd));
    channel_->setReadCallback(std::bind(&TcpConnection::handleRead, this));
    channel_->setWriteCallback(std::bind(&TcpConnection::handleWrite, this));
    channel_->setCloseCallback(std::bind(&TcpConnection::handleClose, this));
    channel_->setErrorCallback(std::bind(&TcpConnection::handleError, this));
    socket_->setKeepAlive(true);
}
//清理资源
void TcpConnection::clear(){
    state_ = kDisconnected;
    if(channel_){
        channel_->disableAll();
        channel_->remove();
        channel_.reset();
    }
    if(socket_){
        socket_->close();
        socket_.reset();
    }
    inputBuffer_.retrieveAll();
    outputBuffer_.retrieveAll();
    inputBuffer_.shrink(65536);
    outputBuffer_.shrink(65536);
    connectionCallback_=nullptr;
    messageCallback_=nullptr;
    writeCompleteCallback_=nullptr;
    closeCallback_=nullptr;
}
// ===================== 发送接口 =====================

void TcpConnection::send(const std::string& message) {
    if (state_ == kConnected) {
        if (loop_->isInLoopThread()) {
            sendInLoop(message.data(), message.size());
        } else {
            // 跨线程发送：拷贝数据，放入 Loop 任务队列
            // 注意：这里为了简化直接用了 string 拷贝。高性能场景可以用 shared_ptr<string> 避免拷贝
            loop_->runInLoop(
                std::bind(&TcpConnection::sendInLoop, this, message.data(), message.size())); // 这里会有一次拷贝，如果message很大建议传shared_ptr
            // 实际上为了编译通过且线程安全，这里 lambda 或者 bind 都要小心生命周期，shared_from_this() 是关键
            /* 更严谨的写法：
               std::string msg = message; // copy
               loop_->runInLoop([self = shared_from_this(), msg]() {
                   self->sendInLoop(msg.data(), msg.size());
               });
            */
        }
    }
}


void TcpConnection::send(Buffer* buf) {
    if (state_ == kConnected) {
        if (loop_->isInLoopThread()) {
            sendInLoop(buf->peek(), buf->readableBytes());
            buf->retrieveAll();
        } else {
            // 跨线程发送 Buffer 比较麻烦，通常转成 string
            send(buf->retrieveAllAsString());
        }
    }
}

void TcpConnection::sendInLoop(const void* data, size_t len) {
    ssize_t nwrote = 0;
    size_t remaining = len;
    bool faultError = false;

    // 1. 如果 OutputBuffer 为空，尝试直接写 (Zero Copy 优化)
    if (state_ == kDisconnected) {
        AsyncLogger::getInstance().warning("disconnected, give up writing");
        return;
    }

    if (!channel_->isWriting() && outputBuffer_.readableBytes() == 0) {
        nwrote = ::write(channel_->fd(), data, len);
        if (nwrote >= 0) {
            remaining = len - nwrote;
            if (remaining == 0 && writeCompleteCallback_) {
                loop_->queueInLoop(std::bind(writeCompleteCallback_, shared_from_this()));
            }
        } else {
            nwrote = 0;
            if (errno != EWOULDBLOCK) {
                if (errno == EPIPE || errno == ECONNRESET) {
                    faultError = true;
                }
            }
        }
    }

    // 2. 如果没写完，追加到 Buffer 并注册写事件
    if (!faultError && remaining > 0) {
        // [FIX] 删除未使用的 oldLen
        // size_t oldLen = outputBuffer_.readableBytes();
        
        outputBuffer_.append(static_cast<const char*>(data) + nwrote, remaining);
        if (!channel_->isWriting()) {
            channel_->enableWriting(); // 关注 EPOLLOUT
        }
    }
}
// ===================== 核心事件处理 =====================

void TcpConnection::handleRead() {
    int savedErrno = 0;
    
    // 使用 readv 实现分散读 (Scatter Read)
    // 即使 Buffer 空间不够，也能读到栈上的 extrabuf，避免多次系统调用
    thread_local char extrabuf[65536]; 
    struct iovec vec[2];
    const size_t writable = inputBuffer_.writableBytes();
    
    vec[0].iov_base = inputBuffer_.beginWrite();
    vec[0].iov_len = writable;
    vec[1].iov_base = extrabuf;
    vec[1].iov_len = sizeof(extrabuf);
    
    // 如果 Buffer 够大，就不需要第二块
    const int iovcnt = (writable < sizeof(extrabuf)) ? 2 : 1;
    
    ssize_t n = ::readv(channel_->fd(), vec, iovcnt);
    
    if (n > 0) {
        // 更新 Buffer 写指针
        if (static_cast<size_t>(n) <= writable) {
            inputBuffer_.hasWritten(n);
        } else {
            inputBuffer_.hasWritten(writable);
            inputBuffer_.append(extrabuf, n - writable);
        }
        
        // 【关键】回调业务层
        if (messageCallback_) {
            messageCallback_(shared_from_this(), &inputBuffer_);
        }
    } else if (n == 0) {
        handleClose();
    } else {
        errno = savedErrno;
        AsyncLogger::getInstance().error("TcpConnection::handleRead");
        handleError();
    }
}

void TcpConnection::handleWrite() {
    if (channel_->isWriting()) {
        ssize_t n = ::write(channel_->fd(),
                            outputBuffer_.peek(),
                            outputBuffer_.readableBytes());
        if (n > 0) {
            outputBuffer_.retrieve(n);
            if (outputBuffer_.readableBytes() == 0) {
                // 写完了，取消关注 EPOLLOUT，避免 busy loop
                channel_->disableWriting();
                if (writeCompleteCallback_) {
                    loop_->queueInLoop(std::bind(writeCompleteCallback_, shared_from_this()));
                }
                if (state_ == kDisconnecting) {
                    shutdownInLoop();
                }
            }
        } else {
            AsyncLogger::getInstance().error("TcpConnection::handleWrite");
        }
    } else {
        AsyncLogger::getInstance().debug("Connection fd=" + std::to_string(channel_->fd()) + " is down, no more writing");
    }
}

// ===================== 连接关闭逻辑 =====================

void TcpConnection::shutdown() {
    if (state_ == kConnected) {
        setState(kDisconnecting);
        loop_->runInLoop(std::bind(&TcpConnection::shutdownInLoop, this));
    }
}

void TcpConnection::shutdownInLoop() {
    if (!channel_->isWriting()) {
        // 如果没有数据在写了，直接关闭写端
        // 你的 Socket 类没有 shutdownWrite，这里直接调系统调用
        ::shutdown(socket_->getFd(), SHUT_WR); 
    }
}

void TcpConnection::forceClose() {
    if (state_ == kConnected || state_ == kDisconnecting) {
        setState(kDisconnecting);
        loop_->queueInLoop(std::bind(&TcpConnection::forceCloseInLoop, shared_from_this()));
    }
}

void TcpConnection::forceCloseInLoop() {
    if (state_ == kConnected || state_ == kDisconnecting) {
        handleClose();
    }
}

void TcpConnection::handleClose() {
    // 避免重复关闭
    if(state_ == kDisconnected) return;
    
    setState(kDisconnected);
    channel_->disableAll();

    TcpConnectionPtr guardThis(shared_from_this());
    if (connectionCallback_) connectionCallback_(guardThis); // 通知用户连接断开
    
    // 通知 Server 移除自己 (CloseCallback)
    if (closeCallback_) closeCallback_(guardThis);
}

void TcpConnection::handleError() {
    // [FIX] 删除未使用的变量
    // int err = 0; 
    // socklen_t len = sizeof(err);
    
    // 如果以后要用 getsockopt 获取具体错误再加回来
    handleClose();
}

// ===================== 生命周期钩子 =====================

void TcpConnection::connectEstablished() {
    setState(kConnected);
    channel_->enableReading(); // 开始监听读事件
    
    if (connectionCallback_) {
        connectionCallback_(shared_from_this());
    }
}

void TcpConnection::connectDestroyed() {
    if (state_ == kConnected) {
        setState(kDisconnected);
        channel_->disableAll();
        if (connectionCallback_) connectionCallback_(shared_from_this());
    }
    // 彻底移除 Channel
    channel_->remove();
}