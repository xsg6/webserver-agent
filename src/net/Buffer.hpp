#ifndef BUFFER_HPP
#define BUFFER_HPP 
#include<vector>
#include<string>
#include<algorithm>
#include<cstring>
#include <sys/uio.h>
class Buffer { 
private:
    std::vector<char> buffer_;
    size_t writerIndex_;//写指针
    size_t readIndex_;//读指针
    char* begin(){return &*buffer_.begin();}//需读写
    const char*begin() const{return &*buffer_.begin();}//仅读
    void makeSpace(size_t len){
        if(writableBytes()+prependableBytes()<len+kCheapPrepend){//大小不够，扩容
            buffer_.resize(writerIndex_+len);
        }else{
            size_t readable=readableBytes();
            std::copy(begin()+readIndex_,begin()+writerIndex_,begin()+kCheapPrepend);
            readIndex_=kCheapPrepend;
            writerIndex_=readIndex_+readable;
        }
    }
    size_t prependableBytes() const{
        return readIndex_;
    }

public:
    static const int kCheapPrepend=8;//预留空间
    static const int kInitialSize=1024;//缓冲区大小byte
    explicit Buffer(size_t initialSize=kInitialSize):buffer_(kCheapPrepend+initialSize),writerIndex_(kCheapPrepend),readIndex_(kCheapPrepend){}
    //可读字节
    size_t readableBytes() const{
        return writerIndex_-readIndex_;
    }
    //可写字节
    size_t writableBytes() const{
        return buffer_.size()-writerIndex_;
    }
    //返回读指针
    const char* peek() const{
        return begin()+readIndex_;
    }
    //消费长为len的数据
    void retrieve(size_t len){
        if(len<readableBytes()){
            readIndex_+=len;
        }else{
            retrieveAll();
        }
    }
    void retrieveAll(){
        readIndex_=kCheapPrepend;
        writerIndex_=kCheapPrepend;
    }
    //高水位缩容机制，默认阈值64KB
    void shrink(size_t threshold=65536){
        //容量超阈值
        if(buffer_.capacity()>threshold){
            //Swap Trick
            std::vector<char>nerBuffer(kCheapPrepend+kInitialSize);
            buffer_.swap(nerBuffer);
            //重置读写指针
            readIndex_=kCheapPrepend;
            writerIndex_=kCheapPrepend;
        }
    }
    //转回string
    std::string retrieveAllAsString(){
        return retrieveAsString(readableBytes());
    }
    std::string retrieveAsString(size_t len){
        std::string result(peek(),len);
        retrieve(len);
        return result;
    }
    //重载
    void append(const char*data,size_t len){
        ensureWritableBytes(len);
        std::copy(data,data+len,beginWrite());
        writerIndex_+=len;
    }
    void append(const std::string& str){
        append(str.data(),str.size());
    }
    //确保空间够写
    void ensureWritableBytes(size_t len){
        if(writableBytes()<len){
            makeSpace(len);
        }
    }
    void hasWritten(size_t len) {
        writerIndex_ += len;
    }
    char* beginWrite(){return begin()+writerIndex_;}
    const char* beginWrite() const{return begin()+writerIndex_;}
    //读数据到Buffer中
    ssize_t readFd(int fd,int* saveErrno){
        char extrabuf[65536];
        struct iovec vec[2];//iovec的意义是告诉内核，把数据写入到iov_base指向的缓冲区中，iov_len表示缓冲区的大小，可以一次读写不连续内存
        const size_t writable=writableBytes();
        vec[0].iov_base = beginWrite();
        vec[0].iov_len = writable;
        vec[1].iov_base = extrabuf;
        vec[1].iov_len = sizeof(extrabuf);
        const int iovcnt = (writable < sizeof(extrabuf)) ? 2 : 1;
        const ssize_t n = readv(fd, vec, iovcnt);
        if(n<0){
            *saveErrno=errno;
        }else if(static_cast<size_t>(n)<=writable){
            writerIndex_+=n;
        }else{
            writerIndex_=buffer_.size();
            append(extrabuf,n-writable);
        }
        return n;
    }

};
#endif