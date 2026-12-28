#pragma once

#include <algorithm>
#include <cmath>

// A finger on a panel. The console gives it the same id until it lifts.
struct TouchPoint {
    int id = 0;
    float x = 0.0f, y = 0.0f;
};

// A scroll that follows a finger, then goes on by itself. Counted in time: a
// list flung while the frames are slow goes as far, in as long. The lengths
// are in frames of a 60 Hz screen, and may be a fraction of one.
class Glide {
 public:
    static float frames(float seconds) {
        // Nothing was drawn for a while: the screen does not jump for it.
        return std::min(seconds, 0.05f) * 60.0f;
    }

    void stop() { speed_ = 0.0f; }
    bool moving() const { return fabsf(speed_) > SLOWEST; }

    // The finger moved by dy pixels. One that rests before it lifts loses its speed.
    void follow(float dy, float frames) {
        const float kept = powf(0.6f, frames);
        speed_ = speed_ * kept + dy / frames * (1.0f - kept);
    }

    // The finger is gone: how far the list moves now.
    float coast(float frames) {
        const float kept = powf(DECAY, frames);
        const float moved = speed_ * (1.0f - kept) / (1.0f - DECAY);
        speed_ *= kept;
        return moved;
    }

 private:
    static constexpr float DECAY = 0.94f;
    static constexpr float SLOWEST = 0.4f;

    float speed_ = 0.0f;   // pixels a frame
};
