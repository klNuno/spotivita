#include "TouchMotion.h"

#include <cmath>

#include "check.h"

namespace {

bool near(float a, float b, float gap) { return fabsf(a - b) <= gap; }

// A finger at `speed` pixels a second, then the list alone: how far it goes.
float fling(float fps, float speed, float *seconds) {
    Glide glide;
    const float n = Glide::frames(1.0f / fps);
    for (float t = 0.0f; t < 0.3f; t += 1.0f / fps) glide.follow(speed / fps, n);
    float moved = 0.0f;
    int count = 0;
    for (; glide.moving(); count++) moved += glide.coast(n);
    *seconds = count / fps;
    return moved;
}

// At 60 frames a second, what it did when it counted them.
void asBeforeAtSixtyFrames() {
    Glide glide;
    float speed = 0.0f;
    const float n = Glide::frames(1.0f / 60.0f);
    for (float dy : {14.0f, 9.0f, 20.0f, 0.0f, 11.0f}) {
        glide.follow(dy, n);
        speed = speed * 0.6f + dy * 0.4f;
    }
    int frames = 0;
    for (; glide.moving() && frames < 200; frames++) {
        CHECK(near(glide.coast(n), speed, 0.01f));
        speed *= 0.94f;
    }
    CHECK(frames > 40 && frames < 60);
}

void aSlowScreenGoesAsFar() {
    float at60, at30, at20;
    const float far = fling(60.0f, 900.0f, &at60);
    CHECK(far > 200.0f);
    CHECK(near(fling(30.0f, 900.0f, &at30), far, far * 0.03f));
    CHECK(near(fling(20.0f, 900.0f, &at20), far, far * 0.03f));
    CHECK(near(at30, at60, 0.06f) && near(at20, at60, 0.06f));
}

void aFingerThatRestsDoesNotFling() {
    Glide glide;
    const float n = Glide::frames(1.0f / 30.0f);
    for (int i = 0; i < 10; i++) glide.follow(30.0f, n);
    for (int i = 0; i < 6; i++) glide.follow(0.0f, n);
    CHECK(!glide.moving());
}

// The first frame after a second of rest.
void anIdleSpellIsNoJump() { CHECK(near(Glide::frames(1.0f), 3.0f, 0.001f)); }

void aQuickStrokeSidewaysIsASwipe() {
    Swipe swipe;
    CHECK_EQ(swipe.reach(500, 100, 0), 0);   // no finger yet
    swipe.down(300, 200, 1000);
    CHECK_EQ(swipe.reach(250, 200, 1100), 0);
    CHECK_EQ(swipe.reach(219, 230, 1200), -1);
    CHECK_EQ(swipe.reach(100, 230, 1250), 0);   // once a finger
    swipe.down(300, 200, 2000);
    CHECK_EQ(swipe.reach(380, 200, 2400), 1);   // seen only when it lifted
}

void otherStrokesAreNot() {
    Swipe swipe;
    swipe.down(300, 200, 1000);   // slow
    CHECK_EQ(swipe.reach(340, 200, 1300), 0);
    CHECK_EQ(swipe.reach(400, 200, 1401), 0);
    CHECK_EQ(swipe.reach(100, 200, 1402), 0);
    swipe.down(300, 200, 2000);   // short
    CHECK_EQ(swipe.reach(379, 200, 2100), 0);
    swipe.down(300, 200, 3000);   // a scroll that leans
    CHECK_EQ(swipe.reach(385, 300, 3100), 0);
    CHECK_EQ(swipe.reach(500, 300, 3200), 0);
}

}  // namespace

int main() {
    asBeforeAtSixtyFrames();
    aSlowScreenGoesAsFar();
    aFingerThatRestsDoesNotFling();
    anIdleSpellIsNoJump();
    aQuickStrokeSidewaysIsASwipe();
    otherStrokesAreNot();
    return check_report("touch motion", 6);
}
