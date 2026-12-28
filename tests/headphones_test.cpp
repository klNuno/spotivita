#include "Headphones.h"

#include "check.h"

namespace {

void theyCountOnceTheyStayOut() {
    HeadphoneWatch watch;
    for (int i = 0; i < 10; i++) CHECK(!watch.left(false));   // the speakers, from the start
    CHECK(!watch.left(true));
    CHECK(!watch.left(false));
    CHECK(!watch.left(false));
    CHECK(watch.left(false));
    for (int i = 0; i < 10; i++) CHECK(!watch.left(false));   // said once
    CHECK(!watch.left(true));                                 // plugged in again
    CHECK(!watch.left(false));
    CHECK(!watch.left(false));
    CHECK(watch.left(false));
}

void aBadContactDoesNot() {
    HeadphoneWatch watch;
    for (int i = 0; i < 20; i++) CHECK(!watch.left(i % 3 == 0));
}

}  // namespace

int main() {
    theyCountOnceTheyStayOut();
    aBadContactDoesNot();
    return check_report("headphones", 2);
}
