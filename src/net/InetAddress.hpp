#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>
#include <string>

class InetAddress {
public:
    // 构造函数：监听本地端口 (默认 0.0.0.0)
    explicit InetAddress(uint16_t port, std::string ip = "0.0.0.0");

    // 构造函数：直接传入 sockaddr_in (通常用于 accept 拿到地址后包装)
    explicit InetAddress(const struct sockaddr_in& addr)
        : addr_(addr) {}

    std::string toIp() const;
    std::string toIpPort() const;
    uint16_t toPort() const;

    const struct sockaddr_in* getSockAddr() const { return &addr_; }
    void setSockAddr(const struct sockaddr_in& addr) { addr_ = addr; }

private:
    struct sockaddr_in addr_;
};