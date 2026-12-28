// The panel under the console, with the fingers of a hand that holds it.
#include "RearTouch.h"

#include <vector>

#include "check.h"

namespace {

// A finger from one point to another, and how long it stays.
struct Stroke {
    float x1, y1, x2, y2;
    uint64_t from, ms;
};

struct Seen {
    float scroll = 0.0f;
    std::vector<RearGesture> gestures;
};

const uint64_t BOOT = 1000;

// Plays the strokes as the panel does, a sample every 8 ms.
Seen play(RearTouch *rear, const std::vector<Stroke> &strokes, uint64_t from = BOOT) {
    uint64_t end = 0;
    for (const Stroke &s : strokes) end = std::max(end, s.from + s.ms);
    Seen seen;
    for (uint64_t t = 0; t <= end + 16; t += 8) {
        std::vector<TouchPoint> points;
        for (size_t i = 0; i < strokes.size(); i++) {
            const Stroke &s = strokes[i];
            if (t < s.from || t >= s.from + s.ms) continue;
            const float part = static_cast<float>(t - s.from) / s.ms;
            points.push_back({static_cast<int>(i), s.x1 + (s.x2 - s.x1) * part, s.y1 + (s.y2 - s.y1) * part});
        }
        rear->sample(from + t, points.data(), static_cast<int>(points.size()));
        seen.scroll += rear->takeScroll();
        const RearGesture gesture = rear->takeGesture();
        if (gesture != RearGesture::None) seen.gestures.push_back(gesture);
    }
    return seen;
}

Seen play(const std::vector<Stroke> &strokes, RearMode mode = RearMode::Gestures) {
    RearTouch rear;
    rear.setMode(mode);
    return play(&rear, strokes);
}

bool nothing(const Seen &seen) { return seen.scroll == 0.0f && seen.gestures.empty(); }
bool only(const Seen &seen, RearGesture gesture) {
    return seen.scroll == 0.0f && seen.gestures.size() == 1 && seen.gestures[0] == gesture;
}

const Stroke RESTING = {700, 500, 705, 510, 0, 5000};
const Stroke SCROLL = {1000, 300, 1020, 700, 1000, 300};

void restingFingersDoNothing() {
    CHECK(nothing(play({RESTING, {1200, 500, 1190, 480, 0, 5000}, {1300, 700, 1300, 700, 0, 5000}})));
    CHECK(nothing(play({RESTING})));
    // The palm and the fingers at the sides, on the move.
    CHECK(nothing(play({{200, 300, 200, 800, 0, 200}, {1700, 800, 1700, 300, 300, 200}})));
}

void aSlowDriftDoesNothing() {
    CHECK(nothing(play({{900, 300, 900, 800, 0, 4000}})));
    CHECK(nothing(play({{900, 300, 1400, 300, 0, 1500}})));
    // It rested first, then went fast.
    RearTouch rear;
    rear.setMode(RearMode::Gestures);
    TouchPoint finger = {1, 900, 300};
    for (uint64_t t = 0; t < 400; t += 8) rear.sample(BOOT + t, &finger, 1);
    for (uint64_t t = 400; t < 600; t += 8) {
        finger.y += 20;
        rear.sample(BOOT + t, &finger, 1);
    }
    rear.sample(BOOT + 600, nullptr, 0);
    CHECK(!rear.pending());
}

void anotherGripDoesNothing() {
    // Three fingers slide together, then land one after the other.
    CHECK(nothing(play({{700, 300, 720, 600, 0, 250}, {900, 300, 910, 620, 8, 250}, {1100, 320, 1100, 600, 16, 250},
                        {700, 600, 700, 610, 400, 3000}, {900, 600, 910, 600, 430, 3000},
                        {1100, 600, 1100, 640, 470, 3000}})));
    // Two are enough to tell.
    CHECK(nothing(play({{700, 300, 720, 600, 0, 250}, {1100, 320, 1100, 600, 16, 250}})));
}

void aStrokeScrolls() {
    for (const RearMode mode : {RearMode::Scroll, RearMode::Gestures}) {
        const Seen seen = play({SCROLL}, mode);
        CHECK(seen.gestures.empty());
        // 400 units are 200 pixels, less what it took to be sure.
        CHECK(seen.scroll > 150.0f && seen.scroll < 200.0f);
    }
    // While the others hold the console.
    CHECK(play({RESTING, SCROLL}).scroll > 150.0f);
    // The one that scrolls goes on when another lands.
    CHECK(play({{1000, 300, 1000, 900, 0, 600}, {1200, 300, 1200, 300, 300, 1000}}).scroll > 250.0f);
    CHECK(play({{1000, 700, 1000, 300, 0, 300}}).scroll < -150.0f);
}

void aScrollThatRestsIsOver() {
    RearTouch rear;
    rear.setMode(RearMode::Scroll);
    TouchPoint finger = {1, 1000, 300};
    uint64_t t = BOOT;
    for (; t < BOOT + 200; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK(rear.scrolling());
    for (; t < BOOT + 600; t += 8) rear.sample(t, &finger, 1);
    CHECK(rear.scrolling());
    for (; t < BOOT + 900; t += 8) rear.sample(t, &finger, 1);
    CHECK(!rear.scrolling());
    rear.takeScroll();
    for (; t < BOOT + 1200; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK_EQ(rear.takeScroll(), 0.0f);
}

void swipes() {
    CHECK(only(play({{1300, 500, 700, 540, 0, 200}}), RearGesture::SwipeLeft));
    CHECK(only(play({RESTING, {700, 500, 1300, 540, 1000, 300}}), RearGesture::SwipeRight));
    CHECK(nothing(play({{1300, 500, 900, 500, 0, 200}})));    // short
    CHECK(nothing(play({{1300, 500, 600, 500, 0, 600}})));    // slow
    CHECK(nothing(play({{1300, 300, 700, 700, 0, 200}})));    // aslant
    CHECK(nothing(play({{1300, 500, 700, 540, 0, 200}}, RearMode::Scroll)));
}

void taps() {
    const Stroke first = {900, 500, 905, 500, 0, 100}, second = {950, 520, 950, 525, 300, 100};
    CHECK(only(play({first, second}), RearGesture::DoubleTap));
    CHECK(only(play({RESTING, {900, 500, 900, 500, 1000, 100}, {950, 520, 950, 520, 1250, 100}}),
               RearGesture::DoubleTap));
    CHECK(nothing(play({first})));
    CHECK(nothing(play({first, {950, 520, 950, 525, 600, 100}})));    // late
    CHECK(nothing(play({first, {1300, 500, 1300, 500, 300, 100}})));  // elsewhere
    CHECK(nothing(play({first, {950, 520, 950, 525, 300, 300}})));    // held
    CHECK(nothing(play({first, second}, RearMode::Scroll)));
    // Drumming on it is one gesture, not one every other tap.
    CHECK_EQ(play({first, second, {900, 500, 900, 500, 450, 80}, {900, 500, 900, 500, 600, 80}}).gestures.size(), 1u);
}

void twoFingers() {
    CHECK(only(play({{800, 500, 800, 505, 0, 120}, {1100, 480, 1105, 480, 40, 120}}), RearGesture::TwoFingers));
    CHECK(only(play({RESTING, {800, 500, 800, 505, 1000, 120}, {1100, 480, 1105, 480, 1000, 120}}),
               RearGesture::TwoFingers));
    CHECK(nothing(play({{800, 500, 800, 505, 0, 170}, {1100, 480, 1105, 480, 120, 120}})));   // not together
    CHECK(nothing(play({{800, 500, 800, 505, 0, 120}, {1100, 480, 1105, 480, 0, 230}})));     // one stays
    CHECK(nothing(play({{800, 500, 800, 505, 0, 120}, {1000, 480, 1000, 480, 0, 120}, {1200, 480, 1200, 480, 0, 120}})));
    CHECK(nothing(play({{800, 500, 800, 505, 0, 120}, {1100, 480, 1105, 480, 40, 120}}, RearMode::Scroll)));
}

void aThumbOnTheFrontStopsIt() {
    RearTouch rear;
    rear.setMode(RearMode::Gestures);
    TouchPoint finger = {1, 1000, 300};
    uint64_t t = BOOT;
    for (; t < BOOT + 200; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK(rear.scrolling());
    rear.block();
    rear.takeScroll();
    for (; t < BOOT + 300; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK_EQ(rear.takeScroll(), 0.0f);
    // The one that lands as the thumb leaves neither, the next one does.
    finger = {2, 1000, 300};
    for (; t < BOOT + 500; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK_EQ(rear.takeScroll(), 0.0f);
    CHECK(play(&rear, {SCROLL}, t).scroll > 150.0f);
}

void offIsOff() {
    CHECK(nothing(play({SCROLL, {900, 500, 905, 500, 0, 100}, {950, 520, 950, 525, 300, 100}}, RearMode::Off)));
}

void aStalledPanelIsStartedAgain() {
    PanelWatch watch;
    uint64_t t = BOOT;
    for (int i = 0; i < 300; i++, t += 16) CHECK(!watch.stalled(false, t, t));
    int restarts = 0;
    const uint64_t frozen = t;
    for (; t < frozen + 1900; t += 16) restarts += watch.stalled(false, frozen, t);
    CHECK_EQ(restarts, 0);
    for (; t < frozen + 3500; t += 16) restarts += watch.stalled(false, frozen, t);
    CHECK_EQ(restarts, 1);
    watch.reset();
    for (int i = 0; i < 15; i++, t += 16) restarts += watch.stalled(true, 0, t);
    CHECK_EQ(restarts, 1);
    restarts += watch.stalled(true, 0, t);
    CHECK_EQ(restarts, 2);
}

}  // namespace

int main() {
    restingFingersDoNothing();
    aSlowDriftDoesNothing();
    anotherGripDoesNothing();
    aStrokeScrolls();
    aScrollThatRestsIsOver();
    swipes();
    taps();
    twoFingers();
    aThumbOnTheFrontStopsIt();
    offIsOff();
    aStalledPanelIsStartedAgain();
    return check_report("rear touch", 11);
}
