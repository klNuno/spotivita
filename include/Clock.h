#pragma once

#include <psp2/power.h>
#include <cstdint>

// The processor's speed. The system leaves an application at 333 MHz; 444 is
// the fastest it sells to games. Fast while someone touches the console or
// waits for something, back to normal once it is only playing.
class Clock {
 public:
    void update(bool busy, uint64_t now) {
        if (busy) calmAt_ = now + CALM_US;
        const bool fast = now < calmAt_;
        if (fast == fast_) return;
        fast_ = fast;
        scePowerSetArmClockFrequency(fast ? FAST_MHZ : NORMAL_MHZ);
    }

 private:
    static constexpr int NORMAL_MHZ = 333, FAST_MHZ = 444;
    static constexpr uint64_t CALM_US = 3000000;   // no back and forth between two taps

    uint64_t calmAt_ = 0;
    bool fast_ = false;
};
