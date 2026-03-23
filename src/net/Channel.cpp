#include"Channel.hpp"
#include"EventLoop.hpp"
Channel::Channel(EventLoop* loop,int fd):loop_(loop),fd_(fd),events_(0),revents_(0),index_(-1){}
Channel::~Channel(){}
// 关键点：Channel 不直接调 epoll_ctl，而是找老板 EventLoop
void Channel::update(){loop_->updateChannel(this);}
void Channel::handleEvent(){
    // 1. 对方关闭连接
    if ((revents_ & EPOLLHUP) && !(revents_ & EPOLLIN)) {
        if (closeCallback_) closeCallback_();
    }
    // 2. 错误
    if (revents_ & EPOLLERR) {
        if (errorCallback_) errorCallback_();
    }
    // 3. 可读 (EPOLLIN)
    if (revents_ & (EPOLLIN | EPOLLPRI | EPOLLRDHUP)) {
        if (readCallback_) readCallback_();
    }
    // 4. 可写 (EPOLLOUT)
    if (revents_ & EPOLLOUT) {
        if (writeCallback_) writeCallback_();
    }
}
void Channel::remove() {
    loop_->removeChannel(this);
}