import urllib.request
import urllib.error

def send_request(path):
    url = f"http://127.0.0.1:8080{path}"
    print(f"\n==================================================")
    print(f"🚀 正在发送请求: {url}")
    
    try:
        # 发送 GET 请求，设置 5 秒超时
        req = urllib.request.Request(url, method="GET")
        with urllib.request.urlopen(req, timeout=5) as response:
            status = response.getcode()
            body = response.read().decode('utf-8')
            print(f"📥 网关响应 (状态码: {status}):\n{body}")
            
    except urllib.error.HTTPError as e:
        # 专门捕获 500 等 HTTP 错误状态码（测试场景 2 会用到）
        print(f"📥 网关响应 (状态码: {e.code}):\n{e.read().decode('utf-8')}")
    except urllib.error.URLError as e:
        print(f"❌ 连接失败! WebServer 启动了吗？错误信息: {e.reason}")
    except Exception as e:
        print(f"❌ 发生未知错误: {e}")
        
    print(f"==================================================\n")

def main():
    print("============================================")
    print("     🤖 Agent 诊断触发测试工具 (Python版)   ")
    print("============================================")

    while True:
        print("\n请选择要触发的测试场景:")
        print("  [1] 🟢 常规健康巡检 (触发 /trigger_ai)")
        print("  [2] 🔴 毒药日志注入 (触发 /test_poison, 强制熔断)")
        print("  [0] 退出")
        
        choice = input("👉 请输入选项 (0-2): ").strip()
        
        if choice == '1':
            send_request("/trigger_ai")
        elif choice == '2':
            send_request("/test_poison")
        elif choice == '0':
            print("退出测试工具。")
            break
        else:
            print("无效选项，请重新输入。")

if __name__ == "__main__":
    main()