// ai/main_ai.cpp
#include "AIProtocol.hpp"
#include "llama.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <arpa/inet.h>   // 【新增】HTTP 客户端所需
#include <netinet/in.h>  // 【新增】HTTP 客户端所需
#include <unistd.h>
#include <signal.h>
#include <iostream>
#include <vector>
#include <string>
#include <cstring>
#include <algorithm>

volatile sig_atomic_t g_running = 1;

void signal_handler(int signum) {
    g_running = 0;
}
static void llama_silent_log_callback(ggml_log_level level, const char * text, void * user_data) {
    // 只有当底层发生致命错误时才打印，其他的废话全部丢弃！
    if (level == GGML_LOG_LEVEL_ERROR) {
        std::cerr << text;
    }
}
// ==========================================
// 🧠 1. 定义 Agent 的有限状态机 (FSM)
// ==========================================
enum class AgentState {
    THINKING,      // 正在思考下一步行动
    FETCH_METRICS, // 执行 Skill: 获取指标
    ESCALATING,    // 执行 Skill: 上报云端
    FINISHED,      // 执行 Skill: 结束巡检
    ERROR_HALT     // 异常或超时熔断
};

class AIServer {
private:
    llama_model* qwen_model_;
    llama_context* qwen_ctx_;
    llama_context_params qwen_cparams_; 

    // ==========================================
    // 🛠️ 2. Agent Skills (工具库)
    // ==========================================

    // [Skill 1] 跨进程拉取网关 Metrics
    std::string tool_get_gateway_metrics() {
        int sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0) return "{\"error\": \"Socket 创建失败\"}";
        
        struct sockaddr_in serv_addr;
        memset(&serv_addr, 0, sizeof(serv_addr));
        serv_addr.sin_family = AF_INET;
        serv_addr.sin_port = htons(8080);
        inet_pton(AF_INET, "127.0.0.1", &serv_addr.sin_addr);

        // 设置超时防死锁
        struct timeval tv;
        tv.tv_sec = 1; tv.tv_usec = 0;
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        if (connect(sock, (struct sockaddr*)&serv_addr, sizeof(serv_addr)) < 0) {
            close(sock);
            return "{\"error\": \"网关无响应(可能已阻塞或卡死)\"}";
        }

        std::string request = "GET /metrics HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        send(sock, request.c_str(), request.length(), 0);

        char buffer[1024] = {0};
        std::string response;
        while (read(sock, buffer, 1023) > 0) {
            response += buffer;
            memset(buffer, 0, sizeof(buffer));
        }
        close(sock);
        
        if (response.empty()) {
            return "{\"error\": \"【致命】请求 /metrics 超时无响应！网关线程池可能已死锁。\"}";
        }
        
        // 2. 这里定义第一次 body_pos（解析 HTTP 响应体）
        size_t body_pos = response.find("\r\n\r\n");
        if (body_pos != std::string::npos) {
            std::string body = response.substr(body_pos + 4);
            
            // 3. 检查 Body 是否为空
            if (body.empty()) {
                return "{\"error\": \"网关返回了空内容，可能未注册路由\"}";
            }
            return body;
        }
        return response;
    }

    // [Skill 2] 向 Python 代理发起上报/代码检索
    std::string fetchContextFromChroma(const std::string& query_payload) {
        int sock_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (sock_fd < 0) return "【错误：无法连接本地 ChromaDB 代理】";

        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, CHROMA_SOCK_PATH, sizeof(addr.sun_path) - 1);

        if (connect(sock_fd, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
            close(sock_fd);
            return "【错误：Python 代理未启动】";
        }

        uint32_t len = static_cast<uint32_t>(query_payload.size());
        write(sock_fd, &len, sizeof(len));
        write(sock_fd, query_payload.data(), len);

        uint32_t resp_len = 0;
        if (read(sock_fd, &resp_len, sizeof(resp_len)) <= 0) {
            close(sock_fd);
            return "【错误：读取反馈失败】";
        }

        std::vector<char> buf(resp_len + 1, 0);
        size_t n_read = 0;
        while (n_read < resp_len) {
            ssize_t r = read(sock_fd, buf.data() + n_read, resp_len - n_read);
            if (r <= 0) break;
            n_read += r;
        }
        close(sock_fd);
        return std::string(buf.data());
    }

    // LLM 底层推理黑盒
    std::string ask(const std::string& sys_prompt, const std::string& user_prompt) {
        std::string full_prompt = "<|im_start|>system\n" + sys_prompt + "<|im_end|>\n";
        full_prompt += "<|im_start|>user\n" + user_prompt + "<|im_end|>\n<|im_start|>assistant\n";
        return runLlamaInference(full_prompt);
    }

    std::string runLlamaInference(const std::string& prompt) {
        std::string result;
        const llama_vocab* vocab = llama_model_get_vocab(qwen_model_);
        
        std::vector<llama_token> tokens(prompt.length() + 100);
        int n_tokens = llama_tokenize(vocab, prompt.c_str(), prompt.length(), tokens.data(), tokens.size(), true, true);
        if (n_tokens < 0) {
            tokens.resize(-n_tokens);
            n_tokens = llama_tokenize(vocab, prompt.c_str(), prompt.length(), tokens.data(), tokens.size(), true, true);
        }
        tokens.resize(n_tokens);
        if (n_tokens > 3000) { n_tokens = 3000; tokens.resize(3000); }

        if (qwen_ctx_) {
            llama_free(qwen_ctx_);
        }
        // 基于常驻显存的模型，瞬间分配一个干净的新上下文（耗时约 70 毫秒）
        qwen_ctx_ = llama_init_from_model(qwen_model_, qwen_cparams_);

        llama_batch batch = llama_batch_init(4096, 0, 1);
        batch.n_tokens = n_tokens;
        for (int i = 0; i < n_tokens; i++) {
            batch.token[i] = tokens[i]; batch.pos[i] = i;
            batch.n_seq_id[i] = 1; batch.seq_id[i][0] = 0; batch.logits[i] = false;
        }
        batch.logits[n_tokens - 1] = true; 

        if (llama_decode(qwen_ctx_, batch) != 0) { llama_batch_free(batch); return "[Error] Decode failed"; }

        int n_cur = batch.n_tokens;
        int n_vocab = llama_vocab_n_tokens(vocab);

        while (n_cur <= 4096 && result.size() < 8192) {
            auto* logits = llama_get_logits_ith(qwen_ctx_, batch.n_tokens - 1);
            llama_token new_token_id = 0; float max_logit = -1e9;
            for (int i = 0; i < n_vocab; ++i) {
                if (logits[i] > max_logit) { max_logit = logits[i]; new_token_id = i; }
            }
            if (new_token_id == llama_vocab_eos(vocab)) break;

            char buf[256];
            int n = llama_token_to_piece(vocab, new_token_id, buf, sizeof(buf), 0, true);
            if (n > 0) result += std::string(buf, n);
            
            batch.n_tokens = 1; batch.token[0] = new_token_id;
            batch.pos[0] = n_cur; batch.n_seq_id[0] = 1; batch.seq_id[0][0] = 0; batch.logits[0] = true;
            
            if (llama_decode(qwen_ctx_, batch) != 0) break;
            n_cur++;
        }
        llama_batch_free(batch); 
        return result;
    }

