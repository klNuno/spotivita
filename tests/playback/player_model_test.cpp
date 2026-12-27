// The position shown on screen (include/PlayerModel.h): it follows what the
// speaker plays, not the wall clock alone. Lyrics are timed on it.

#include "../check.h"
#include "PlayerModel.h"

namespace {

int tests = 0;

void after(int ms) { fake_clock_us() += static_cast<uint64_t>(ms) * 1000; }

int position(PlayerModel &m) { return m.snapshot().positionMs; }

// As the events of a track that starts at `ms` arrive (main.cpp).
void start(PlayerModel &m, int ms) {
    m.setDecoderClock(true);
    m.setPosition(ms);
    m.setLoading(true);
    m.setTrack("Song", "Album", "Artist", "", 200000, "spotify:track:x");
    m.setPosition(ms);
    m.setPaused(false);
    m.setLoading(false);
}

void near(int got, int want, int line) {
    if (got < want - 80 || got > want + 80) {
        std::printf("FAIL line %d: %d ms, expected about %d\n", line, got, want);
        check_failures()++;
    }
}
#define NEAR(got, want) near(got, want, __LINE__)

// Offline demo: no decoder, the wall clock runs alone.
void withoutDecoder() {
    tests++;
    PlayerModel m;
    m.setTrack("Song", "", "", "", 200000, "");
    m.setPaused(false);
    after(5000);
    CHECK_EQ(position(m), 5000);
}

// The clock waits for the first decoded block, however long the download is.
void holdsUntilDecoded() {
    tests++;
    PlayerModel m;
    start(m, 0);
    after(3000);
    CHECK_EQ(position(m), 0);
    m.syncPosition(500, 480);
    after(400);
    NEAR(position(m), 420);
}

// The end of the previous track is still in the ring when the next one starts.
void previousTail() {
    tests++;
    PlayerModel m;
    start(m, 0);
    m.syncPosition(23, 1500);
    after(20);
    m.syncPosition(200, 1500);
    NEAR(position(m), 0);
    after(1000);
    m.syncPosition(1700, 1500);
    NEAR(position(m), 200);
}

// The network stalls: the ring runs dry and the clock stops with the sound.
void stallStopsTheClock() {
    tests++;
    PlayerModel m;
    start(m, 0);
    for (int ms = 0; ms < 20000; ms += 400) {
        m.syncPosition(ms + 1500, 1500);
        after(400);
    }
    NEAR(position(m), 20000);
    after(30000);
    NEAR(position(m), 21100);
    m.syncPosition(21200, 50);
    NEAR(position(m), 21150);
    after(40);
    m.syncPosition(22000, 800);
    NEAR(position(m), 21200);
}

// Blocks decoded before the seek reached the decoder say nothing about it.
void seekIgnoresOldBlocks() {
    tests++;
    PlayerModel m;
    start(m, 0);
    m.syncPosition(1500, 1400);
    after(1000);
    m.syncPosition(2500, 1400);
    m.setPosition(120000);
    m.syncPosition(2600, 1400);
    CHECK_EQ(position(m), 120000);
    after(700);                       // the chunk downloads
    CHECK_EQ(position(m), 120000);
    m.syncPosition(120100, 90);
    after(60);
    NEAR(position(m), 120070);
}

// A seek the decoder never carried out must not freeze the clock.
void lostSeekRecovers() {
    tests++;
    PlayerModel m;
    start(m, 0);
    m.syncPosition(1500, 1400);
    m.setPosition(120000);
    for (int ms = 1500; ms < 8000; ms += 400) {
        m.syncPosition(ms + 1400, 1400);
        after(400);
    }
    NEAR(position(m), 8300);
}

void pauseKeepsThePosition() {
    tests++;
    PlayerModel m;
    start(m, 0);
    m.syncPosition(1500, 1450);
    after(1000);
    m.setPaused(true);
    int held = position(m);
    CHECK(!m.playing());
    after(60000);
    m.syncPosition(2500, 1450);       // the decoder fills the ring, then waits
    CHECK_EQ(position(m), held);
    m.setPaused(false);
    CHECK(m.playing());
    after(500);
    NEAR(position(m), held + 500);
}

// The screen shows a spinner, then says that it waits for the network.
void tellsHowLongItWaits() {
    tests++;
    PlayerModel m;
    start(m, 0);
    m.syncPosition(1500, 1450);
    after(1000);
    CHECK_EQ(m.snapshot().waitedMs, 0);
    after(2500);                      // nothing decoded since: 1.45 s were left
    NEAR(m.snapshot().waitedMs, 2050);
    m.syncPosition(1600, 50);         // it goes on
    CHECK_EQ(m.snapshot().waitedMs, 0);
    after(3000);
    m.setPaused(true);
    CHECK_EQ(m.snapshot().waitedMs, 0);
    m.setPaused(false);
    m.setLoading(true);
    after(700);
    NEAR(m.snapshot().waitedMs, 700);
    m.setLoading(true);
    after(300);
    NEAR(m.snapshot().waitedMs, 1000);
    m.setLoading(false);
    CHECK_EQ(m.snapshot().waitedMs, 0);
}

void theEndIsNoWait() {
    tests++;
    PlayerModel m;
    start(m, 0);
    const int length = m.snapshot().durationMs;
    m.setPosition(length - 1000);
    m.syncPosition(length, 1000);
    after(5000);
    CHECK_EQ(m.snapshot().waitedMs, 0);
}

}  // namespace

int main() {
    tellsHowLongItWaits();
    theEndIsNoWait();
    withoutDecoder();
    holdsUntilDecoded();
    previousTail();
    stallStopsTheClock();
    seekIgnoresOldBlocks();
    lostSeekRecovers();
    pauseKeepsThePosition();
    return check_report("player_model", tests);
}
