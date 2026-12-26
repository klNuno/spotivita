#pragma once

#include <psp2/kernel/processmgr.h>
#include <algorithm>
#include <cstdint>

// When the screen has to be drawn again (GUI thread).
//
// Each frame, whatever moves by itself says when it next looks different: a
// spinner in 33 ms, the clock at the next second, the lyrics at the next line.
// Nothing is drawn in between, so a song playing costs one frame a second.
namespace Frames {

// Catches whatever forgot to ask.
constexpr uint64_t IDLE_US = 1000000;
// Motion that does not follow a finger: spinners, the Aero disc.
constexpr int ANIMATION_MS = 33;

inline uint64_t &due() {
    static uint64_t us = 0;
    return us;
}

// Start of a frame: forget what the last one asked for.
inline void begin() { due() = sceKernelGetProcessTimeWide() + IDLE_US; }

// What was just drawn changes in `ms`.
inline void within(int64_t ms) {
    due() = std::min(due(), sceKernelGetProcessTimeWide() + static_cast<uint64_t>(std::max<int64_t>(ms, 0)) * 1000);
}

// A short transition: from 0 to 1 in `ms`, slowing down at the end. It asks
// for the next frame until it is over.
class Transition {
 public:
    explicit Transition(int ms) : lengthUs_(static_cast<uint64_t>(ms) * 1000) {}
    void start() { startUs_ = sceKernelGetProcessTimeWide(); }
    float at() const {
        const uint64_t passed = sceKernelGetProcessTimeWide() - startUs_;
        if (startUs_ == 0 || passed >= lengthUs_) return 1.0f;
        within(0);
        const float left = 1.0f - static_cast<float>(passed) / static_cast<float>(lengthUs_);
        return 1.0f - left * left * left;
    }

 private:
    uint64_t lengthUs_;
    uint64_t startUs_ = 0;
};

}  // namespace Frames
