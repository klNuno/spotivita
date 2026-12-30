// Passes things from one thread to another, in order. Some of the threads have
// no pthread record: this waits on a condition of the Vita's kernel, with what
// it looks at under the mutex of that condition.
#pragma once
#include <psp2/kernel/threadmgr.h>
#include <algorithm>
#include <deque>
#include <utility>

template <class T>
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

 public:
    Queue() = default;
    Queue(const Queue &) = delete;
    Queue &operator=(const Queue &) = delete;
    ~Queue() {
        sceKernelDeleteCond(ready);
        sceKernelDeleteMutex(lock);
    }

    // Also opens the queue again after clear().
    void push(T value) {
        Guard guard(lock);
        items.emplace_back(std::move(value));
        closed = false;
        sceKernelSignalCond(ready);
    }

    // Drops what waits, and frees whoever waits for more.
    void clear() {
        Guard guard(lock);
        items.clear();
        // A later push must not give an old waiter a new stream's data.
        ++generation;
        closed = true;
        sceKernelSignalCondAll(ready);
    }

    // The next one. False after so long without any, or when clear() came first.
    bool wtpop(T &value, long milliseconds) {
        SceUInt32 left = std::min(4294967L, std::max(milliseconds, 0L)) * 1000U;
        Guard guard(lock);
        const auto initial = generation;
        while (generation == initial && !closed) {
            if (!items.empty()) {
                value = std::move(items.front());
                items.pop_front();
                return true;
            }
            if (left == 0 || sceKernelWaitCond(ready, &left) < 0) break;
        }
        return false;
    }
};
