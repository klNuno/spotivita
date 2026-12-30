#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

#include "TouchMotion.h"

enum class RearMode { Off, Scroll, Gestures };
enum class RearGesture { None, SwipeLeft, SwipeRight, DoubleTap, TwoFingers };

// The panel under the console, where the fingers that hold it rest, slide and
// land without a thought. One that sets off alone means something, and has to
// go farther when it rested first. A hand that takes another grip moves several
// at once: they count for nothing until they are still again. Lengths are in
// units of the panel, about 18 to the millimetre, times in ms.
class RearTouch {
 public:
    void setMode(RearMode mode) {
        mode_ = mode;
        reset();
    }

    // One sample, oldest first.
    void sample(uint64_t at, const TouchPoint *points, int count) {
        if (at <= now_) return;
        const float ms = static_cast<float>(std::min<uint64_t>(at - now_, 50));
        now_ = at;
        if (mode_ == RearMode::Off) return;
        for (Finger &finger : fingers_) {
            if (finger.down && !holds(points, count, finger.id)) lift(&finger);
        }
        for (int i = 0; i < count; i++) follow(points[i], ms);
        judge();
    }

    // A thumb is busy on the front: the hand moves, and the fingers behind it.
    void block() {
        blockedUntil_ = now_ + BLOCK_MS;
        dismiss();
        tapAt_ = 0;
        moved_ = 0.0f;
        told_ = RearGesture::None;
    }

    void reset() {
        for (Finger &finger : fingers_) finger = Finger();
        now_ = blockedUntil_ = tapAt_ = toldAt_ = 0;
        moved_ = 0.0f;
        told_ = last_ = RearGesture::None;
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
        bool rested = false;     // it held the console before it set off
        int id = 0;
        float x = 0.0f, y = 0.0f;
        float x0 = 0.0f, y0 = 0.0f;   // where it set off from: creeps after one that drifts
        float stayX = 0.0f, stayY = 0.0f;   // where it stays, and since when
        uint64_t stayAt = 0;
        uint64_t at = 0;         // when it landed
        uint64_t stillAt = 0;    // when it last was where it set off from
        float strayed = 0.0f;    // the farthest it was from there

        float gone() const { return hypotf(x - x0, y - y0); }
    };

    // The hands hold the sides.
    static constexpr float LEFT = 260.0f, RIGHT = 1660.0f;
    // The tip of a finger rolls by a millimetre, and by three in a tap.
    static constexpr float STILL = 20.0f, TAP = 60.0f;
    static constexpr float SCROLL_START = 50.0f, SWIPE = 260.0f, SAME_PLACE = 280.0f;
    // How much farther after a rest.
    static constexpr float RESTED_SCROLL = 1.8f, RESTED_SWIPE = 1.2f;
    static constexpr float DRIFT = 0.15f;   // units a ms: a slower finger does not move
    static constexpr float PIXELS = 0.5f;
    static constexpr uint64_t RESTED_MS = 600, SWIPE_MS = 400, TAP_MS = 300, BETWEEN_TAPS_MS = 450;
    static constexpr uint64_t TOGETHER_MS = 150, TWO_TAP_MS = 300, REST_MS = 500;
    static constexpr uint64_t QUIET_MS = 300, BLOCK_MS = 150, BETWEEN_GESTURES_MS = 500, BETWEEN_SWIPES_MS = 250;

    static bool holds(const TouchPoint *points, int count, int id) {
        return std::any_of(points, points + count, [id](const TouchPoint &p) { return p.id == id; });
    }

    static bool inMiddle(const Finger &finger) { return finger.x0 >= LEFT && finger.x0 <= RIGHT; }

    void follow(const TouchPoint &point, float ms) {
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
        if (finger->scrolls) moved_ += (point.y - finger->y) * PIXELS;
        finger->x = point.x;
        finger->y = point.y;
        const float gone = finger->gone();
        finger->strayed = std::max(finger->strayed, gone);
        if (hypotf(finger->x - finger->stayX, finger->y - finger->stayY) >= STILL) {
            finger->stayX = finger->x;
            finger->stayY = finger->y;
            finger->stayAt = now_;
        }
        // A finger that stays sets off from there, one that drifts from a little behind.
        const bool stays = now_ - finger->stayAt > QUIET_MS;
        const float part = stays || gone <= DRIFT * ms ? 1.0f : DRIFT * ms / gone;
        finger->x0 += (finger->x - finger->x0) * part;
        finger->y0 += (finger->y - finger->y0) * part;
        if (finger->gone() >= STILL) return;
        finger->stillAt = now_;
        if (now_ - finger->at > RESTED_MS) finger->rested = true;
        if (!finger->live && stays && now_ >= blockedUntil_) finger->live = finger->rested = true;
    }

