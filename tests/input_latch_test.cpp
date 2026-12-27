#include "InputLatch.h"
#include "check.h"

namespace {

constexpr uint32_t CROSS = 1, DOWN = 2;

void pad(InputLatch *latch, uint64_t at, uint32_t buttons) { latch->pad(at, buttons, 128, 128, 128, 128); }

void aShortPressIsSeenOnce() {
    InputLatch latch;
    latch.look();
    pad(&latch, 10, 0);
    InputFrame frame = latch.take({});
    // Down and up again while a frame was drawn; the console gives them back
    // newest first or last.
    latch.look();
    pad(&latch, 12, 0);
    pad(&latch, 11, CROSS);
    pad(&latch, 10, 0);
    CHECK_EQ(latch.now().buttons, 0u);
    frame = latch.take(frame);
    CHECK_EQ(frame.buttons, CROSS);
    latch.look();
    pad(&latch, 11, CROSS);
    pad(&latch, 12, 0);
    pad(&latch, 13, 0);
    frame = latch.take(frame);
    CHECK_EQ(frame.buttons, 0u);
}

void aHeldButtonIsReleasedAtOnce() {
    InputLatch latch;
    latch.look();
    pad(&latch, 1, DOWN);
    InputFrame frame = latch.take({});
    CHECK_EQ(frame.buttons, DOWN);
    latch.look();
    pad(&latch, 2, DOWN);
    pad(&latch, 3, 0);
    frame = latch.take(frame);
    CHECK_EQ(frame.buttons, 0u);
}

void severalLooksForOneFrame() {
    InputLatch latch;
    latch.look();
    pad(&latch, 1, CROSS);
    latch.look();
    pad(&latch, 2, 0);
    CHECK_EQ(latch.take({}).buttons, CROSS);
    // Nothing kept from before the app was in front.
    latch.look();
    pad(&latch, 3, CROSS);
    pad(&latch, 4, 0);
    latch.forget();
    CHECK_EQ(latch.take({}).buttons, 0u);
}

void aShortTapIsSeenOnce() {
    InputLatch latch;
    latch.look();
    latch.panel(1, false, 0, 0);
    latch.panel(2, true, 100, 50);
    latch.panel(3, false, 0, 0);
    InputFrame frame = latch.take({});
    CHECK(frame.touch && frame.x == 100.0f && frame.y == 50.0f);
    latch.look();
    latch.panel(3, false, 0, 0);
    frame = latch.take(frame);
    CHECK(!frame.touch);
    // A finger that stays gives where it is now.
    latch.look();
    latch.panel(4, true, 10, 10);
    latch.panel(5, true, 20, 10);
    frame = latch.take(frame);
    CHECK(frame.touch && frame.x == 20.0f);
}

// An emulator may give every sample the same time.
void aStoppedClockStillGivesTheState() {
    InputLatch latch;
    latch.look();
    pad(&latch, 0, CROSS);
    InputFrame frame = latch.take({});
    CHECK_EQ(frame.buttons, CROSS);
    latch.look();
    pad(&latch, 0, 0);
    CHECK_EQ(latch.take(frame).buttons, 0u);
}

}  // namespace

int main() {
    aShortPressIsSeenOnce();
    aHeldButtonIsReleasedAtOnce();
    severalLooksForOneFrame();
    aShortTapIsSeenOnce();
    aStoppedClockStillGivesTheState();
    return check_report("input latch", 5);
}
