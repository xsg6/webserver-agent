#ifndef LOGGER_HPP
#define LOGGER_HPP
#include<thread>
#include <fstream>
#include <mutex>
#include <ctime>
#include "blockQueue.hpp"
enum class LogLevel {
    DEBUG,
    INFO,
    WARNING,
    ERROR
};

class AsyncLogger {
private:
    std::ofstream m_logFile;
    std::mutex m_mutex;
    LogLevel m_logLevel;//日志级别
    bool m_isAsync;//是否异步
    BlockQueue<std::string>*m_logQueue;//日志缓冲队列
    std::thread* m_writeThread;//后台异步写线程
    AsyncLogger();
    ~AsyncLogger();
    //后台写线程循环写
    void asyncWriteLog();
    AsyncLogger(const AsyncLogger&) = delete;
    AsyncLogger& operator=(const AsyncLogger&) = delete;

    std::string levelToString(LogLevel level);
    //新增缓冲日志
    std::deque<std::string>m_recentLogs;
    std::mutex m_recentMutex;//保护缓冲区的锁
public:
    static AsyncLogger& getInstance();
    void init(const std::string& logFile = "webserver.log");
    
    void log(LogLevel level, const std::string& message);
// 便捷函数
    void debug(const std::string& msg) { log(LogLevel::DEBUG, msg); }
    void info(const std::string& msg) { log(LogLevel::INFO, msg); }
    void warning(const std::string& msg) { log(LogLevel::WARNING, msg); }
    void error(const std::string& msg) { log(LogLevel::ERROR, msg); }
    
    //接口：获取最近N条日志
    std::string getRecentLogs(int count=50);
    std::string getCurrentTime();
};

#endif // LOGGER_HPP