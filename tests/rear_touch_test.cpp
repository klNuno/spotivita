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
    // Half an hour of four that tremble by a millimetre and slip a little further every second.
    RearTouch rear;
    rear.setMode(RearMode::Gestures);
    uint32_t dice = 1;
    const auto roll = [&dice](int most) {
        dice = dice * 1103515245u + 12345u;
        return static_cast<float>(static_cast<int>((dice >> 16) % (2 * most + 1)) - most);
    };
    TouchPoint at[4] = {{0, 420, 300}, {1, 600, 520}, {2, 1330, 310}, {3, 1500, 500}};
    int told = 0;
    for (uint64_t t = 0; t < 30 * 60 * 1000; t += 8) {
        TouchPoint seen[4];
        for (int i = 0; i < 4; i++) {
            if (t % 1000 == 0) at[i] = {i, at[i].x + roll(20), std::clamp(at[i].y + roll(20), 110.0f, 880.0f)};
            seen[i] = {i, at[i].x + roll(10), at[i].y + roll(10)};
        }
        rear.sample(BOOT + t, seen, 4);
        told += rear.pending() || rear.scrolling();
        rear.takeScroll();
        rear.takeGesture();
    }
    CHECK_EQ(told, 0);
    // The palm and the fingers at the sides, on the move.
    CHECK(nothing(play({{200, 300, 200, 800, 0, 200}, {1700, 800, 1700, 300, 300, 200}})));
}

void aSlowDriftDoesNothing() {
    CHECK(nothing(play({{900, 300, 900, 800, 0, 4000}})));
    CHECK(nothing(play({{900, 300, 1400, 300, 0, 1500}})));
}

// Where a finger is at a time. Between two of them it goes straight.
struct Stop {
    uint64_t at;
    float x, y;
};

Seen follow(const std::vector<std::vector<Stop>> &fingers, RearMode mode = RearMode::Gestures) {
    RearTouch rear;
    rear.setMode(mode);
    Seen seen;
    uint64_t end = 0;
    for (const std::vector<Stop> &stops : fingers) end = std::max(end, stops.back().at);
    for (uint64_t t = 0; t <= end; t += 8) {
        std::vector<TouchPoint> points;
        for (size_t i = 0; i < fingers.size(); i++) {
            const std::vector<Stop> &stops = fingers[i];
            for (size_t k = 1; k < stops.size(); k++) {
                const Stop &a = stops[k - 1], &b = stops[k];
                if (t < a.at || t >= b.at) continue;
                const float part = static_cast<float>(t - a.at) / (b.at - a.at);
                points.push_back({static_cast<int>(i), a.x + (b.x - a.x) * part, a.y + (b.y - a.y) * part});
            }
        }
        rear.sample(BOOT + t, points.data(), static_cast<int>(points.size()));
        seen.scroll += rear.takeScroll();
        const RearGesture gesture = rear.takeGesture();
        if (gesture != RearGesture::None) seen.gestures.push_back(gesture);
    }
    return seen;
}

// A finger that stays where it landed, then goes on from there.
Seen restThenGo(uint64_t rest, float dx, float dy, uint64_t ms) {
    return follow({{{0, 900, 400}, {rest, 900, 400}, {rest + ms, 900 + dx, 400 + dy}}});
}

void aFingerMayRestFirst() {
    // Nobody lands and slides in one go: this did nothing on a console.
    CHECK(restThenGo(300, 20, 300, 250).scroll > 100.0f);
    CHECK(restThenGo(400, 0, -300, 400).scroll < -100.0f);
    // One of the fingers that hold it all along.
    CHECK(restThenGo(20000, 0, 300, 300).scroll > 80.0f);
    CHECK(only(restThenGo(20000, 600, 60, 300), RearGesture::SwipeRight));
    // It slips by 4 mm or less.
    CHECK(nothing(restThenGo(20000, 0, 70, 60)));
    CHECK(nothing(restThenGo(20000, 300, 30, 200)));
}

