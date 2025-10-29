//
// Created by guofuming on 2024/4/30.
//

#ifndef SF_SERVICES_OBJECT_POOL_H
#define SF_SERVICES_OBJECT_POOL_H

#include <vector>
#include <memory>
#include <mutex>
#include <condition_variable>
#include "noncopyable.h"

template <typename T>
class ObjectPool : noncopyable
{
public:
    using ObjectPtr = std::unique_ptr<T, std::function<void(T*)>>;
    using ObjectFactoryFunc = std::function<T*()>;

    explicit ObjectPool(int initSize = 0, int maxSize = 20, ObjectFactoryFunc factoryFunc = [] { return new T(); })
        : factoryFunc_(factoryFunc),
          poolSize_(initSize),
          maxSize_(maxSize)
    {
        for (int i = 0; i < poolSize_; ++i)
        {
            auto p = factoryFunc_();
            if (p)
            {
                pool_.emplace_back(p);
            }
        }
    }

    void setObjectFactoryFunc(ObjectFactoryFunc factoryFunc)
    {
        factoryFunc_ = factoryFunc;
    }

    ObjectPtr get()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        while (pool_.empty())
        {
            if (poolSize_ < maxSize_)
            {
                auto p = factoryFunc_();
                if (p)
                {
                    pool_.emplace_back(p);
                    poolSize_++;
                }
            }
            else
            {
                notEmpty_.wait(lock);
            }
        }

        T* obj = pool_.back().release();
        pool_.pop_back();
        ObjectPtr ptr(obj, [this](T* t)
        {
            returnObject(t);
        });
        return std::move(ptr);
    }

    int poolSize() const
    {
        return poolSize_;
    }

    int borrowNum()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return poolSize_ - pool_.size();
    }

private:
    void returnObject(T* obj)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pool_.emplace_back(obj);
        notEmpty_.notify_one();
    }

    ObjectFactoryFunc factoryFunc_;
    int poolSize_;
    int maxSize_;
    mutable std::mutex mutex_;
    std::condition_variable notEmpty_;
    std::vector<std::unique_ptr<T>> pool_;
};

#endif //SF_SERVICES_OBJECT_POOL_H
