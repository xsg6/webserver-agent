#ifndef CALLBACKS_H
#define CALLBACKS_H
#include<functional>
#include<memory>
#include<functional>
class Buffer;
class TcpConnection;
using TcpConnectionPtr=std::shared_ptr<TcpConnection>;
//建立/断开连接的回调
using ConnectionCallback=std::function<void(const TcpConnectionPtr&)>;
//接收数据的回调
using MessageCallback=std::function<void(const TcpConnectionPtr&,Buffer*)>;
//消息处理完成之后的回调
using WriteCompleteCallback=std::function<void(const TcpConnectionPtr&)>;
// 关闭回调 (TcpConnection -> TcpServer)
// 内部使用，用于从 Server 的 map 中移除自己
using CloseCallback = std::function<void (const TcpConnectionPtr&)>;
#endif // CALLBACKS_HPP 