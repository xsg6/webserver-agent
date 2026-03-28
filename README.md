🚀 C++ Sentinel Agent Gateway

C++ Sentinel Agent Gateway 是一个基于 Reactor 模式的高性能网关，内置了零开销的事件驱动型 AI 诊断智能体 (Event-Driven AI Agent)。

本项目致力于探索大模型在 AIOps（智能运维）与边缘计算场景下的最佳落地实践。它摒弃了传统的“定时轮询”与“重度 RAG”反模式，采用**“底层物理哨兵监测 + UDS 异步唤醒 + 本地 FSM 状态机分诊 + 云端深度诊断”**的先进微服务架构。

✨ 核心特性 (V5 架构)

🛡️ 零开销物理哨兵 (Zero-Polling Sentinel)

剥离于 epoll 主循环的独立守护线程，在内存中以 $O(1)$ 复杂度每秒结算 QPS 与连接积压。

平时保持 0% 的 CPU/GPU 算力消耗（Sleep by default），实现绝对的静默巡航。

⚡ 事件驱动唤醒 (Event-Driven Wakeup)

当满足高危拥塞阈值（如 QPS == 0 && 活跃连接数 >= 2）时，网关瞬间作为 Event Emitter，通过 Unix Domain Socket (IPC) 物理唤醒处于阻塞休眠状态的边缘大模型。

🧠 基于 FSM 的自治智能体 (Autonomous Agent via FSM)

C++ 本地 AI 节点内置有限状态机 (THINKING -> FETCH_METRICS -> ESCALATING)。

具备 Tool Calling (技能调用) 能力，可主动拉取网关活体指标进行二次验证。

🛡️ 鲁棒输出装甲 (Robust Output Guard)

内置 JSON 容错提取器，完美兼容/过滤大模型（如 Qwen-Coder）产生的 Markdown 代码块及前置幻觉废话，确保下游自动化脚本 100% 稳定解析。

🧹 防御性 DevOps 部署流

内置企业级 start.sh，启动前自动执行 fuser/lsof TCP 端口猎杀与 Socket 粘滞位清理，杜绝僵尸进程与 TIME_WAIT 占用。

🏗️ 架构概览

graph TD
    subgraph 边缘计算面 (C++ Edge)
        A[Reactor WebServer] -->|高并发处理| B(Business Logic)
        A -->|独立守护线程| C[内部哨兵 Sentinel]
        C -->|阈值击穿触发| D((UDS 管道))
        D -->|唤醒| E[AI Agent FSM]
        E -->|Tool: 拉取活体指标| A
    end

    subgraph 云端数据面 (Python Cloud - 规划中)
        E -->|判断高危: 发送黄金现场快照| F[Cloud RAG Proxy]
        F -->|AST Tree-sitter 检索| G[(ChromaDB)]
        G --> H[Execution Harness 沙盒验证]
    end


🚀 快速开始

1. 编译与启动

项目包含极其完善的环境清理与并行编译脚本，一键启动全链路微服务：

chmod +x start.sh
./start.sh


2. 观测系统运行状态

新开终端，监听 AI 节点的输出（此时应处于深度休眠，无任何输出）：

tail -f ai_server.log


3. 触发雪崩测试 (模拟死锁/拥塞)

运行以下 Python 单行命令，向网关建立多个无效的持久连接，瞬间击穿 QPS 归零阈值：

python3 -c "import socket, time; socks = [socket.create_connection(('127.0.0.1', 8080)) for _ in range(6)]; time.sleep(60)"


4. 见证奇迹

切回 AI 监控终端，您将看到 C++ Agent 被瞬间唤醒，进入思考状态机，并最终输出包含现场快照的 ESCALATE 高危上报指令。

🗺️ Roadmap (未来规划)

[x] V4: 跑通基础的 C++ 与大模型对接及单体 RAG。

[x] V5: 引入独立心跳哨兵、FSM 状态机，实现零开销事件驱动与本地轻量级分诊。

[ ] V6: 引入 Python Execution Harness (执行沙盒)，实现基于 AST 检索的云端闭环自我修复。