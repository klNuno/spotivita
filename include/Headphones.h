#pragma once

// Headphones that come out pause the music, or the whole room hears it. Only a
// plug that stays out counts: one that turns in its socket loses contact.
class HeadphoneWatch {
 public:
    static constexpr int LOOKS = 3;

    // One look, whether the sound goes to headphones. True once they are out.
    bool left(bool on) {
        if (on) {
            worn_ = true;
            out_ = 0;
        } else if (worn_ && ++out_ == LOOKS) {
            worn_ = false;
            return true;
        }
        return false;
    }

 private:
    bool worn_ = false;
    int out_ = 0;
};
