#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

#include "TouchMotion.h"

enum class RearMode { Off, Scroll, Gestures };
enum class RearGesture { None, SwipeLeft, SwipeRight, DoubleTap, TwoFingers };

// The panel under the console, where the fingers that hold it rest, slide and
// land without a thought. Only a finger that lands in the middle and leaves
// again at once, or sets off at once, means something. Every other one counts
// for nothing until it lifts. Lengths are in units of the panel, 1920x1088,
// times in ms.
class RearTouch {
 public:
    void setMode(RearMode mode) {
        mode_ = mode;
        reset();
    }

    // One sample, oldest first.
    void sample(uint64_t at, const TouchPoint *points, int count) {
        if (at <= now_) return;
        now_ = at;
        if (mode_ == RearMode::Off) return;
        for (Finger &finger : fingers_) {
            if (finger.down && !holds(points, count, finger.id)) lift(&finger);
        }
        for (int i = 0; i < count; i++) follow(points[i]);
        judge();
    }

    // A thumb is busy on the front: the hand moves, and the fingers behind it.
    void block() {
        blockedUntil_ = now_ + BLOCK_MS;
        dismiss();
        tapAt_ = 0;
    }

    void reset() {
        for (Finger &finger : fingers_) finger = Finger();
        now_ = blockedUntil_ = tapAt_ = toldAt_ = 0;
        moved_ = 0.0f;
        told_ = RearGesture::None;
        tapsOfTwo_ = 0;
    }

    // A finger scrolls, even if it did not move since the last look.
    bool scrolling() const {
        return std::any_of(std::begin(fingers_), std::end(fingers_), [](const Finger &f) { return f.scrolls; });
    }

    // How far it went since the last call, in pixels.
    float takeScroll() {
        const float moved = moved_;
        moved_ = 0.0f;
        return moved;
    }

    RearGesture takeGesture() {
        const RearGesture told = told_;
        told_ = RearGesture::None;
        return told;
    }

    // Something for the next frame.
    bool pending() const { return moved_ != 0.0f || told_ != RearGesture::None; }

 private:
    struct Finger {
        bool down = false;
        bool live = false;       // it may still mean something
        bool scrolls = false;
        bool two = false;        // it landed with another one
        int id = 0;
        float x0 = 0.0f, y0 = 0.0f, x = 0.0f, y = 0.0f;
        float restY = 0.0f;      // where a scroll last was on the move, and when
        uint64_t restAt = 0;
        uint64_t at = 0;         // when it landed
        float strayed = 0.0f;    // the farthest it was from there
    };

    // The hands hold the sides.
    static constexpr float LEFT = 480.0f, RIGHT = 1440.0f;
    // About 2 mm: a finger that stays within that did not move.
    static constexpr float STILL = 40.0f;
    static constexpr float SCROLL_START = 60.0f, SWIPE = 500.0f, SAME_PLACE = 200.0f;
    static constexpr float PIXELS = 0.5f;
    static constexpr uint64_t START_MS = 250, SWIPE_MS = 350, TAP_MS = 180, BETWEEN_TAPS_MS = 300;
    static constexpr uint64_t TOGETHER_MS = 80, TWO_TAP_MS = 200, REST_MS = 500;
    static constexpr uint64_t BLOCK_MS = 150, BETWEEN_GESTURES_MS = 500;

    static bool holds(const TouchPoint *points, int count, int id) {
        return std::any_of(points, points + count, [id](const TouchPoint &p) { return p.id == id; });
    }

    void follow(const TouchPoint &point) {
        Finger *finger = nullptr;
        for (Finger &f : fingers_) {
            if (f.down && f.id == point.id) finger = &f;
        }
        if (finger == nullptr) {
            finger = std::find_if(std::begin(fingers_), std::end(fingers_), [](const Finger &f) { return !f.down; });
            if (finger == std::end(fingers_)) return;
            land(finger, point);
            return;
        }
        if (finger->scrolls) {
            moved_ += (point.y - finger->y) * PIXELS;
            if (fabsf(point.y - finger->restY) >= STILL * 0.5f) {
                finger->restY = point.y;
                finger->restAt = now_;
            }
        }
        finger->x = point.x;
        finger->y = point.y;
        finger->strayed = std::max(finger->strayed, hypotf(point.x - finger->x0, point.y - finger->y0));
    }

    void land(Finger *finger, const TouchPoint &point) {
        *finger = Finger();
        finger->down = true;
        finger->id = point.id;
        finger->x = finger->x0 = point.x;
        finger->y = finger->y0 = point.y;
        finger->at = now_;
        finger->live = point.x >= LEFT && point.x <= RIGHT && now_ >= blockedUntil_ && !scrolling();
    }

