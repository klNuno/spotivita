// The Vita process clock, moved by hand in the tests.
#pragma once

#include <cstdint>

inline uint64_t &fake_clock_us() {
    static uint64_t us = 1000000;
    return us;
}

inline uint64_t sceKernelGetProcessTimeWide() { return fake_clock_us(); }
