#include <initializer_list>

#include "InputLatch.h"
#include "check.h"

namespace {

constexpr uint32_t CROSS = 1, DOWN = 2;

void panel(InputLatch *latch, uint64_t at, std::initializer_list<TouchPoint> points) {
    latch->panel(at, points.begin(), static_cast<int>(points.size()));
}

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
    panel(&latch, 1, {});
    panel(&latch, 2, {{7, 100, 50}});
    panel(&latch, 3, {});
    CHECK(latch.pending());
    InputFrame frame = latch.take({});
    CHECK(frame.touch && frame.x == 100.0f && frame.y == 50.0f);
    CHECK(!latch.pending());
    latch.look();
    panel(&latch, 3, {});
    frame = latch.take(frame);
    CHECK(!frame.touch);
    // A finger that stays gives where it is now.
    latch.look();
    panel(&latch, 4, {{8, 10, 10}});
    panel(&latch, 5, {{8, 20, 10}});
    frame = latch.take(frame);
    CHECK(frame.touch && frame.x == 20.0f);
    // It lifts, and the frame knows where.
    latch.look();
    panel(&latch, 6, {{8, 30, 10}});
    panel(&latch, 7, {});
    frame = latch.take(frame);
    CHECK(!frame.touch && frame.x == 30.0f);
}

// A drags, B rests elsewhere, A lifts: the page jumped to B.
void onlyTheFirstFingerCounts() {
    InputLatch latch;
    InputFrame frame;
    const auto look = [&](uint64_t at, std::initializer_list<TouchPoint> points) {
        latch.look();
        panel(&latch, at, points);
        frame = latch.take(frame);
    };
    look(1, {{1, 100, 100}});
    look(2, {{2, 500, 400}, {1, 100, 120}});
    CHECK(frame.touch && frame.x == 100.0f && frame.y == 120.0f);
    look(3, {{2, 500, 400}});
    CHECK(!frame.touch);
    look(3, {{2, 500, 400}});   // the same look again
    CHECK(!frame.touch);
    look(4, {{2, 510, 400}, {3, 700, 100}});
    CHECK(!frame.touch);
    look(5, {});
    look(6, {{3, 700, 100}});
    CHECK(frame.touch && frame.x == 700.0f);
}

// Lifted and down again elsewhere while a frame was drawn: two touches.
void aNewFingerIsNotTheOldOne() {
    InputLatch latch;
    latch.look();
    panel(&latch, 1, {{1, 100, 100}});
    InputFrame frame = latch.take({});
    latch.look();
    panel(&latch, 2, {});
    panel(&latch, 3, {{2, 600, 300}});
    CHECK(latch.pending());
    frame = latch.take(frame);
    CHECK(!frame.touch && frame.x == 100.0f);
    CHECK(latch.pending());
    frame = latch.take(frame);
    CHECK(frame.touch && frame.x == 600.0f);
    // Without a frame between them either.
    latch.look();
    panel(&latch, 4, {{3, 10, 10}});
    frame = latch.take(frame);
    CHECK(!frame.touch);
    frame = latch.take(frame);
    CHECK(frame.touch && frame.x == 10.0f);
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
    onlyTheFirstFingerCounts();
    aNewFingerIsNotTheOldOne();
    aStoppedClockStillGivesTheState();
    return check_report("input latch", 7);
}
