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

}  // namespace

int main() {
    asBeforeAtSixtyFrames();
    aSlowScreenGoesAsFar();
    aFingerThatRestsDoesNotFling();
    anIdleSpellIsNoJump();
    return check_report("touch motion", 4);
}
