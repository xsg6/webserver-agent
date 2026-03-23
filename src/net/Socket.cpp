#include "Socket.hpp"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <cerrno>
#include <cstring> // for std::memset
#include <netinet/tcp.h> // 【新增】必须包含这个，否则找不到 TCP_NODELAY
// ===================== [MOD 1] 默认构造：创建新 TCP socket =====================
// 修改原因：原 Socket(int type) 与 Socket(int fd) 冲突，改为无参默认创建 TCP
Socket::Socket() : sockfd(-1), isValid(false) {
    // 默认创建 TCP 流式套接字
    sockfd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) {
        return;
    }
    isValid = true;
    std::memset(&addr, 0, sizeof(addr));
}

// ===================== [MOD 2] 包装构造：接管已有 fd =====================
// 给 TcpConnection 使用
Socket::Socket(int fd) : sockfd(fd), isValid(fd >= 0) {
    std::memset(&addr, 0, sizeof(addr));
}

// ===================== [MOD 3] 私有构造：accept 专用 =====================
Socket::Socket(int existing_fd, const struct sockaddr_in& peer_addr)
    : sockfd(existing_fd), addr(peer_addr), isValid(existing_fd >= 0) {}

// ===================== move 构造/赋值 =====================
Socket::Socket(Socket&& other) noexcept
    : sockfd(other.sockfd), addr(other.addr), isValid(other.isValid) {
    other.sockfd = -1;
    other.isValid = false;
    std::memset(&other.addr, 0, sizeof(other.addr));
}

Socket& Socket::operator=(Socket&& other) noexcept {
    if (this != &other) {
        close();
        sockfd = other.sockfd;
        addr = other.addr;
        isValid = other.isValid;

        other.sockfd = -1;
        other.isValid = false;
        std::memset(&other.addr, 0, sizeof(other.addr));
    }
    return *this;
}

Socket::~Socket() {
    close();
}

// ===================== 成员函数实现 =====================

bool Socket::setReuseAddr() {//复用处于time_wait的端口，一端口绑多ip
    if (!isValid) return false;
    int reuse = 1;
    return ::setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0;
}

bool Socket::bind(const std::string& ip, int port) {
    if (!isValid) return false;

    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = inet_addr(ip.c_str());

    if (::bind(sockfd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {//::是全局命名空间，linux底层调用
        isValid = false;
        return false;
    }
    return true;
}

bool Socket::listen(int backlog) {
    if (!isValid) return false;
    if (::listen(sockfd, backlog) < 0) {//backlog参数，允许同时全连接(完成三次握手)的队列长度，半连接：三次握手未完成
        isValid = false;
        return false;
    }
    return true;
}

std::unique_ptr<Socket> Socket::acceptUnique() {
    if (!isValid) return nullptr;

    struct sockaddr_in client_addr;
    socklen_t client_len = sizeof(client_addr);

    // 优先用 accept4 设置非阻塞，非阻塞意义是无论是否成功都会立即返回，配合epoll监听，可以一次处理多个连接
    int client_fd = ::accept4(sockfd, (struct sockaddr*)&client_addr, &client_len, SOCK_NONBLOCK);
    if (client_fd < 0) {
        if (errno == ENOSYS) {
            client_fd = ::accept(sockfd, (struct sockaddr*)&client_addr, &client_len);
            if (client_fd < 0) return nullptr;
        } else {
            return nullptr;
        }
    }

    // 调用私有构造函数
    return std::unique_ptr<Socket>(new Socket(client_fd, client_addr));
}
//这里的connect是客户端发起连接请求，三次握手
bool Socket::connect(const std::string& ip, int port) {
    if (!isValid) return false;

    struct sockaddr_in server_addr;
    std::memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    server_addr.sin_addr.s_addr = inet_addr(ip.c_str());

    if (::connect(sockfd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        if (errno == EINPROGRESS) {
            return true;
        }
        isValid = false;
        return false;
    }
    return true;
}

ssize_t Socket::send(const void* data, size_t length) {
    if (!isValid || !data || length == 0) return -1;

    while (true) {
        ssize_t n = ::send(sockfd, data, length, 0);
        if (n >= 0) return n;
        if (errno == EINTR) continue;
        return -1;
    }
}

ssize_t Socket::recv(void* buffer, size_t length) {
    if (!isValid || !buffer || length == 0) return -1;

    while (true) {
        ssize_t n = ::recv(sockfd, buffer, length, 0);
        if (n >= 0) return n;
        if (errno == EINTR) continue;
        return -1;
    }
}

void Socket::close() {
    if (sockfd >= 0) {
        ::close(sockfd);
        sockfd = -1;
    }
    isValid = false;
}

int Socket::getFd() const {
    return sockfd;
}

bool Socket::is_valid() const {
    return isValid;
}

//设置非阻塞
bool Socket::setNonBlocking() {
    if (!isValid) return false;
    int flags = fcntl(sockfd, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(sockfd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool Socket::setTimeout(int seconds) {
    if (!isValid) return false;

    struct timeval tv;
    tv.tv_sec = seconds;
    tv.tv_usec = 0;

    if (setsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0) return false;
    if (setsockopt(sockfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) < 0) return false;
    return true;
}

// [MOD] 释放 fd 所有权
int Socket::releaseFd() {
    int temp = sockfd;
    sockfd = -1;
    isValid = false;
    return temp;
}
void Socket::setKeepAlive(bool on) {
    int optval = on ? 1 : 0;
    ::setsockopt(sockfd, SOL_SOCKET, SO_KEEPALIVE, &optval, sizeof(optval));
    // 这里没有检查返回值，因为 KeepAlive 设置失败通常不致命
    // 如果需要更严谨，可以加上错误日志
}
void Socket::setTcpNoDelay(bool on) {
    int optval = on ? 1 : 0;
    ::setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, &optval, sizeof(optval));
}