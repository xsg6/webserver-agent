#pragma once
#include<functional>
#include<memory>
#include<sys/epoll.h>

class EventLoop;//前向声明，避免循环引用

class Channel
{
public:
    using EventCallback = std::function<void()>;
    Channel(EventLoop* loop,int fd);
    ~Channel();
    //处理事件
    void handleEvent();
    // 回调
    void setReadCallback(EventCallback cb){readCallback_ = std::move(cb);}
    void setWriteCallback(EventCallback cb) { writeCallback_ = std::move(cb); }
    void setErrorCallback(EventCallback cb) { errorCallback_ = std::move(cb); }
    void setCloseCallback(EventCallback cb) { closeCallback_ = std::move(cb); }
    //API:开关读写
    void enableReading() { events_ |= (EPOLLIN | EPOLLET); update(); }
    void enableWriting() { events_ |= (EPOLLOUT | EPOLLET); update(); }
    void disableWriting() { events_ &= ~EPOLLOUT; update(); }
    void disableAll() { events_ = 0; update(); }
    //状态查询
    bool isWriting() const{return events_ & EPOLLOUT;}
    int fd()const {return fd_;}
    int events()const{return events_;}
    //epoll内部操作
    void set_revents(int revt) { revents_ = revt; }
    int index() const { return index_; } // 标记是 新增(New) 还是 已存在(Added)
    void set_index(int idx) { index_ = idx; }
    // 【新增】彻底移除
    void remove();
private:
    void update();
    EventLoop* loop_;//所属的Loop
    const int fd_;//管理的fd
    int events_;//关注的事件
    int revents_;//返回的实际事情
    int index_;//状态机:
    EventCallback readCallback_;
    EventCallback writeCallback_;
    EventCallback errorCallback_;
    EventCallback closeCallback_;
};