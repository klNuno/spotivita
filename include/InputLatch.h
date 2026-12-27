#pragma once

#include <cstdint>

// One look at the pad and the front panel.
struct InputFrame {
    bool touch = false;
    float x = 0.0f, y = 0.0f;
    uint32_t buttons = 0;
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
};

// The console samples the pad 60 times a second and keeps the last ones. A
// button or a tap that came and went while a frame was slow to draw is in
// there, and still counts for the next frame.
class InputLatch {
 public:
    // Before the samples of each look, given in any order.
    void look() {
        pad_.look();
        panel_.look();
    }

    void pad(uint64_t at, uint32_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry) {
        if (pad_.isNew(at)) pressed_ |= buttons;
        if (!pad_.isLast(at)) return;
        now_.buttons = buttons;
        now_.lx = lx;
        now_.ly = ly;
        now_.rx = rx;
        now_.ry = ry;
    }

    void panel(uint64_t at, bool touch, float x, float y) {
        if (touch && panel_.isNew(at)) {
            touched_ = true;
            tapX_ = x;
            tapY_ = y;
        }
        if (!panel_.isLast(at)) return;
        now_.touch = touch;
        now_.x = x;
        now_.y = y;
    }

    const InputFrame &now() const { return now_; }

    // For the frame after `before`: the state now, with what came and went
    // since. The frame that follows then sees it released.
    InputFrame take(const InputFrame &before) {
        InputFrame frame = now_;
        frame.buttons |= pressed_ & ~before.buttons;
        if (touched_ && !frame.touch && !before.touch) {
            frame.touch = true;
            frame.x = tapX_;
            frame.y = tapY_;
        }
        forget();
        return frame;
    }

    // Something came that no frame showed yet.
    bool pending() const { return pressed_ != 0 || touched_; }

    void forget() {
        pressed_ = 0;
        touched_ = false;
    }

 private:
    // Times of the samples of one device.
    struct Clock {
        uint64_t seen = 0;     // the last one of the look before
        uint64_t newest = 0;
        void look() { seen = newest; }
        bool isNew(uint64_t at) const { return at > seen; }
        bool isLast(uint64_t at) {
            if (at < newest) return false;
            newest = at;
            return true;
        }
    };

    Clock pad_, panel_;
    InputFrame now_;
    uint32_t pressed_ = 0;
    bool touched_ = false;
    float tapX_ = 0.0f, tapY_ = 0.0f;
};
