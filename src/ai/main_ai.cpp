// ai/main_ai.cpp
#include "AIProtocol.hpp"
#include "llama.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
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

class AIServer {
private:
    llama_model* qwen_model_;
    llama_context* qwen_ctx_;
    llama_context_params qwen_cparams_; 

    // 【新增】向 Python 旁路 Agent 请求 RAG 上下文
    std::string fetchContextFromChroma(const std::string& query_log) {
        int sock_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (sock_fd < 0) return "【警告：无法连接本地 ChromaDB 检索服务】";

        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, CHROMA_SOCK_PATH, sizeof(addr.sun_path) - 1);

        if (connect(sock_fd, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
            close(sock_fd);
            return "【警告：Python ChromaDB 旁路服务未启动，降级为无上下文推理】";
        }

        // 发送查询长度和内容
        uint32_t len = static_cast<uint32_t>(query_log.size());
        write(sock_fd, &len, sizeof(len));
        write(sock_fd, query_log.data(), len);

        // 接收召回的源码上下文
        uint32_t resp_len = 0;
        if (read(sock_fd, &resp_len, sizeof(resp_len)) <= 0) {
            close(sock_fd);
            return "【警告：读取 ChromaDB 上下文失败】";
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

    std::string ask(const std::string& sys_prompt, const std::string& user_prompt) {
        std::string full_prompt = "<|im_start|>system\n" + sys_prompt + "<|im_end|>\n";
        full_prompt += "<|im_start|>user\n" + user_prompt + "<|im_end|>\n<|im_start|>assistant\n";
        return runLlamaInference(full_prompt);
    }

    std::string runLlamaInference(const std::string& prompt) {
        // ... (此处完全保留你原有的 Qwen 推理生成代码，不需要任何修改)
        // ... (包括 llama_tokenize, llama_decode, while循环生成等)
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

        llama_free(qwen_ctx_);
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
    // 【修改】现在只需要传入 Qwen 的路径，不需要 BGE 和源码路径了！
    AIServer(const std::string& qwenPath) {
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

        std::cout << "[AI Server] Qwen Model loaded. RAG delegated to Python ChromaDB." << std::endl;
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

        std::cout << "[AI Server] Listening on " << AI_SOCK_PATH << std::endl;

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

        std::string output = infer(user_input, header.type);

        uint32_t out_len = static_cast<uint32_t>(output.size());
        write(fd, &out_len, sizeof(out_len));
        write(fd, output.data(), out_len);
    }

    std::string infer(const std::string& input, AIMsgType type) {
        std::cout << "[AI Server] Triggering Python ChromaDB for Context Retrieval..." << std::endl;

        // 1. 发起 RPC 调用，拿源码
        std::string suspected_code = fetchContextFromChroma(input);
        
        std::cout << "\n\033[33m========== [DEBUG - 召回的真实源码] ==========\033[0m\n";
        std::cout << suspected_code << std::endl;
        std::cout << "\033[33m==============================================\033[0m\n\n";

        // 2. 将三步推演合并为一次极其严密的思维链 (CoT) 请求
        std::string sys_prompt = "你是一个顶级的 C++ 架构师和系统诊断专家。请务必按照严格的结构输出诊断报告。";
        
        std::string user_prompt = 
            "【当前系统崩溃日志】\n" + input + 
            "\n\n【本地知识库召回的可疑源码片段】\n" + suspected_code +
            "\n\n请严格按照以下三个步骤进行思考和输出：\n"
            "1. 【现象分析】：结合日志，解释表面发生了什么错误（例如引发了什么信号）。\n"
            "2. 【逻辑推演】：定位到召回源码中的具体文件和行号，解释导致错误的根本原因（变量生命周期、空指针等）。\n"
            "3. 【修复补丁】：直接给出修复该 Bug 的 C++ 源代码。\n"
            "开始你的诊断：";

        // ================= 【查看最终发送的巨型 Prompt】 =================
        std::cout << "\n\033[36m[DEBUG - 最终送入 Qwen 的完整 Prompt]\033[0m\n" << user_prompt << "\n\n";

        // 3. 一次性完成诊断，节约显存，防止上下文丢失！
        std::string final_res = ask(sys_prompt, user_prompt);

        return final_res; // 大模型自己会把 1、2、3 步排版得漂漂亮亮
    }
};

int main(int argc, char** argv) {
    // 【修改点】因为裁掉了 BGE 和 Faiss，现在 C++ 只需要一个 Qwen 模型路径！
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