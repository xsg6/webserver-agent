// ai/AIProtocol.hpp
#pragma once
#include <cstdint>

// 消息类型
enum class AIMsgType : uint32_t {
    FAULT_ANALYSIS = 1, // 故障分析
    RISK_AUDIT     = 2  // 风险审计
};

// 固定头部 (8字节)
struct AIHeader {
    AIMsgType type;    // 任务类型
    uint32_t length;   // 后续 payload 的长度
};

// 1. WebServer 发给 C++ 诊断进程的地址
const char* const AI_SOCK_PATH = "/tmp/webserver_ai.sock";

// 2. 【新增】C++ 诊断进程向 Python ChromaDB 请求上下文的地址
const char* const CHROMA_SOCK_PATH = "/tmp/chroma_rag.sock";