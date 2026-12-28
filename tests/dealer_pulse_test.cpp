#include "ConnectWatch.h"

#include "check.h"

namespace {

const uint64_t S = 1000000;

void aDealerThatAnswersStays() {
    DealerPulse pulse(0);
    uint64_t t = 0;
    for (int pings = 0; pings < 5; pings++) {
        for (; !pulse.asks(t, false); t += S) CHECK(!pulse.dead(t));
        CHECK_EQ(t, 30 * S * (pings + 1));
        t += 12 * S;   // a silence of the console's Wi-Fi
        CHECK(!pulse.dead(t));
        pulse.heard();
    }
}

void aSilentOneIsDead() {
    DealerPulse pulse(0);
    CHECK(!pulse.asks(29 * S, false) && pulse.asks(30 * S, false));
    CHECK(!pulse.dead(44 * S) && pulse.dead(45 * S));
}

// The console woke up.
void aKickAsksAtOnce() {
    DealerPulse pulse(0);
    CHECK(pulse.asks(10 * S, true));
    CHECK(!pulse.dead(14 * S) && pulse.dead(15 * S));
    pulse.heard();
    CHECK(!pulse.dead(20 * S) && !pulse.asks(39 * S, false) && pulse.asks(40 * S, false));
    // More kicks do not put off the end.
    CHECK(pulse.asks(43 * S, true) && pulse.dead(45 * S));
}

}  // namespace

int main() {
    aDealerThatAnswersStays();
    aSilentOneIsDead();
    aKickAsksAtOnce();
    return check_report("dealer pulse", 3);
}
