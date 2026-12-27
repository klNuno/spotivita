#include <string>

#include "RemotePresses.h"
#include "check.h"

namespace {

bool press(RemotePresses *presses, const std::string &endpoint, uint64_t atMs, int64_t value = -1,
           const std::string &device = "phone") {
    return presses->press({device, "Phone", endpoint, value, atMs * 1000});
}

// What goes out from `nowMs` on, "endpoint[=value] " each.
std::string out(RemotePresses *presses, uint64_t nowMs) {
    std::string all;
    RemotePresses::Press p;
    while (presses->next(&p, nowMs * 1000)) {
        all += p.endpoint;
        if (p.valueMs >= 0) all += "=" + std::to_string(p.valueMs);
        all += " ";
    }
    return all;
}

void onePressAtATime() {
    RemotePresses presses;
    CHECK(press(&presses, "pause", 0));
    CHECK(!press(&presses, "skip_next", 1));   // carried out by the same job
    CHECK_EQ(out(&presses, 2), "pause skip_next ");
    CHECK(press(&presses, "resume", 3));       // a new job once that one ended
    CHECK_EQ(out(&presses, 4), "resume ");
}

void opposedPressesCancel() {
    RemotePresses presses;
    press(&presses, "skip_next", 0);
    press(&presses, "pause", 1);
    press(&presses, "resume", 2);
    CHECK_EQ(out(&presses, 3), "skip_next ");
    // The first one already left: the second has to follow.
    press(&presses, "pause", 4);
    RemotePresses::Press p;
    CHECK(presses.next(&p, 5000));
    CHECK(!press(&presses, "resume", 6));
    CHECK_EQ(out(&presses, 7), "resume ");
}

void onlyTheLastSeek() {
    RemotePresses presses;
    for (int i = 0; i < 9; i++) press(&presses, "seek_to", i, i * 1000);
    CHECK_EQ(out(&presses, 10), "seek_to=8000 ");
    press(&presses, "seek_to", 11, 5);
    press(&presses, "skip_prev", 12);
    CHECK_EQ(out(&presses, 13), "skip_prev ");
}

void skipsAreCounted() {
    RemotePresses presses;
    for (int i = 0; i < 12; i++) press(&presses, "skip_next", i);
    CHECK_EQ(out(&presses, 13), "skip_next skip_next skip_next skip_next skip_next ");
}

void oldPressesAreForgotten() {
    RemotePresses presses;
    press(&presses, "skip_next", 0);
    press(&presses, "pause", 5000);
    CHECK_EQ(out(&presses, 8500), "pause ");
    // The pause waits behind a skip that takes 20 s: it still has to go.
    CHECK(press(&presses, "pause", 9000));
    press(&presses, "seek_to", 9001, 5);
    CHECK_EQ(out(&presses, 29000), "pause ");
    CHECK(press(&presses, "pause", 29100));
}

void anotherDeviceStartsOver() {
    RemotePresses presses;
    press(&presses, "skip_next", 0);
    press(&presses, "pause", 1, -1, "speaker");
    CHECK_EQ(out(&presses, 2), "pause ");
}

}  // namespace

int main() {
    onePressAtATime();
    opposedPressesCancel();
    onlyTheLastSeek();
    skipsAreCounted();
    oldPressesAreForgotten();
    anotherDeviceStartsOver();
    return check_report("remote presses", 6);
}