    // What the fingers on the panel can still mean, after each sample.
    void judge() {
        Finger *live[FINGERS];
        int count = 0;
        for (Finger &finger : fingers_) {
            if (!finger.live) continue;
            const uint64_t held = now_ - finger.at;
            if (finger.scrolls) {
                // Done, it stays there and holds the console again.
                if (now_ - finger.restAt >= REST_MS) finger.live = finger.scrolls = false;
                continue;
            }
            const float dx = fabsf(finger.x - finger.x0), dy = fabsf(finger.y - finger.y0);
            if (held > SWIPE_MS || (held > START_MS && (finger.strayed < SCROLL_START || dy > dx))) {
                finger.live = false;
                continue;
            }
            live[count++] = &finger;
        }
        if (count == 1 && !live[0]->two) {
            Finger &finger = *live[0];
            const float dx = fabsf(finger.x - finger.x0), dy = fabsf(finger.y - finger.y0);
            if (dy >= SCROLL_START && dy > 1.5f * dx) {
                finger.scrolls = true;
                finger.restY = finger.y;
                finger.restAt = now_;
            }
        } else if (count == 2) {
            const uint64_t first = std::min(live[0]->at, live[1]->at), second = std::max(live[0]->at, live[1]->at);
            if (second - first > TOGETHER_MS || live[0]->strayed >= STILL || live[1]->strayed >= STILL) {
                dismiss();
            } else {
                live[0]->two = live[1]->two = true;
                if (second == now_) tapsOfTwo_ = 0;
            }
        } else if (count > 2) {
            dismiss();   // a hand that takes another grip
        }
    }

    void lift(Finger *finger) {
        const Finger was = *finger;
        *finger = Finger();
        if (!was.live || was.scrolls) return;
        const uint64_t held = now_ - was.at;
        const float dx = was.x - was.x0, dy = was.y - was.y0;
        if (was.two) {
            if (was.strayed < STILL && held < TWO_TAP_MS && ++tapsOfTwo_ == 2) tell(RearGesture::TwoFingers);
        } else if (fabsf(dx) >= SWIPE && fabsf(dy) < 0.4f * fabsf(dx) && held <= SWIPE_MS) {
            tell(dx < 0.0f ? RearGesture::SwipeLeft : RearGesture::SwipeRight);
        } else if (was.strayed < STILL && held < TAP_MS) {
            const bool again = tapAt_ != 0 && was.at - tapAt_ < BETWEEN_TAPS_MS &&
                               hypotf(was.x0 - tapX_, was.y0 - tapY_) < SAME_PLACE;
            tapAt_ = again ? 0 : now_;
            tapX_ = was.x0;
            tapY_ = was.y0;
            if (again) tell(RearGesture::DoubleTap);
        }
    }

    void tell(RearGesture gesture) {
        if (mode_ != RearMode::Gestures || (toldAt_ != 0 && now_ - toldAt_ < BETWEEN_GESTURES_MS)) return;
        toldAt_ = now_;
        told_ = gesture;
    }

    void dismiss() {
        for (Finger &finger : fingers_) finger.live = finger.scrolls = false;
    }

    static constexpr int FINGERS = 8;
    Finger fingers_[FINGERS];
    RearMode mode_ = RearMode::Scroll;
    uint64_t now_ = 0;            // of the last sample
    uint64_t blockedUntil_ = 0;
    uint64_t tapAt_ = 0;          // when a first tap lifted, 0 without one
    float tapX_ = 0.0f, tapY_ = 0.0f;
    int tapsOfTwo_ = 0;
    uint64_t toldAt_ = 0;
    float moved_ = 0.0f;
    RearGesture told_ = RearGesture::None;
};

// A panel that stops answering is started again: it fails, or gives the same
// sample over and over.
class PanelWatch {
 public:
    // After each look, with the time of the newest sample. Times in ms.
    bool stalled(bool failed, uint64_t newest, uint64_t now) {
        failures_ = failed ? failures_ + 1 : 0;
        if (since_ == 0 || (!failed && newest != newest_)) since_ = now;
        if (!failed) newest_ = newest;
        if (failures_ < FAILURES && now - since_ < FROZEN_MS) return false;
        failures_ = 0;
        since_ = now;
        return true;
    }

    void reset() { *this = PanelWatch(); }

 private:
    static constexpr int FAILURES = 16;
    static constexpr uint64_t FROZEN_MS = 2000;

    int failures_ = 0;
    uint64_t newest_ = 0;
    uint64_t since_ = 0;   // when a sample last was new
};
