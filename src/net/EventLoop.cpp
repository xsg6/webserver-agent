#include "EventLoop.hpp"
#include "Channel.hpp"
#include "logger.hpp" // 假设你有这个日志库
#include <sys/eventfd.h>
#include <unistd.h>
#include <fcntl.h>
#include <algorithm>
#include <iostream>
#include<cstring>
// ===================== 辅助函数 =====================
// 创建 eventfd，用于线程间通信（唤醒）
// EFD_NONBLOCK: 非阻塞
// EFD_CLOEXEC: exec() 时关闭，防止 fd 泄露给子进程
static int createEventfd() {
    int evtfd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (evtfd < 0) {
        AsyncLogger::getInstance().error("Failed to create eventfd");
        abort(); // 创建失败是致命错误
    }
    return evtfd;
}

// ===================== 构造与析构 =====================

EventLoop::EventLoop()
    : epollFd_(epoll_create1(0)),
      quit_(false),
      threadId_(std::this_thread::get_id()), // 记录当前线程 ID
      wakeupFd_(createEventfd()),
      wakeupChannel_(new Channel(this, wakeupFd_)),
      callingPendingFunctors_(false) 
{
    if (epollFd_ == -1) {
        AsyncLogger::getInstance().error("epoll_create1 failed");
        abort();
    }

    // 配置 wakeupChannel，只关心读事件
    // 当 wakeup() 被调用时，wakeupFd_ 变为可读，epoll_wait 返回，loop 也就醒了
    wakeupChannel_->setReadCallback(std::bind(&EventLoop::handleRead, this));
    wakeupChannel_->enableReading(); // 注册到 epoll

    // 预分配 events 数组空间
    events_.resize(1024);
}

EventLoop::~EventLoop() {
    // 移除 wakeupChannel
    wakeupChannel_->disableAll();
    wakeupChannel_->remove();
    
    ::close(wakeupFd_);
    ::close(epollFd_);
}

// ===================== 核心 Loop =====================

void EventLoop::loop() {
    quit_ = false;
    AsyncLogger::getInstance().info("EventLoop start looping");

    while (!quit_) {
        activeChannels_.clear();
        
        // 1. 计算定时器超时时间
        int timeout = timer_.getNextTick();
        if (timeout == -1) timeout = 10000; // 默认阻塞 10s，避免一直空转

        // 2. 等待事件 (epoll_wait)
        int numEvents = ::epoll_wait(epollFd_, events_.data(), static_cast<int>(events_.size()), timeout);
        
        // 3. 处理定时器
        // 即使没有 IO 事件，超时时间到了也要处理定时任务
        timer_.tick();

        if (numEvents > 0) {
            AsyncLogger::getInstance().debug("EventLoop: " + std::to_string(numEvents) + " events happened");
            
            // 填充活跃通道
            for (int i = 0; i < numEvents; ++i) {
                Channel* channel = static_cast<Channel*>(events_[i].data.ptr);
                channel->set_revents(events_[i].events);
                activeChannels_.push_back(channel);
            }

            // 处理 IO 事件 (包括 wakeupFd 的读事件)
            for (Channel* channel : activeChannels_) {
                channel->handleEvent();
            }

            // 自动扩容 events 数组
            if (numEvents == static_cast<int>(events_.size())) {
                events_.resize(events_.size() * 2);
            }
        } else if (numEvents == 0) {
            // AsyncLogger::getInstance().debug("EventLoop: nothing happened");
        } else {
            if (errno != EINTR) {
                AsyncLogger::getInstance().error("EventLoop: epoll_wait error");
            }
        }

        // 4. 【关键】处理完 IO 事件后，执行 pendingFunctors (跨线程任务)
        // 比如 Worker 线程调用 queueInLoop 发送数据，就在这里执行
        doPendingFunctors();
    }
    
    AsyncLogger::getInstance().info("EventLoop stop looping");
}

