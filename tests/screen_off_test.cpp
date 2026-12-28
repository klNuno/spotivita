#include "ScreenOff.h"

#include "check.h"

namespace {

void aTouchEndsIt() {
    ScreenOff screen;
    CHECK(!screen.lasts(true) && !screen.lasts(false));
    screen.set(true);
    CHECK(screen.lasts(false) && screen.lasts(false));
    CHECK(!screen.lasts(true) && !screen);
    CHECK(!screen.lasts(false));
}

// Square and SELECT are still down when the screen goes off.
void whatTurnedItOffDoesNot() {
    ScreenOff screen;
    CHECK(!screen.lasts(true));
    screen.set(true);
    CHECK(screen.lasts(true) && screen.lasts(true) && screen.lasts(false));
    CHECK(!screen.lasts(true));
    // The same a second time.
    screen.set(true);
    CHECK(screen.lasts(true) && screen.lasts(false) && !screen.lasts(true));
}

void aWakeEndsIt() {
    ScreenOff screen;
    screen.set(true);
    CHECK(screen.lasts(false));
    screen.set(false);
    CHECK(!screen.lasts(false));
    // Nothing is left of the time before.
    screen.set(true);
    CHECK(screen.lasts(true));
}

}  // namespace

int main() {
    aTouchEndsIt();
    whatTurnedItOffDoesNot();
    aWakeEndsIt();
    return check_report("screen off", 3);
}
