#ifndef HEAPTIMER_HPP
#define HEAPTIMER_HPP

#include <vector>
#include <unordered_map>
#include <time.h>
#include <algorithm>
#include <arpa/inet.h>
#include <functional>
#include <assert.h>
#include <chrono>

typedef std::function<void()> timeoutCallback;
typedef std::chrono::high_resolution_clock Clock;
typedef std::chrono::milliseconds MS;

struct TimerNode{
    int id;
    Clock::time_point expires;
    timeoutCallback cb;
    // 重载 <，用于堆比较
    bool operator<(const TimerNode& t) const{
        return expires < t.expires;
    }
};

class heapTimer{
private:
    std::vector<TimerNode> heap_;
    std::unordered_map<int,size_t> ref_; // 映射：fd -> heap下标

    void del_(size_t i){ 
        // [FIX] 移除 i>=0，因为 size_t 永远 >= 0
        assert(!heap_.empty() && i < heap_.size());
        
        size_t n = heap_.size() - 1;
        if(i < n){
            swapNode_(i, n);
            if(!siftDown_(i, n)){
                siftUp_(i);
            }
        }
        ref_.erase(heap_.back().id);
        heap_.pop_back();
    }

    void siftUp_(size_t i){
        // [FIX] 修复死循环：size_t j>=0 永远为真。改为判断 i>0
        while(i > 0){
            size_t j = (i - 1) / 2;
            if(heap_[j] < heap_[i]){ 
                break;
            }
            swapNode_(i, j);
            i = j;
        }
    }

    bool siftDown_(size_t index, size_t n){ 
        // [FIX] 移除 index>=0
        assert(index < heap_.size());
        size_t i = index;
        size_t j = i * 2 + 1;
        while(j < n){
            if(j + 1 < n && heap_[j + 1] < heap_[j]) j++;
            if(heap_[i] < heap_[j]) break;
            swapNode_(i, j);
            i = j;
            j = i * 2 + 1;
        }
        return i > index;
    }

    void swapNode_(size_t i, size_t j){
        // [FIX] 移除 >=0
        assert(i < heap_.size() && j < heap_.size());
        std::swap(heap_[i], heap_[j]);
        ref_[heap_[i].id] = i;
        ref_[heap_[j].id] = j;
    }

public:
    heapTimer(){ heap_.reserve(64); }
    ~heapTimer(){ clear(); }

    void adjust(int fd, int timeout){
        assert(!heap_.empty() && ref_.count(fd));
        heap_[ref_[fd]].expires = Clock::now() + MS(timeout);
        siftDown_(ref_[fd], heap_.size());
    }

    void add(int id, int timeout, const timeoutCallback& cb){
        assert(id >= 0);
        size_t i;
        if(ref_.count(id) == 0){
            // 新节点：插到尾部，上浮
            i = heap_.size();
            ref_[id] = i;
            heap_.push_back({id, Clock::now() + MS(timeout), cb});
            siftUp_(i);
        }else{
            // 已有节点：更新时间，下沉
            i = ref_[id];
            heap_[i].expires = Clock::now() + MS(timeout);
            heap_[i].cb = cb;
            siftDown_(i, heap_.size());
        }
    }

    // 删除指定id的定时器（并触发回调）
    // 注意：如果是 lazy delete 模式，通常这里不触发回调，看你业务需求
    // 你原代码是触发的，这里保留原逻辑
    void doWork(int id){
        if(heap_.empty() || ref_.count(id) == 0){
            return;
        }
        size_t i = ref_[id];
        TimerNode node = heap_[i];
        node.cb();
        del_(i);
    }

    void tick(){
        if(heap_.empty()){ return; } 
        while(!heap_.empty()){
            TimerNode node = heap_.front();
            // 如果还有时间才过期，就退出
            if(std::chrono::duration_cast<MS>(node.expires - Clock::now()).count() > 0){
                break; 
            }
            // 过期了，执行回调并弹出
            node.cb();
            pop();
        }
    }

    void pop(){
        assert(!heap_.empty());
        del_(0);
    }

    void clear(){
        ref_.clear();
        heap_.clear();
    }

    int getNextTick(){
        tick();
        int64_t res = -1;
        if(!heap_.empty()){
            res = std::chrono::duration_cast<MS>(heap_.front().expires - Clock::now()).count();
            if(res < 0) res = 0;
        }
        return static_cast<int>(res);
    }
};

#endif // HEAPTIMER_HPP