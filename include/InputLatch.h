#pragma once

#include <cstdint>

#include "TouchMotion.h"

// One look at the pad and the front panel.
struct InputFrame {
    bool touch = false;
    float x = 0.0f, y = 0.0f;
    uint32_t buttons = 0;
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
};

// The console samples the pad 60 times a second and keeps the last ones. A
// button or a tap that came and went while a frame was slow to draw is in
// there, and still counts for the next frame. Fingers are told apart by their
// id: the second one on the panel moved the page under the first.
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

    // Oldest first: the finger that landed first is followed until it lifts,
    // and the others count for nothing until none is left.
    void panel(uint64_t at, const TouchPoint *points, int count) {
        if (!panel_.isLast(at)) return;
        const TouchPoint *found = nullptr;
        for (int i = 0; i < count; i++) {
            if (now_.touch && points[i].id == finger_) found = &points[i];
        }
        if (found == nullptr && count > 0 && !others_) {
            found = &points[0];
            finger_ = found->id;
            landed_++;
        }
        others_ = count > (found != nullptr ? 1 : 0);
        now_.touch = found != nullptr;
        if (found == nullptr) return;   // where it lifted stays
        now_.x = found->x;
        now_.y = found->y;
    }

    const InputFrame &now() const { return now_; }

    // For the frame after `before`: the state now, with what came and went
    // since. The frame that follows then sees it released.
    InputFrame take(const InputFrame &before) {
        InputFrame frame = now_;
        frame.buttons |= pressed_ & ~before.buttons;
        pressed_ = 0;
        if (landed_ == shown_) return frame;
        // A finger that lifts and lands again between two frames lifts first:
        // else it is one finger that jumps.
        frame.touch = !before.touch;
        if (before.touch) {
            frame.x = before.x;
            frame.y = before.y;
        } else {
            shown_ = landed_;
        }
        return frame;
    }

    // Something came that no frame showed yet.
    bool pending() const { return pressed_ != 0 || landed_ != shown_; }

    void forget() {
        pressed_ = 0;
        shown_ = landed_;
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
    int finger_ = 0;         // the id of the one followed
    bool others_ = false;    // more fingers than that one
    unsigned landed_ = 0;    // how many it followed, and up to which a frame showed
    unsigned shown_ = 0;
};