public:
    AIServer(const std::string& qwenPath) {
        // 【新增】在初始化后端之前，把底层日志劫持到我们的黑洞里
        llama_log_set(llama_silent_log_callback, nullptr);
        llama_backend_init();
        auto qwen_mparams = llama_model_default_params();
        qwen_mparams.n_gpu_layers = 99; 
        qwen_model_ = llama_model_load_from_file(qwenPath.c_str(), qwen_mparams); 
        if(!qwen_model_) { std::cerr << "Qwen Load Failed" << std::endl; exit(1); }
        
        qwen_cparams_ = llama_context_default_params();
        qwen_cparams_.n_ctx = 4096;
        qwen_cparams_.n_batch = 4096;
        qwen_cparams_.n_ubatch = 4096;
        qwen_ctx_ = llama_init_from_model(qwen_model_, qwen_cparams_); 

        std::cout << "[AI Server] Edge Agent Model Loaded." << std::endl;
    }

    ~AIServer() {
        if (qwen_ctx_) llama_free(qwen_ctx_);
        if (qwen_model_) llama_model_free(qwen_model_);
        llama_backend_free();
    }

    void start() {
        int server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, AI_SOCK_PATH, sizeof(addr.sun_path) - 1);

        unlink(AI_SOCK_PATH);
        bind(server_fd, (struct sockaddr*)&addr, sizeof(addr));
        chmod(AI_SOCK_PATH, 0666);
        listen(server_fd, 5);
        std::cout << "[AI Server] Edge Agent Listening on " << AI_SOCK_PATH << std::endl;

        while (g_running) {
            int client_fd = accept(server_fd, nullptr, nullptr);
            if (client_fd >= 0) {
                handleClient(client_fd);
                close(client_fd);
            }
        }
        close(server_fd);
        unlink(AI_SOCK_PATH);
    }

