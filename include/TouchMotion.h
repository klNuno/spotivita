#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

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

// A quick stroke sideways. Times are in ms.
class Swipe {
 public:
    void down(float x, float y, uint64_t at) {
        x_ = x;
        y_ = y;
        at_ = at;
        over_ = false;
    }

    // Where the finger is, or was when it lifted: -1 once it went left far
    // enough, 1 for right. A finger that takes its time, or goes up or down,
    // means something else until it lifts.
    int reach(float x, float y, uint64_t at) {
        if (over_) return 0;
        const float dx = x - x_;
        over_ = at - at_ > LONGEST_MS || fabsf(dx) >= FAR;
        if (at - at_ > LONGEST_MS || fabsf(dx) < FAR || fabsf(dx) <= fabsf(y - y_)) return 0;
        return dx < 0.0f ? -1 : 1;
    }

    float x() const { return x_; }
    float y() const { return y_; }

 private:
    static constexpr float FAR = 80.0f;
    static constexpr uint64_t LONGEST_MS = 400;

    float x_ = 0.0f, y_ = 0.0f;
    uint64_t at_ = 0;
    bool over_ = true;
};
