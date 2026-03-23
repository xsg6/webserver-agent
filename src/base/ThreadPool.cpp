#include "ThreadPool.hpp"

ThreadPool::ThreadPool(size_t threadNum) : m_stop(false) {
    // 如果传 0，自动判断核心数
    if (threadNum == 0) {
        threadNum = std::thread::hardware_concurrency();
        if (threadNum == 0) threadNum = 4;
    }

    for (size_t i = 0; i < threadNum; ++i) {
        m_workers.emplace_back([this]() {
            while (true) {
                std::function<void()> task;
                {
                    std::unique_lock<std::mutex> lock(m_mtx);
                    m_cv.wait(lock, [this]() { 
                        return m_stop || !m_tasks.empty(); 
                    });

                    if (m_stop && m_tasks.empty()) return;

                    task = std::move(m_tasks.front());
                    m_tasks.pop();
                }
                task();
            }
        });
    }
}

ThreadPool::~ThreadPool() {
    {
        std::unique_lock<std::mutex> lock(m_mtx);
        m_stop = true;
    }
    m_cv.notify_all();
    for (auto& worker : m_workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}