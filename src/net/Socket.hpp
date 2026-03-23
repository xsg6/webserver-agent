#ifndef SOCKET_HPP
#define SOCKET_HPP

#include <sys/socket.h>
#include <netinet/in.h>//调用sockaddr_in
#include <arpa/inet.h>//处理ip地址
#include <unistd.h>//包含socket的操作函数
#include <fcntl.h>//获取fd的控制模式
#include <cstring>//std命名空间下的string
#include <string>
#include <memory>
#include <utility>

class Socket {
private:
    int sockfd;
    struct sockaddr_in addr;
    bool isValid;

    // 保留这个私有构造函数（给 acceptUnique 用）
    explicit Socket(int existing_fd, const struct sockaddr_in& peer_addr);

public:
    // 【修改 1】默认构造函数：只负责创建一个 TCP Socket
    // 去掉了 int 参数，避免和下面的 fd 构造函数冲突
    Socket();

    // 【修改 2】包装构造函数：只接受 fd (给 TcpConnection 用)
    explicit Socket(int fd);

    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    Socket(Socket&& other) noexcept;
    Socket& operator=(Socket&& other) noexcept;

    ~Socket();

    // ... 其他函数保持不变 ...
    bool setReuseAddr();
    bool bind(const std::string& ip, int port);//绑定ip和端口
    bool listen(int backlog = 128);
    std::unique_ptr<Socket> acceptUnique();
    bool connect(const std::string& ip, int port);
    ssize_t send(const void* data, size_t length);
    ssize_t recv(void* buffer, size_t length);
    void close();
    int getFd() const;
    bool is_valid() const;
    bool setNonBlocking();
    bool setTimeout(int seconds);
    
    // 【别忘了】releaseFd 也要保留声明
    int releaseFd();
    // 【新增】开启/关闭 TCP KeepAlive
    void setKeepAlive(bool on);
    void setTcpNoDelay(bool on);
};

#endif // SOCKET_HPP