    void land(Finger *finger, const TouchPoint &point) {
        Finger *with = nullptr;
        int others = 0;
        for (Finger &f : fingers_) {
            if (!f.down || now_ - f.at > TOGETHER_MS) continue;
            with = &f;
            others++;
        }
        *finger = Finger();
        finger->down = true;
        finger->id = point.id;
        finger->x = finger->x0 = finger->stayX = point.x;
        finger->y = finger->y0 = finger->stayY = point.y;
        finger->at = finger->stillAt = finger->stayAt = now_;
        finger->live = now_ >= blockedUntil_;
        if (others == 1) {
            finger->two = with->two = true;
            tapsOfTwo_ = 0;
        } else if (others > 1) {
            for (Finger &f : fingers_) {
                if (f.down && now_ - f.at <= TOGETHER_MS) f.live = false;   // a hand that takes another grip
            }
        }
    }

    // What the fingers on the panel mean, after each sample.
    void judge() {
        Finger *first = nullptr;
        float second = 0.0f;
        for (Finger &finger : fingers_) {
            if (!finger.down || finger.scrolls) continue;
            if (first == nullptr || finger.gone() > first->gone()) {
                if (first != nullptr) second = first->gone();
                first = &finger;
            } else {
                second = std::max(second, finger.gone());
            }
        }
        for (Finger &finger : fingers_) {
            if (!finger.scrolls) continue;
            if (now_ - finger.stayAt >= REST_MS) {
                // Done, it stays there and holds the console again.
                finger.scrolls = false;
                finger.rested = true;
                finger.x0 = finger.x;
                finger.y0 = finger.y;
            }
            second = first != nullptr ? first->gone() : 0.0f;   // one at a time
        }
        if (first == nullptr) return;
        if (second > 0.5f * first->gone()) {
            for (Finger &finger : fingers_) {
                if (second >= SCROLL_START && !finger.scrolls && finger.gone() >= SCROLL_START) finger.live = false;
            }
            return;
        }
        if (!first->live || !inMiddle(*first)) return;
        const float dx = first->x - first->x0, across = fabsf(dx), along = fabsf(first->y - first->y0);
        const bool gestures = mode_ == RearMode::Gestures;
        // A finger turns around its knuckle: what goes up or down also goes aside.
        const float scroll = SCROLL_START * (first->rested ? RESTED_SCROLL : 1.0f);
        const float swipe = SWIPE * (first->rested ? RESTED_SWIPE : 1.0f);
        if (along >= scroll && along > (gestures ? 1.2f : 0.8f) * across) {
            first->scrolls = true;
        } else if (gestures && across >= swipe && across > 1.5f * along && now_ - first->stillAt <= SWIPE_MS) {
            first->live = false;
            tell(dx < 0.0f ? RearGesture::SwipeLeft : RearGesture::SwipeRight);
        }
    }

    void lift(Finger *finger) {
        const Finger was = *finger;
        *finger = Finger();
        if (!was.live || was.scrolls || scrolling() || was.strayed >= TAP || !inMiddle(was)) return;
        const uint64_t held = now_ - was.at;
        if (was.two) {
            if (held < TWO_TAP_MS && ++tapsOfTwo_ == 2) tell(RearGesture::TwoFingers);
        } else if (held < TAP_MS) {
            const bool again = tapAt_ != 0 && was.at - tapAt_ < BETWEEN_TAPS_MS &&
                               hypotf(was.x0 - tapX_, was.y0 - tapY_) < SAME_PLACE;
            tapAt_ = again ? 0 : now_;
            tapX_ = was.x0;
            tapY_ = was.y0;
            if (again) tell(RearGesture::DoubleTap);
        }
    }

    void tell(RearGesture gesture) {
        if (mode_ != RearMode::Gestures) return;
        // The same swipe again is another song on, a second double tap is a hand that drums.
        const bool swipe = gesture == RearGesture::SwipeLeft || gesture == RearGesture::SwipeRight;
        const uint64_t wait = swipe && gesture == last_ ? BETWEEN_SWIPES_MS : BETWEEN_GESTURES_MS;
        if (toldAt_ != 0 && now_ - toldAt_ < wait) return;
        toldAt_ = now_;
        told_ = last_ = gesture;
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
    RearGesture last_ = RearGesture::None;   // told before, taken or not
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
