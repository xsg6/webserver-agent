#pragma once
#include<vector>
#include<memory>
#include<utility>
template<typename T>
class TlsObjectPool{
public:
    //获取对象（返回带有自定义删除器的shared_ptr）
    template<typename... Args>
    static std::shared_ptr<T> get(Args&&... args){
        auto& pool=getLocalPool();
        T* ptr=nullptr;
        if(pool.empty()){
            //池子空，new一个对象
            ptr=new T();
        }else{
            //非空
            ptr=pool.back();
            pool.pop_back();
        }
        //调用reset重新初始化
        ptr->reset(std::forward<Args>(args)...);
        //关键：返回shared_ptr,重写删除器
        return std::shared_ptr<T>(ptr,[](T* p){
            TlsObjectPool<T>::release(p);
        });
    }
    //将对象放回当前线程池
    static void release(T* obj){
        obj->clear();
        getLocalPool().push_back(obj);
    }
private:
    //获取当前线程的池
    static std::vector<T*>& getLocalPool(){
        static thread_local std::vector<T*> pool;
        return pool;
    }
};