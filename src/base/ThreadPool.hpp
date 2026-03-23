#pragma once

#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <atomic>
#include <stdexcept>

class ThreadPool {
public:
    // 显式构造，不再是单例
    explicit ThreadPool(size_t threadNum = 0);
    ~ThreadPool();

    // 核心投递接口 (保留你写的 post，去掉了 future 相关的 overhead)
    template<typename F>
    void add(F&& f) {
        {
            std::unique_lock<std::mutex> lock(m_mtx);
            if (m_stop) return; // 停止后不再接受任务
            m_tasks.emplace(std::forward<F>(f));
        }
        m_cv.notify_one();
    }

private:
    std::vector<std::thread> m_workers;
    std::queue<std::function<void()>> m_tasks;
    std::mutex m_mtx;
    std::condition_variable m_cv;
    std::atomic<bool> m_stop;
};