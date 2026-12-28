#pragma once

#include <chrono>  // NOLINT
#include <thread>  // NOLINT

using SceUInt = unsigned int;
inline int sceKernelDelayThread(SceUInt us) {
    std::this_thread::sleep_for(std::chrono::microseconds(us));
    return 0;
}
