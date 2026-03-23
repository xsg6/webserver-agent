// src/ai/AIDiagnostics.cpp
#include "AIDiagnostics.hpp"
#include "../base/logger.hpp"
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>
#include <fstream>
#include <cstring> // for memset

AIDiagnostics::AIDiagnostics() : m_taskQueue(nullptr), m_workerThread(nullptr) {}

AIDiagnostics::~AIDiagnostics() {
    if (m_taskQueue) {
        m_taskQueue->close();
        if (m_workerThread && m_workerThread->joinable()) {
            m_workerThread->join();
        }
        delete m_taskQueue;
        delete m_workerThread;
    }
}

void AIDiagnostics::init() {
    if (m_taskQueue) return;
    m_taskQueue = new BlockQueue<AITask>(100); // 队列容量 100
    m_workerThread = new std::thread(&AIDiagnostics::workerLoop, this);
    AsyncLogger::getInstance().info("AIDiagnostics initialized (UDS Client Mode).");
}

void AIDiagnostics::pushTask(const AITask& task) {
    if (m_taskQueue) {
        m_taskQueue->push(task);
    }
}

void AIDiagnostics::workerLoop() {
    AITask task;
    while (m_taskQueue->pop(task)) {
        // 1. 创建 UDS Socket
        int sock_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (sock_fd < 0) {
            AsyncLogger::getInstance().error("AI Client: Failed to create socket");
            continue;
        }

        struct sockaddr_un addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, AI_SOCK_PATH, sizeof(addr.sun_path) - 1);

        // 2. 连接 AI 独立进程
        if (connect(sock_fd, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
            // 如果连接失败，说明 AI 进程没起或者挂了，这里只记录日志，不阻塞主业务
            AsyncLogger::getInstance().error("AI Client: Failed to connect to AI Service. Is ai_server running?");
            close(sock_fd);
            continue; 
        }

        // 3. 准备发送数据 (二进制协议)
        // 拼接上下文: Title + Context + Extra
        std::string fullPayload = "Event: " + task.title + "\nInfo: " + task.extraInfo + "\nLogs:\n" + task.context;
        
        AIHeader header;
        header.type = (task.type == AIMsgType::FAULT_ANALYSIS) ? AIMsgType::FAULT_ANALYSIS : AIMsgType::RISK_AUDIT;
        header.length = static_cast<uint32_t>(fullPayload.size());

        // 4. 发送头部 + 数据
        if (write(sock_fd, &header, sizeof(header)) != sizeof(header)) {
            close(sock_fd); continue;
        }
        if (write(sock_fd, fullPayload.data(), fullPayload.size()) != (ssize_t)fullPayload.size()) {
            close(sock_fd); continue;
        }

        AsyncLogger::getInstance().info("AI Client: Task sent to AI Service, waiting for analysis...");

        // 5. 等待接收响应 (阻塞等待，反正是在独立线程里)
        uint32_t resp_len = 0;
        int n = read(sock_fd, &resp_len, sizeof(resp_len));
        
        if (n == sizeof(resp_len) && resp_len > 0) {
            std::vector<char> resp_buf(resp_len + 1);
            int n_recved = 0;
            bool read_err = false;
            while (n_recved < (int)resp_len) {
                int ret = read(sock_fd, resp_buf.data() + n_recved, resp_len - n_recved);
                if (ret <= 0) { read_err = true; break; }
                n_recved += ret;
            }
            
            if (!read_err) {
                resp_buf[resp_len] = '\0';
                
                // 6. 将结果写入专门的诊断文件
                std::ofstream aiLog("ai_diagnosis.log", std::ios::app);
                if (aiLog.is_open()) {
                    aiLog << "\n========== AI DIAGNOSIS REPORT [" << AsyncLogger::getInstance().getCurrentTime() << "] ==========\n";
                    aiLog << "TYPE: " << (task.type == AIMsgType::FAULT_ANALYSIS ? "FAULT ANALYSIS" : "RISK AUDIT") << "\n";
                    aiLog << "EVENT: " << task.title << "\n";
                    aiLog << "RESULT:\n" << resp_buf.data() << "\n";
                    aiLog << "=================================================================\n";
                    aiLog.close();
                }
            }
        } else {
            AsyncLogger::getInstance().error("AI Client: Failed to receive response or empty response.");
        }

        close(sock_fd);
    }
}