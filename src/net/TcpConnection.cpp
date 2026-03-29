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
            // 在当前 IO 线程，直接发送没问题，生命周期是安全的
            sendInLoop(message.data(), message.size());
        } else {
            // 🚨 跨线程发送：必须利用 lambda 的【值捕获】机制
            // 1. self = shared_from_this()：确保在排队期间，连接对象不会被销毁
            // 2. msg = message：触发 std::string 的深拷贝，把字符串实体存到堆里
            loop_->runInLoop([self = shared_from_this(), msg = message]() {
                self->sendInLoop(msg.data(), msg.size());
            });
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
    bool read_something = false; // 标记本次唤醒是否真正读到了数据

    // 【ET 模式核心改造 2】：循环 Read，直到 EAGAIN
    while (true) {
        thread_local char extrabuf[65536]; 
        struct iovec vec[2];
        const size_t writable = inputBuffer_.writableBytes();
        
        vec[0].iov_base = inputBuffer_.beginWrite();
        vec[0].iov_len = writable;
        vec[1].iov_base = extrabuf;
        vec[1].iov_len = sizeof(extrabuf);
        
        const int iovcnt = (writable < sizeof(extrabuf)) ? 2 : 1;
        
        ssize_t n = ::readv(channel_->fd(), vec, iovcnt);
        
        if (n > 0) {
            read_something = true;
            if (static_cast<size_t>(n) <= writable) {
                inputBuffer_.hasWritten(n);
            } else {
                inputBuffer_.hasWritten(writable);
                inputBuffer_.append(extrabuf, n - writable);
            }
        } else if (n == 0) {
            // 对端关闭连接
            handleClose();
            break; 
        } else {
            // n < 0，出错了
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // 完美！内核态数据被我们彻底吸干了，安全退出循环
                break; 
            }
            if (errno == EINTR) {
                continue; // 被系统信号中断，继续重试
            }
            
            // 发生真正的严重错误
            savedErrno = errno;
            AsyncLogger::getInstance().error("TcpConnection::handleRead error");
            handleError();
            break;
        }
    }

    // 【极其关键的性能优化】：把所有的包一口气吸到 inputBuffer_ 后，只触发一次业务回调！
    // 这样能大幅减少业务层解析 HTTP 协议的上下文切换次数
    if (read_something && messageCallback_) {
        messageCallback_(shared_from_this(), &inputBuffer_);
    }
}

void TcpConnection::handleWrite() {
    // 1. 【卫语句】提前拦截：如果当前通道已经关闭了写权限，直接返回
    if (!channel_->isWriting()) {
        AsyncLogger::getInstance().debug("Connection is down, no more writing");
        return;
    }

    // 2. 【核心循环】疯狂写，直到写完或内核阻塞
    while (outputBuffer_.readableBytes() > 0) {
        ssize_t n = ::write(channel_->fd(), outputBuffer_.peek(), outputBuffer_.readableBytes());
        
        // 成功写入，挪动指针，直接进入下一次循环
        if (n > 0) {
            outputBuffer_.retrieve(n);
            continue; 
        }
        
        // --- 走到这里说明 n <= 0，处理错误分支 ---
        
        if (errno == EINTR) {
            continue; // 被系统信号中断，无视并重试
        }
        
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;    // 内核发送缓冲区已满，安全退出循环，等下一次 epoll 唤醒
        }
        
        // 发生其他致命错误，直接熔断
        AsyncLogger::getInstance().error("TcpConnection::handleWrite error");
        handleError();
        return; 
    }

    // 3. 【善后工作】如果数据全部成功塞进了内核
    if (outputBuffer_.readableBytes() == 0) {
        channel_->disableWriting(); // 取消关注 EPOLLOUT，防止 CPU 空转
        
        if (writeCompleteCallback_) {
            loop_->queueInLoop(std::bind(writeCompleteCallback_, shared_from_this()));
        }
        if (state_ == kDisconnecting) {
            shutdownInLoop();
        }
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