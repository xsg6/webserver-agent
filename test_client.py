import socket
import struct

# 必须和 C++ 里监听的路径一致
AI_SOCK_PATH = "/tmp/webserver_ai.sock"

def send_fake_crash_log():
    # 1. 伪造一段 C++ 网关崩溃日志 (模拟段错误)
    fake_log = """[FATAL] Segmentation fault (core dumped)
Thread 3 "reactor_worker" received signal SIGSEGV, Segmentation fault.
0x0000000000405a4f in TcpConnection::handleRead (this=0x0) at src/net/TcpConnection.cpp:88
88          int bytes_read = ::read(channel_->fd(), buffer_, sizeof(buffer_));
Context:
Object 'this' is a nullptr. Possible use-after-free in Reactor thread pool when connection closed asynchronously."""

    payload_bytes = fake_log.encode('utf-8')
    
    # 2. 构造 8 字节二进制 Header
    # '<II' 代表两个 Little-Endian (小端序) 的 32 位无符号整数
    # 第一个 1 代表 AIMsgType::FAULT_ANALYSIS
    # 第二个是 payload 的长度
    header = struct.pack('<II', 1, len(payload_bytes))

    try:
        print("[Client] 正在连接 C++ AI 诊断服务端...")
        client = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        client.connect(AI_SOCK_PATH)
        
        print(f"[Client] 连接成功！正在发送 {len(payload_bytes)} 字节的崩溃日志...")
        # 3. 发送头部和数据
        client.sendall(header)
        client.sendall(payload_bytes)
        
        print("[Client] 发送完毕，正在等待 AI 大模型推理生成诊断报告 (可能需要几秒到十几秒)...\n")
        
        # 4. 接收 C++ 返回的分析结果
        resp_len_data = client.recv(4)
        if resp_len_data:
            resp_len = struct.unpack('<I', resp_len_data)[0]
            # 循环读取直到收完所有数据
            resp_bytes = b""
            while len(resp_bytes) < resp_len:
                chunk = client.recv(resp_len - len(resp_bytes))
                if not chunk: break
                resp_bytes += chunk
                
            print("================== 🤖 AI 最终诊断报告 ==================")
            print(resp_bytes.decode('utf-8'))
            print("========================================================")
        else:
            print("[-] 服务端断开连接，未返回数据。")
            
        client.close()
        
    except Exception as e:
        print(f"[-] 测试失败: {e}")
        print("请确认 ./ai_server 是否已经在运行，并监听了 /tmp/webserver_ai.sock")

if __name__ == "__main__":
    send_fake_crash_log()