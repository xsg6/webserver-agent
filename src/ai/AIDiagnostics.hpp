// src/ai/AIDiagnostics.hpp
#pragma once
#include "../base/blockQueue.hpp"
#include "AIProtocol.hpp"
#include <string>
#include <thread>
#include <utility>

// 定义一个简单的任务结构体
struct AITask {
    AIMsgType type;
    std::string title;
    std::string context; 
    std::string extraInfo; // 如 IP 地址
};

class AIDiagnostics {
public:
    static AIDiagnostics& getInstance() {
        static AIDiagnostics instance;
        return instance;
    }

    // 初始化 (仅启动后台发送线程)
    void init();
    
    // 提交任务 (非阻塞，极速返回)
    void pushTask(const AITask& task);

private:
    AIDiagnostics();
    ~AIDiagnostics();
    
    // 消费者线程：负责通过 UDS 发送数据给 AI 进程
    void workerLoop();

    BlockQueue<AITask>* m_taskQueue;
    std::thread* m_workerThread;
};