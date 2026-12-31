// The console's sound, as the test of VitaAudioSink sees and breaks it.
#pragma once

#include <atomic>
#include <chrono>  // NOLINT
#include <cstdint>
#include <mutex>   // NOLINT
#include <thread>  // NOLINT
#include <vector>

struct Port {
    static inline std::atomic<bool> refuses{false};   // to open
    static inline std::atomic<int> failing{0};        // the next blocks, -1: until opened again
    static inline std::atomic<bool> background{true};   // the right to play there
    static inline std::atomic<int> opened{0}, released{0}, acquired{0}, calls{0}, volume{0};
    static inline std::mutex mutex;
    static inline std::vector<int> heard;   // the first sample of each block taken
    static inline std::vector<int16_t> left;   // every sample of one side
    static size_t blocks() {
        std::lock_guard<std::mutex> guard(mutex);
        return heard.size();
    }
};

inline int sceAppMgrReleaseBgmPort() { return 0; }
inline int sceAppMgrAcquireBgmPort() {
    Port::acquired++;
    return Port::background ? 0 : -1;
}