void EventLoop::quit() {
    quit_ = true;
    // 如果是在其他线程调用 quit，需要唤醒 Loop 让它立马退出，不要等 epoll_wait 超时
    if (!isInLoopThread()) {
        wakeup();
    }
}

// ===================== 任务队列与唤醒 =====================

void EventLoop::runInLoop(std::function<void()> cb) {
    if (isInLoopThread()) {
        cb(); // 如果是当前 IO 线程，直接执行
    } else {
        queueInLoop(std::move(cb)); // 如果是其他线程，放入队列
    }
}

void EventLoop::queueInLoop(std::function<void()> cb) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pendingFunctors_.emplace_back(std::move(cb));
    }

    // 唤醒条件：
    // 1. 调用者不是当前 Loop 线程
    // 2. 当前 Loop 线程正在执行 doPendingFunctors
    //    (防止回调里又 queueInLoop，如果不再唤醒一次，新加的任务要等下一轮 epoll 才能执行，延迟高)
    if (!isInLoopThread() || callingPendingFunctors_) {
        wakeup();
    }
}

// 唤醒逻辑：往 eventfd 写 8 字节
void EventLoop::wakeup() {
    uint64_t one = 1;
    ssize_t n = ::write(wakeupFd_, &one, sizeof one);
    if (n != sizeof one) {
        AsyncLogger::getInstance().error("EventLoop::wakeup() writes " + std::to_string(n) + " bytes instead of 8");
    }
}

// 被唤醒后的读回调：读 8 字节，把电平拉低
void EventLoop::handleRead() {
    uint64_t one = 1;
    ssize_t n = ::read(wakeupFd_, &one, sizeof one);
    if (n != sizeof one) {
        AsyncLogger::getInstance().error("EventLoop::handleRead() reads " + std::to_string(n) + " bytes instead of 8");
    }
}

// 执行队列任务
void EventLoop::doPendingFunctors() {
    std::vector<std::function<void()>> functors;
    callingPendingFunctors_ = true;

    // 关键优化：使用 swap 缩小临界区范围
    // 把 pendingFunctors_ 里的任务换到局部变量 functors 里，释放锁
    // 这样在执行任务期间（可能很耗时）不会阻塞其他线程调用 queueInLoop
    {
        std::lock_guard<std::mutex> lock(mutex_);
        functors.swap(pendingFunctors_);
    }

    for (const auto& func : functors) {
        func();
    }
    
    callingPendingFunctors_ = false;
}

// ===================== Channel 管理 (Epoll 操作) =====================

void EventLoop::updateChannel(Channel* channel) {
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = channel->events();
    ev.data.ptr = channel; // 这里存 Channel 指针
    int fd = channel->fd();

    // Channel 状态机: index = -1 (New), 1 (Added), 2 (Deleted)
    if (channel->index() == -1 || channel->index() == 2) {
        // 新增或已删除 -> ADD
        if (channel->index() == -1) {
            channel->set_index(1);
        }
        if (::epoll_ctl(epollFd_, EPOLL_CTL_ADD, fd, &ev) == -1) {
             AsyncLogger::getInstance().error("epoll_ctl add error fd:" + std::to_string(fd));
        }
    } else {
        // 已存在 -> MOD
        if (::epoll_ctl(epollFd_, EPOLL_CTL_MOD, fd, &ev) == -1) {
             AsyncLogger::getInstance().error("epoll_ctl mod error fd:" + std::to_string(fd));
        }
    }
}

void EventLoop::removeChannel(Channel* channel) {
    int fd = channel->fd();
    if (channel->index() == 1) { // 只有 Added 状态才能删
        struct epoll_event ev; // 兼容旧内核，必须传非空指针
        memset(&ev, 0, sizeof(ev));
        if (::epoll_ctl(epollFd_, EPOLL_CTL_DEL, fd, &ev) == -1) {
             AsyncLogger::getInstance().error("epoll_ctl del error fd:" + std::to_string(fd));
        }
        channel->set_index(2); // 设为 Deleted
    }
}