void anotherGripDoesNothing() {
    // Three fingers slide together, then land one after the other.
    CHECK(nothing(play({{700, 300, 720, 600, 0, 250}, {900, 300, 910, 620, 8, 250}, {1100, 320, 1100, 600, 16, 250},
                        {700, 600, 700, 610, 400, 3000}, {900, 600, 910, 600, 430, 3000},
                        {1100, 600, 1100, 640, 470, 3000}})));
    // Two are enough to tell.
    CHECK(nothing(play({{700, 300, 720, 600, 0, 250}, {1100, 320, 1100, 600, 16, 250}})));
    // All that held it slide at once.
    CHECK(nothing(follow({{{0, 700, 500}, {2000, 700, 500}, {2250, 760, 700}, {4000, 760, 700}},
                          {{0, 1100, 500}, {2000, 1100, 500}, {2250, 1060, 690}, {4000, 1060, 690}}})));
    // And then one of them scrolls, soon after.
    CHECK(follow({{{0, 700, 500}, {2000, 700, 500}, {2250, 760, 300}, {2650, 760, 300}, {2950, 760, 700}},
                  {{0, 1100, 500}, {2000, 1100, 500}, {2250, 1060, 290}, {5000, 1060, 290}}}).scroll > 80.0f);
    // Four land, the last one settles; four pat it twice.
    CHECK(nothing(play({{700, 300, 700, 300, 0, 900}, {900, 300, 900, 300, 20, 900}, {1100, 300, 1100, 300, 40, 900},
                        {1300, 300, 1300, 420, 60, 300}})));
    std::vector<Stroke> pats;
    for (const uint64_t from : {0, 300}) {
        for (int i = 0; i < 4; i++) pats.push_back({700.0f + 200 * i, 300, 700.0f + 200 * i, 300, from + 20 * i, 120});
    }
    CHECK(nothing(play(pats)));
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
    // Short, slow, or in the arc of a finger that turns around its knuckle.
    CHECK(play({{1000, 400, 1000, 550, 0, 200}}, RearMode::Scroll).scroll > 30.0f);
    CHECK(play({{1000, 300, 1000, 600, 0, 900}}, RearMode::Scroll).scroll > 80.0f);
    CHECK(play({{1000, 300, 1250, 600, 0, 300}}, RearMode::Scroll).scroll > 100.0f);
    // Where the tip of a short finger is.
    CHECK(play({{320, 300, 320, 700, 0, 300}}, RearMode::Scroll).scroll > 150.0f);
    CHECK(play({{1600, 300, 1600, 700, 0, 300}}, RearMode::Scroll).scroll > 150.0f);
    // The finger next to it follows a little.
    CHECK(play({{1000, 300, 1000, 700, 0, 300}, {1150, 300, 1150, 400, 0, 300}}, RearMode::Scroll).scroll > 120.0f);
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
    for (; t < BOOT + 940; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK_EQ(rear.takeScroll(), 0.0f);
    // It meant it.
    for (; t < BOOT + 1200; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK(rear.takeScroll() > 100.0f);
}

void swipes() {
    CHECK(only(play({{1300, 500, 700, 540, 0, 200}}), RearGesture::SwipeLeft));
    CHECK(only(play({RESTING, {700, 500, 1300, 540, 1000, 300}}), RearGesture::SwipeRight));
    CHECK(only(play({{1300, 500, 900, 500, 0, 200}}), RearGesture::SwipeLeft));
    CHECK(only(play({{1300, 500, 600, 500, 0, 600}}), RearGesture::SwipeLeft));
    CHECK(only(play({{800, 500, 1150, 650, 0, 250}}), RearGesture::SwipeRight));
    // Told as it goes, once: the finger comes back without lifting.
    CHECK(only(follow({{{0, 1300, 500}, {200, 700, 500}, {700, 1300, 500}, {1000, 1300, 500}}}), RearGesture::SwipeLeft));
    // It stays there, and another finger scrolls half a second later.
    const Seen after = follow({{{0, 1300, 400}, {200, 700, 400}, {2000, 700, 400}},
                               {{700, 1000, 300}, {1000, 1000, 700}, {1008, 1000, 700}}});
    CHECK(after.gestures.size() == 1 && after.scroll > 100.0f);
    // Two songs on.
    CHECK_EQ(play({{1300, 500, 700, 500, 0, 180}, {1300, 500, 700, 500, 330, 180}}).gestures.size(), 2u);
    CHECK(only(follow({{{0, 900, 400}, {5000, 900, 400}, {5250, 1270, 420}, {5400, 1270, 420}}}), RearGesture::SwipeRight));
    CHECK(nothing(play({{1300, 500, 1080, 500, 0, 200}})));   // short
    CHECK(nothing(play({{1300, 500, 600, 500, 0, 1800}})));   // slow
    CHECK(nothing(play({{1300, 250, 700, 750, 0, 200}})));    // aslant
    CHECK(nothing(play({{1300, 500, 700, 540, 0, 200}}, RearMode::Scroll)));
}

void taps() {
    const Stroke first = {900, 500, 905, 500, 0, 100}, second = {950, 520, 950, 525, 300, 100};
    CHECK(only(play({first, second}), RearGesture::DoubleTap));
    CHECK(only(play({RESTING, {900, 500, 900, 500, 1000, 100}, {950, 520, 950, 520, 1250, 100}}),
               RearGesture::DoubleTap));
    CHECK(nothing(play({first})));
    // Unhurried, with a tip that rolls.
    CHECK(only(play({{900, 500, 935, 520, 0, 240}, {1040, 580, 1060, 610, 620, 240}}), RearGesture::DoubleTap));
    CHECK(nothing(play({first, {950, 520, 950, 525, 700, 100}})));    // late
    CHECK(nothing(play({first, {1300, 500, 1300, 500, 300, 100}})));  // elsewhere
    CHECK(nothing(play({first, {950, 520, 950, 525, 300, 400}})));    // held
    CHECK(nothing(play({first, second}, RearMode::Scroll)));
    // Drumming on it is one gesture, not one every other tap.
    CHECK_EQ(play({first, second, {900, 500, 900, 500, 450, 80}, {900, 500, 900, 500, 600, 80}}).gestures.size(), 1u);
}

void twoFingers() {
    CHECK(only(play({{800, 500, 800, 505, 0, 120}, {1100, 480, 1105, 480, 40, 120}}), RearGesture::TwoFingers));
    CHECK(only(play({RESTING, {800, 500, 800, 505, 1000, 120}, {1100, 480, 1105, 480, 1000, 120}}),
               RearGesture::TwoFingers));
    CHECK(only(play({{800, 500, 830, 520, 0, 260}, {1100, 480, 1130, 500, 120, 260}}), RearGesture::TwoFingers));
    CHECK(nothing(play({{800, 500, 800, 505, 0, 250}, {1100, 480, 1105, 480, 200, 120}})));   // not together
    CHECK(nothing(play({{800, 500, 800, 505, 0, 120}, {1100, 480, 1105, 480, 0, 400}})));     // one stays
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
    CHECK(rear.pending());
    rear.block();
    CHECK(!rear.pending());
    for (; t < BOOT + 300; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK_EQ(rear.takeScroll(), 0.0f);
    // The one that lands as the thumb leaves neither, the next one does.
    finger = {2, 1000, 300};
    for (; t < BOOT + 500; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK_EQ(rear.takeScroll(), 0.0f);
    CHECK(play(&rear, {SCROLL}, t).scroll > 150.0f);
    // It stayed there while the thumb tapped, and goes on.
    rear.reset();
    finger = {1, 1000, 200};
    for (t = BOOT; t < BOOT + 280; t += 8, finger.y += 12) rear.sample(t, &finger, 1);
    CHECK(rear.scrolling());
    for (; t < BOOT + 400; t += 8) {
        rear.sample(t, &finger, 1);
        rear.block();
    }
    for (; t < BOOT + 800; t += 8) rear.sample(t, &finger, 1);
    for (; t < BOOT + 1000; t += 8, finger.y -= 12) rear.sample(t, &finger, 1);
    CHECK(rear.takeScroll() < -50.0f);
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
    aFingerMayRestFirst();
    anotherGripDoesNothing();
    aStrokeScrolls();
    aScrollThatRestsIsOver();
    swipes();
    taps();
    twoFingers();
    aThumbOnTheFrontStopsIt();
    offIsOff();
    aStalledPanelIsStartedAgain();
    return check_report("rear touch", 12);
}
