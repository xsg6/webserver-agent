#pragma once
#include<vector>
#include<sys/epoll.h>
#include"heapTimer.hpp"//定时器
#include <mutex>
#include<functional>
#include <thread>
class Channel;
class EventLoop {
public:
    EventLoop();
    ~EventLoop();
// 核心 API
    void loop();
    void quit();
    // 【新增】供 Channel::remove() 调用
    void removeChannel(Channel* channel);
    void runInLoop(std::function<void()> cb);
    void queueInLoop(std::function<void()> cb);
    
    // 内部使用
    void updateChannel(Channel* channel);
    bool isInLoopThread() const { return threadId_ == std::this_thread::get_id(); }
    
    // 【新增】唤醒 Loop
    void wakeup();
    // 【新增】线程安全地向时间轮添加定时任务
    void addTimer(int id, int timeout, std::function<void()> cb) {
        // 利用 runInLoop 确保多线程下的绝对安全
        runInLoop([this, id, timeout, cb]() {
            timer_.add(id, timeout, cb);
        });
    }
private:
// 【新增】处理 wakeup fd 的读事件
    void handleRead();
    void doPendingFunctors(); // 执行队列里的任务

    using ChannelList = std::vector<Channel*>;
    int epollFd_;
    std::vector<epoll_event> events_;
    bool quit_;
    // 【新增】线程 ID，用来判断是否跨线程
    const std::thread::id threadId_;
    // 【新增】唤醒相关
    int wakeupFd_;
    std::unique_ptr<Channel> wakeupChannel_; // 必须把 wakeupFd 封装成 Channel 才能被 epoll 监听
    // 【新增】任务队列
    std::vector<std::function<void()>> pendingFunctors_;
    std::mutex mutex_; // 保护 pendingFunctors_
    bool callingPendingFunctors_; // 防止递归死锁
    heapTimer timer_;
    ChannelList activeChannels_;
};