#pragma once

#include <psp2/kernel/threadmgr.h>
#include <algorithm>
#include <deque>
#include <utility>

namespace bell {
// bell also calls this from threads without a pthread record. Wait directly
// on a Vita kernel condition, with the predicate protected by its mutex.
template<class T>
class Queue {
    SceUID lock = sceKernelCreateMutex("stream queue", 0, 0, nullptr);
    SceUID ready = sceKernelCreateCond("stream ready", 0, lock, nullptr);
    std::deque<T> items;
    unsigned generation = 0;
    bool closed = false;

    struct Guard {
        SceUID id;
        explicit Guard(SceUID id) : id(id) { sceKernelLockMutex(id, 1, nullptr); }
        ~Guard() { sceKernelUnlockMutex(id, 1); }
    };

    bool take(T &value, SceUInt32 *timeout) {
        Guard guard(lock);
        const auto initial = generation;
        while (generation == initial && !closed) {
            if (!items.empty()) {
                value = std::move(items.front());
                items.pop_front();
                return true;
            }
            if (timeout && !*timeout) break;
            if (sceKernelWaitCond(ready, timeout) < 0) break;
        }
        return false;
    }

 public:
    Queue() = default;
    Queue(const Queue &) = delete;
    Queue &operator=(const Queue &) = delete;
    ~Queue() {
        sceKernelDeleteCond(ready);
        sceKernelDeleteMutex(lock);
    }

    void push(T value) {
        Guard guard(lock);
        items.emplace_back(std::move(value));
        closed = false;
        sceKernelSignalCond(ready);
    }
    void clear() {
        Guard guard(lock);
        items.clear();
        // A later push must not give an old waiter a new stream's data.
        ++generation;
        closed = true;
        sceKernelSignalCondAll(ready);
    }
    bool pop(T &value) { return wtpop(value, 0); }
    bool wpop(T &value) { return take(value, nullptr); }
    bool wtpop(T &value, long milliseconds = 1000) {
        SceUInt32 budget = std::min(4294967L, std::max(milliseconds, 0L)) * 1000U;
        return take(value, &budget);
    }
    int size() const {
        Guard guard(lock);
        return static_cast<int>(items.size());
    }
    bool isEmpty() const { return size() == 0; }
    bool isExit() const {
        Guard guard(lock);
        return closed;
    }
};
}  // namespace bell