private:
    void handleClient(int fd) {
        AIHeader header;
        if (read(fd, &header, sizeof(header)) != sizeof(header)) return;
        
        std::vector<char> buffer(header.length + 1);
        size_t n_read = 0;
        while (n_read < header.length) {
            ssize_t ret = read(fd, buffer.data() + n_read, header.length - n_read);
            if (ret <= 0) break;
            n_read += ret;
        }
        buffer[header.length] = '\0';
        std::string user_input = buffer.data();

        // 触发 Agent 大循环
        std::string output = infer_agent_loop(user_input);

        uint32_t out_len = static_cast<uint32_t>(output.size());
        write(fd, &out_len, sizeof(out_len));
        write(fd, output.data(), out_len);
    }

    // ==========================================
    // 🎡 3. 核心 ReAct + 状态机引擎
    // ==========================================
    std::string infer_agent_loop(const std::string& input) {
        std::string sys_prompt = R"(你是一个C++网关本地的监控Agent。
你必须评估系统健康状态。
【核心纪律】：你目前只看到了日志表象，严禁直接得出结论！遇到警报，你必须先使用 get_metrics 工具获取活体数据！

你只能且必须输出一段JSON调用工具：
1. {"tool": "get_metrics"} : 获取当前吞吐量和连接数。
2. {"tool": "escalate", "reason": "具体报警原因"} : 确认活体指标异常后，上报云端。
3. {"tool": "report_safe"} : 系统安全，结束巡检。

严禁输出废话，只准输出 JSON 格式！)";

        // 包含现场快照作为背景知识
        std::string conversation = "【案发底层日志现场】\n" + input + "\nUser: 请检查系统状态。\n";
        std::string final_report = "";
        std::string current_metrics = "暂未采集";
        
        AgentState state = AgentState::THINKING;
        int step = 0;
        const int MAX_STEPS = 3; // 绝对防御：防止死循环

        while (state != AgentState::FINISHED && state != AgentState::ESCALATING && state != AgentState::ERROR_HALT) {
            step++;
            if (step > MAX_STEPS) { state = AgentState::ERROR_HALT; break; }

            std::cout << "\n\033[36m[FSM: THINKING - 思考轮次 " << step << "]\033[0m" << std::endl;
            
            // 喂入模型
            std::string response = ask(sys_prompt, conversation);
            std::cout << "Raw Output: " << response << std::endl;

            // 🛡️ 鲁棒性装甲：容错提取 JSON (应对大模型输出前后有废话的情况)
            std::string json_str = response;
            size_t start_pos = response.find("{");
            size_t end_pos = response.rfind("}");
            if (start_pos != std::string::npos && end_pos != std::string::npos && end_pos > start_pos) {
                json_str = response.substr(start_pos, end_pos - start_pos + 1);
            }

            conversation += "Assistant: " + json_str + "\n";

            // 解析意图与状态流转
            if (json_str.find("\"get_metrics\"") != std::string::npos) {
                state = AgentState::FETCH_METRICS;
            } else if (json_str.find("\"escalate\"") != std::string::npos) {
                state = AgentState::ESCALATING;
            } else if (json_str.find("\"report_safe\"") != std::string::npos) {
                state = AgentState::FINISHED;
            } else {
                // 幻觉容错机制
                std::cout << "\033[33m[FSM Warning] 解析失败，已强制要求纠正\033[0m" << std::endl;
                conversation += "Observation: 格式错误。请严格使用 {\"tool\": \"...\"} 的 JSON 格式重新调用！\n";
                state = AgentState::THINKING; // 继续思考
                continue;
            }

            // 执行各状态对应的动作
            switch (state) {
                case AgentState::FETCH_METRICS:
                    std::cout << "\033[33m[FSM Action: FETCH_METRICS] 正在调用本地 API 获取指标...\033[0m" << std::endl;
                    current_metrics = tool_get_gateway_metrics();
                    std::cout << "Observation: " << current_metrics << std::endl;
                    
                    // 将观察结果拼入上下文，重置状态继续思考
                    conversation += "Observation: 实时指标为 " + current_metrics + "。请据此给出决策(JSON)。\n";
                    state = AgentState::THINKING; 
                    break;

                case AgentState::ESCALATING:
                    std::cout << "\033[31m[FSM Action: ESCALATING] 触发云端！打包现场快照...\033[0m" << std::endl;
                    {
                        // 🌟 核心点：组装黄金 Payload（决策原因 + 瞬时指标 + 原始日志）
                        std::string golden_payload = "【Agent 决策原因】:\n" + json_str + 
                                                     "\n\n【案发瞬时指标】:\n" + current_metrics + 
                                                     "\n\n【原始崩溃日志现场】:\n" + input;
                        
                        // 发送给 Python 进行处理
                        std::string python_reply = fetchContextFromChroma("ESCALATE_ALERT:\n" + golden_payload);
                        final_report = "🚨 已将隐患及现场切片上报云端 Agent。\n云端反馈:\n" + python_reply;
                    }
                    break;

                case AgentState::FINISHED:
                    std::cout << "\033[32m[FSM Action: FINISHED] 系统确认安全。\033[0m" << std::endl;
                    final_report = "✅ 诊断完毕：Local Agent 判定系统当前健康。";
                    break;

                default: break;
            }
        }

        // 熔断兜底处理
        if (state == AgentState::ERROR_HALT) {
            std::cout << "\033[31m[FSM 熔断] 超出最大思考步数，触发保底上报！\033[0m" << std::endl;
            std::string python_reply = fetchContextFromChroma("ESCALATE_ALERT:\n【超时兜底报警】现场日志:\n" + input);
            final_report = "⚠️ 状态机超时熔断，已执行兜底强制上报。\n云端反馈:\n" + python_reply;
        }

        return final_report;
    }
};

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: " << argv[0] << " <qwen_model_path>" << std::endl;
        return 1;
    }

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    AIServer server(argv[1]);
    server.start();

    return 0;
}