#!/bin/bash

# ==========================================
# 🌈 终端输出颜色配置
# ==========================================
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
RED='\033[0;31m'
CYAN='\033[0;36m'
NC='\033[0m'

# ==========================================
# ⚙️ 核心路径配置区 (根据你的环境确认)
# ==========================================
QWEN_MODEL_PATH="/home/dministrator/myPro_c/llm_workspace/models/qwen2.5-coder-7b-instruct-q4_k_m.gguf"

# ⚠️ 注意：既然在 build 下编译，可执行文件大概率在 build 里！
WEBSERVER_BIN="./build/webserver" 
AI_SERVER_BIN="./build/ai_server"
PYTHON_AGENT="chroma_agent.py"

echo -e "${CYAN}======================================================${NC}"
echo -e "${CYAN}  🚀 正在启动全链路微服务集群 (网关 + RAG 诊断引擎) ${NC}"
echo -e "${CYAN}======================================================${NC}"

# ---------------------------------------------------------
# [Step 1] 暴力清理历史战场 (移到最前面，防止端口和文件被占用)
# ---------------------------------------------------------
echo -e "\n${YELLOW}[1/5] 🧹 执行强制猎杀清理...${NC}"
pkill -9 -f "$PYTHON_AGENT" 2>/dev/null
pkill -9 -f "$(basename $AI_SERVER_BIN)" 2>/dev/null
pkill -9 -f "$(basename $WEBSERVER_BIN)" 2>/dev/null
rm -f /tmp/webserver_ai.sock /tmp/chroma_rag.sock
# 👇======== 【必须加上这段：强制释放 8080 端口】 ========👇
if command -v fuser &> /dev/null; then
    fuser -k -9 8080/tcp 2>/dev/null
elif command -v lsof &> /dev/null; then
    lsof -ti:8080 | xargs kill -9 2>/dev/null
fi
sleep 1 # 故意休眠 1 秒，给内核一点时间回收 TIME_WAIT 状态的端口
# 👆=====================================================👆
echo -e "${GREEN} -> 环境清理完毕！${NC}"

# ---------------------------------------------------------
# [Step 2] 优雅进入 build 目录执行全量编译
# ---------------------------------------------------------
echo -e "\n${YELLOW}[2/5] 🔨 正在进入 build 目录执行编译...${NC}"
if [ ! -d "build" ]; then
    echo -e "${RED}❌ 找不到 build 目录！请先执行: mkdir build && cd build && cmake ..${NC}"
    exit 1
fi

# 智能获取 CPU 核心数，拉满编译性能
CORES=$(nproc 2>/dev/null || echo 4)
cd build || exit 1
make clean && make -j"$CORES"
MAKE_STATUS=$?
cd .. # ⚠️ 极其关键：编译完立刻退回根目录！

if [ $MAKE_STATUS -ne 0 ]; then
    echo -e "${RED}❌ 编译失败，请检查 C++ 代码！${NC}"
    exit 1
fi
echo -e "${GREEN} -> 编译成功！(使用了 $CORES 个线程)${NC}"

# ---------------------------------------------------------
# [Step 3] 启动 Python 数据面 (底层 RAG 基建)
# ---------------------------------------------------------
echo -e "\n${YELLOW}[3/5] 🐍 启动 Python ChromaDB 数据代理...${NC}"
nohup /home/dministrator/miniconda3/envs/llm-cpp/bin/python -u $PYTHON_AGENT > agent.log 2>&1 &
PYTHON_PID=$!
echo -e "${GREEN} -> ✅ Python Agent 已就绪 (PID: $PYTHON_PID)${NC}"
sleep 2 # 给 ChromaDB 初始化一点时间

# ---------------------------------------------------------
# [Step 4] 启动 C++ AI 计算面 (旁路诊断引擎)
# ---------------------------------------------------------
echo -e "\n${YELLOW}[4/5] 🧠 启动 C++ AI Server 推理节点...${NC}"
if [ ! -f "$AI_SERVER_BIN" ] || [ ! -f "$QWEN_MODEL_PATH" ]; then
    echo -e "${RED}❌ 找不到 AI Server 可执行文件或大模型权重！${NC}"
    echo -e "   AI Server 路径: $AI_SERVER_BIN"
    echo -e "   大模型路径: $QWEN_MODEL_PATH"
    kill $PYTHON_PID 2>/dev/null
    exit 1
fi

nohup $AI_SERVER_BIN "$QWEN_MODEL_PATH" > ai_server.log 2>&1 &
CPP_PID=$!
echo -e "${GREEN} -> ✅ AI Server 已就绪 (PID: $CPP_PID)${NC}"
sleep 1 # 等待 UDS Socket 监听建立

# ---------------------------------------------------------
# [Step 5] 启动 C++ WebServer 本体 (主营业务)
# ---------------------------------------------------------
echo -e "\n${YELLOW}[5/5] 🌐 启动 C++ WebServer 主网关...${NC}"
if [ ! -f "$WEBSERVER_BIN" ]; then
    echo -e "${RED}❌ 找不到 WebServer 可执行文件: $WEBSERVER_BIN${NC}"
    kill $PYTHON_PID 2>/dev/null
    kill $CPP_PID 2>/dev/null
    exit 1
fi

nohup $WEBSERVER_BIN > webserver.log 2>&1 &
WEB_PID=$!
echo -e "${GREEN} -> ✅ WebServer 主网关已上线 (PID: $WEB_PID)${NC}"

# ---------------------------------------------------------
# 🎉 完结撒花 & 监控面板
# ---------------------------------------------------------
echo -e "\n${CYAN}======================================================${NC}"
echo -e "${GREEN}🎉 一键部署成功！微服务矩阵全量运转中！${NC}"
echo -e "${CYAN}======================================================${NC}"
echo -e "实时监控指令 (复制运行):"
echo -e "👉 1. 网关主干日志:  ${YELLOW}tail -f webserver.log${NC}"
echo -e "👉 2. 诊断引擎日志:  ${YELLOW}tail -f ai_server.log${NC}"
echo -e "👉 3. 知识库代理日志:${YELLOW}tail -f agent.log${NC}"
echo -e "------------------------------------------------------"
echo -e "🛑 一键核爆停止所有服务:\n${RED}pkill -f $PYTHON_AGENT && pkill -f $(basename $AI_SERVER_BIN) && pkill -f $(basename $WEBSERVER_BIN)${NC}"
echo -e "${CYAN}======================================================${NC}"