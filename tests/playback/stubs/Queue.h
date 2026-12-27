// Test double for patch/Queue.h, which waits on Vita kernel objects.
#pragma once

#include <chrono>              // NOLINT
#include <condition_variable>  // NOLINT
#include <deque>
#include <mutex>               // NOLINT
#include <utility>

namespace bell {
template <class T>
class Queue {
 public:
    void push(T value) {
        std::lock_guard<std::mutex> guard(mutex_);
        items_.push_back(std::move(value));
        closed_ = false;
        ready_.notify_one();
    }
    bool wtpop(T &value, long milliseconds) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!ready_.wait_for(lock, std::chrono::milliseconds(milliseconds), [this] { return closed_ || !items_.empty(); })) {
            return false;
        }
        if (items_.empty()) return false;
        value = std::move(items_.front());
        items_.pop_front();
        return true;
    }
    void clear() {
        std::lock_guard<std::mutex> guard(mutex_);
        items_.clear();
        closed_ = true;   // like the real one: frees the waiting thread
        ready_.notify_all();
    }

 private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<T> items_;
    bool closed_ = false;
};
}  // namespace bell
