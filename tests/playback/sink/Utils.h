#pragma once

#include <cstddef>
#include <thread>  // NOLINT

inline bool start_pthread(void *(*fn)(void *), void *arg, size_t) {
    std::thread(fn, arg).detach();
    return true;
}
