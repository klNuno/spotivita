#pragma once

#include <atomic>

// Whether the screen is off while the app goes on in front, for the music.
class ScreenOff {
 public:
    // Any thread.
    void set(bool off) { off_ = off; }
    void toggle() { off_ = !off_; }
    explicit operator bool() const { return off_; }

    // GUI thread, each turn, with whether something is held or touched: that
    // ends it, once what turned it off was let go. True while it lasts.
    bool lasts(bool input) {
        if (!off_) {
            released_ = false;
        } else if (!input) {
            released_ = true;
        } else if (released_) {
            released_ = false;
            off_ = false;
        }
        return off_;
    }

 private:
    std::atomic<bool> off_{false};
    bool released_ = false;
};
