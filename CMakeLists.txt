cmake_minimum_required(VERSION 3.10)
project(WebServer)

# =============================================================
# 0. 基础设置与路径定义
# =============================================================
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_BUILD_TYPE Debug) # 或者 Release

# 定义 Llama.cpp 的根目录 (根据你提供的路径)
set(LLAMA_ROOT "/home/dministrator/myPro_c/llm_workspace/llama.cpp")

# 查找系统线程库
find_package(Threads REQUIRED)

# =============================================================
# 1. WebServer (主服务器) 配置
# =============================================================

# 头文件搜索路径
include_directories(
    ${PROJECT_SOURCE_DIR}/src/base
    ${PROJECT_SOURCE_DIR}/src/net
    ${PROJECT_SOURCE_DIR}/src/http
    ${PROJECT_SOURCE_DIR}/src/ai   # 【新增】让 webserver 能找到 AIDiagnostics.hpp
    ${PROJECT_SOURCE_DIR}/src
)

# 自动搜集各模块源文件
file(GLOB SRC_BASE ${PROJECT_SOURCE_DIR}/src/base/*.cpp)
file(GLOB SRC_NET ${PROJECT_SOURCE_DIR}/src/net/*.cpp)
file(GLOB SRC_HTTP ${PROJECT_SOURCE_DIR}/src/http/*.cpp)

# 【关键点】手动指定 AI 客户端代码
# 注意：千万不要用 GLOB 搜集 src/ai/*.cpp，因为那会把 main_ai.cpp 也加进来！
set(SRC_AI_CLIENT ${PROJECT_SOURCE_DIR}/src/ai/AIDiagnostics.cpp)

# 生成 WebServer 可执行文件
add_executable(webserver
    main.cpp
    ${SRC_BASE}
    ${SRC_NET}
    ${SRC_HTTP}
    ${SRC_AI_CLIENT}
)

# WebServer 只需要链接线程库，不需要 llama
target_link_libraries(webserver Threads::Threads)
target_compile_options(webserver PRIVATE -Wall -Wextra -pthread)

# =============================================================
# 2. AI Server (独立 AI 进程) 配置
# =============================================================
# 【新增】查找 Faiss 库
find_package(OpenMP REQUIRED)
find_package(faiss REQUIRED)
# 生成 AI Server 可执行文件
add_executable(ai_server ${PROJECT_SOURCE_DIR}/src/ai/main_ai.cpp)

# 为 AI Server 单独添加 Llama 头文件路径
target_include_directories(ai_server PRIVATE
    ${PROJECT_SOURCE_DIR}/src/ai      # 找到 AIProtocol.hpp
    ${LLAMA_ROOT}/include             # 找到 llama.h
    ${LLAMA_ROOT}/ggml/include        # 找到 ggml.h (新版依赖)
)

# 指定库文件搜索路径 (找到 libllama.so / libggml.so)
target_link_directories(ai_server PRIVATE
    ${LLAMA_ROOT}/build/bin
)

# 链接库：llama, ggml, 以及系统库
# 注意：如果是静态链接可能需要调整顺序或添加 -lcudart
target_link_libraries(ai_server
    llama
    ggml
    faiss
    Threads::Threads
    dl
)

# 【重要】设置运行时库路径 (RPATH)
# 这样运行 ./ai_server 时能自动找到 libllama.so，不需要设置 LD_LIBRARY_PATH
set_target_properties(ai_server PROPERTIES
    INSTALL_RPATH "${LLAMA_ROOT}/build/bin"
    BUILD_WITH_INSTALL_RPATH TRUE
)