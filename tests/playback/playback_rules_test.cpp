// Host tests for the playback rules shared by SpotifyTrack, Player,
// SpircController and MercuryManager (tests/playback/run.sh): audio key
// retries and refusals, the gapless preload, the failure policy, the messages
// the app shows, and the bookkeeping that keeps their threads apart.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <thread>  // NOLINT
#include <vector>

#include "../check.h"
#include "MercuryManagerSupport.h"
#include "PlayerSupport.h"

using spotivita::AudioKeyTable;
using spotivita::DeferredCalls;
using spotivita::PlaybackIssue;
using spotivita::TrackFailure;
using spotivita::TrackFailureKind;
using spotivita::TrackSlots;

namespace {

int tests = 0;

void keyRetries() {
    tests++;
    // Five retries, then give up: six requests over 42 s outlast the ~30 s
    // throttle after a burst.
    std::vector<uint32_t> delays;
    for (int failures = 1; spotivita::keyRetryDelayMs(failures) > 0; failures++) {
        delays.push_back(spotivita::keyRetryDelayMs(failures));
    }
    CHECK_EQ(delays.size(), 5u);
    uint32_t total = 0;
    for (size_t i = 0; i < delays.size(); i++) {
        total += delays[i];
        if (i > 0) CHECK(delays[i] >= delays[i - 1]);
    }
    CHECK(total > 30000);
    CHECK(total < 60000);
    CHECK_EQ(spotivita::keyRetryDelayMs(0), 0u);
    CHECK_EQ(spotivita::keyRetryDelayMs(-1), 0u);
    CHECK_EQ(spotivita::keyRetryDelayMs(6), 0u);
}

void keysRestForAllSongs() {
    tests++;
    spotivita::KeyRest rest;
    CHECK_EQ(rest.leftMs(0), 0u);
    // The same pauses as for one song, whichever song is refused.
    uint64_t now = 5000;
    for (uint32_t pause : {1000, 3000, 8000, 15000, 15000, 15000, 15000}) {
        rest.refused(now);
        CHECK_EQ(rest.leftMs(now), pause);
        CHECK_EQ(rest.leftMs(now + pause - 1), 1u);
        now += pause;
        CHECK_EQ(rest.leftMs(now), 0u);
    }
    rest.given();
    CHECK_EQ(rest.leftMs(now), 0u);
    rest.refused(now);
    CHECK_EQ(rest.leftMs(now), 1000u);
}

void seekAfterTheDecoder() {
    tests++;
    using spotivita::seekReloads;
    CHECK(!seekReloads(false, true, false, false, 5));   // it plays: the decoder moves
    CHECK(seekReloads(false, true, false, true, 5));     // decoded, its end still plays
    CHECK(!seekReloads(false, true, true, true, 5));     // the next one loads
    CHECK(!seekReloads(false, false, false, true, 5));   // stopped on a failure, or not started
    CHECK(seekReloads(true, false, false, true, 5));     // the last song of the queue ended
    CHECK(!seekReloads(true, false, false, true, 0));
}

void preloadTime() {
    tests++;
    using spotivita::timeToPreload;
    const uint32_t rate = spotivita::kPcmBytesPerSecond;
    const uint64_t second = rate;
    CHECK_EQ(spotivita::decodedPositionMs(0, rate), 1000u);
    CHECK_EQ(spotivita::decodedPositionMs(30000, rate / 2), 30500u);
    // A 3 min track: once it has played for 10 s.
    CHECK(!timeToPreload(180000, 0, second * 9, 0));
    CHECK(timeToPreload(180000, 0, second * 10, 0));
    // The queue changed at 0:40: 10 s later again, not at once.
    CHECK(!timeToPreload(180000, 0, second * 49, second * 40));
    CHECK(timeToPreload(180000, 0, second * 50, second * 40));
    // After a seek the base moves and the PCM count restarts. The last 30 s
    // do not wait.
    CHECK(timeToPreload(180000, 150000, 0, 0));
    CHECK(!timeToPreload(180000, 149000, 0, 0));
    // A track shorter than the lead preloads at once; unknown length never.
    CHECK(timeToPreload(10000, 0, 0, 0));
    CHECK(!timeToPreload(0, 0, second * 1000, 0));
    // 8 hours of PCM does not overflow the count.
    CHECK(timeToPreload(28800000, 0, second * 28800, second * 28799));
}

void upcoming() {
    tests++;
    using spotivita::upcomingIndex;
    using spotivita::QueueWindow;
    CHECK(spotivita::continueInApp(QueueWindow::More, false));
    CHECK(!spotivita::continueInApp(QueueWindow::Last, false));
    CHECK(spotivita::continueInApp(QueueWindow::Last, true));
    CHECK(!spotivita::continueInApp(QueueWindow::Whole, true));
    CHECK_EQ(upcomingIndex(0, 3, false, false, false), 1);
    CHECK_EQ(upcomingIndex(1, 3, false, false, false), 2);
    CHECK_EQ(upcomingIndex(2, 3, false, false, false), -1);   // end of the queue
    CHECK_EQ(upcomingIndex(2, 3, false, true, false), 0);     // repeat all wraps
    CHECK_EQ(upcomingIndex(2, 3, false, true, true), -1);     // the app sends the next part
    CHECK_EQ(upcomingIndex(1, 3, false, false, true), 2);
    CHECK_EQ(upcomingIndex(1, 3, true, false, false), 1);     // repeat one
    CHECK_EQ(upcomingIndex(2, 3, true, false, true), 2);
    CHECK_EQ(upcomingIndex(0, 1, false, true, false), 0);
    CHECK_EQ(upcomingIndex(0, 0, false, true, false), -1);
    CHECK_EQ(upcomingIndex(5, 3, false, true, false), -1);    // stale index
}

void failurePolicy() {
    tests++;
    using spotivita::stopAfterFailures;
    CHECK(!stopAfterFailures(1, 100));
    CHECK(!stopAfterFailures(2, 100));
    CHECK(stopAfterFailures(3, 100));
    CHECK(stopAfterFailures(4, 100));
    // Short queues stop once every track failed, even with repeat-all.
    CHECK(stopAfterFailures(1, 1));
    CHECK(!stopAfterFailures(1, 2));
    CHECK(stopAfterFailures(2, 2));
    CHECK(!stopAfterFailures(2, 0));
    CHECK(stopAfterFailures(3, 0));
}

void issues() {
    tests++;
    using Kind = PlaybackIssue::Kind;
    TrackFailure f;
    f.code = 2;
    f.attempt = 1;
    f.retryInMs = 1000;
    PlaybackIssue retry = spotivita::makeIssue(Kind::KeyRetrying, f);
    CHECK(!retry.stopped);
    CHECK(!retry.skipping);
    CHECK_EQ(retry.message, std::string("Spotify refused the audio key (code 2). Retrying in 1 s."));

    f.retryInMs = 8500;
    CHECK_EQ(spotivita::makeIssue(Kind::KeyRetrying, f).message,
             std::string("Spotify refused the audio key (code 2). Retrying in 9 s."));

    f.code = spotivita::kKeyTimeoutCode;
    f.retryInMs = 0;
    PlaybackIssue refused = spotivita::makeIssue(Kind::KeyRefused, f);
    CHECK(refused.stopped);
    CHECK_EQ(refused.message, std::string("Spotify refused the audio key (no answer). Press play to try again."));

    PlaybackIssue skip = spotivita::makeIssue(Kind::Unavailable, TrackFailure());
    CHECK(skip.skipping);
    CHECK(!skip.stopped);
    CHECK_EQ(skip.message, std::string("This song is not available. Skipping it."));
    PlaybackIssue last = spotivita::stoppedIssue(skip);
    CHECK(last.stopped);
    CHECK(!last.skipping);
    CHECK_EQ(last.message, std::string("This song is not available."));
    CHECK_EQ(spotivita::stoppedIssue(spotivita::makeIssue(Kind::StreamFailed, TrackFailure())).message,
             std::string("This song could not be played."));

    PlaybackIssue many = spotivita::makeIssue(Kind::TooManyFailures, TrackFailure());
    CHECK(many.stopped);
    CHECK(!many.message.empty());
    CHECK(PlaybackIssue().message.empty());
    CHECK(spotivita::issueMessage(PlaybackIssue()).empty());
}

void keyTable() {
    tests++;
    using Callback = std::function<void(bool, std::vector<uint8_t>)>;
    AudioKeyTable<Callback> table;
    int ownerA = 0, ownerB = 0;
    std::vector<int> answered;
    table.add(1, [&](bool, std::vector<uint8_t>) { answered.push_back(1); }, &ownerA, 1000);
    table.add(2, [&](bool, std::vector<uint8_t>) { answered.push_back(2); }, &ownerB, 1500);
    table.add(3, [&](bool, std::vector<uint8_t>) { answered.push_back(3); }, &ownerA, 2000);
    CHECK_EQ(table.size(), 3u);

    // Answers in any order reach their own request (upstream kept only the
    // newest, so the current track lost its key to the preload's request).
    AudioKeyTable<Callback>::Entry entry;
    CHECK(table.take(2, &entry));
    entry.callback(true, {});
    CHECK(table.take(1, &entry));
    entry.callback(true, {});
    CHECK(!table.take(1, &entry));   // answered once
    CHECK(!table.take(9, &entry));   // unknown
    CHECK_EQ(answered.size(), 2u);
    CHECK_EQ(answered[0], 2);
    CHECK_EQ(answered[1], 1);

    // Timeouts: only the late requests.
    table.add(4, nullptr, &ownerB, 9000);
    std::vector<std::pair<uint32_t, AudioKeyTable<Callback>::Entry>> expired;
    table.takeExpired([](uint64_t sentAt) { return sentAt < 2000; }, &expired);
    CHECK_EQ(expired.size(), 0u);
    table.takeExpired([](uint64_t sentAt) { return sentAt <= 2000; }, &expired);
    CHECK_EQ(expired.size(), 1u);
    CHECK_EQ(expired[0].first, 3u);
    CHECK_EQ(table.size(), 1u);

    // A deleted track drops its own requests only; null drops all.
    table.add(5, nullptr, &ownerA, 9000);
    table.removeOwner(&ownerA);
    CHECK_EQ(table.size(), 1u);
    CHECK(table.take(4, &entry));
    table.add(6, nullptr, &ownerA, 9000);
    table.add(7, nullptr, &ownerB, 9000);
    table.removeOwner(nullptr);
    CHECK_EQ(table.size(), 0u);
}

void deferredCalls() {
    tests++;
    DeferredCalls calls;
    int ownerA = 0, ownerB = 0;
    std::vector<std::string> ran;
    auto runPass = [&](uint64_t now) {
        uint64_t maxId = calls.lastId();
        std::function<void()> fn;
        while (calls.popDue(now, maxId, &fn)) fn();
    };
    calls.add(300, [&] { ran.push_back("late"); }, &ownerA);
    calls.add(100, [&] { ran.push_back("first"); }, &ownerA);
    calls.add(100, [&] { ran.push_back("second"); }, &ownerB);
    calls.add(200, [&] { ran.push_back("cancelled"); }, &ownerB);
    runPass(50);
    CHECK(ran.empty());
    runPass(100);
    CHECK_EQ(ran.size(), 2u);
    CHECK_EQ(ran[0], std::string("first"));    // same due time: insertion order
    CHECK_EQ(ran[1], std::string("second"));
    calls.cancelOwner(&ownerB);
    runPass(1000);
    CHECK_EQ(ran.size(), 3u);
    CHECK_EQ(ran[2], std::string("late"));
    CHECK_EQ(calls.size(), 0u);

    // A call that posts another with no delay: the new one waits for the
    // next pass instead of looping inside this one.
    int depth = 0;
    std::function<void()> again = [&] {
        depth++;
        calls.add(0, again, &ownerA);
    };
    calls.add(0, again, &ownerA);
    runPass(10);
    CHECK_EQ(depth, 1);
    runPass(10);
    CHECK_EQ(depth, 2);
    calls.cancelOwner(&ownerA);
    CHECK_EQ(calls.size(), 0u);

    // Any thread may add while the cspot thread runs passes.
    std::atomic<int> count{0};
    std::vector<std::thread> posters;
    for (int t = 0; t < 4; t++) {
        posters.emplace_back([&] {
            for (int i = 0; i < 500; i++) calls.add(0, [&] { count++; }, &ownerB);
        });
    }
    for (int i = 0; i < 2000 && count.load() < 2000; i++) {
        runPass(1);
        std::this_thread::yield();
    }
    for (auto &t : posters) t.join();
    runPass(1);
    CHECK_EQ(count.load(), 2000);
}

struct FakeTrack {
    explicit FakeTrack(int g) : gid(g) {}
    int gid;
    std::atomic<uint32_t> loadId{0};
    std::atomic<bool> loaded{false};
    std::atomic<bool> keyReady{false};
};

bool isLoaded(FakeTrack &t) { return t.loaded; }
bool isReady(FakeTrack &t) { return t.loaded && t.keyReady; }

void trackSlots() {
    tests++;
    TrackSlots<FakeTrack> slots;
    CHECK_EQ(slots.latestId(), 0u);

    auto *a = new FakeTrack(1);
    CHECK(slots.swapLoad(a) == nullptr);
    CHECK_EQ(a->loadId.load(), 1u);
    CHECK(slots.takeReadyLoad(isLoaded) == nullptr);   // not accepted yet
    CHECK(slots.withLoad(a, [&] { a->loaded = true; }));
    CHECK(slots.takeReadyLoad(isLoaded) == a);
    CHECK(!slots.hasLoad());
    uint32_t playing = a->loadId;

    // Near the end: preload B. It is not the newest track yet.
    auto *b = new FakeTrack(2);
    CHECK(slots.swapPreload(b) == nullptr);
    CHECK_EQ(b->loadId.load(), 0u);
    CHECK(slots.preloadMatches([](FakeTrack &t) { return t.gid == 2; }));
    CHECK(!slots.preloadMatches([](FakeTrack &t) { return t.gid == 3; }));
    CHECK(!slots.withLoad(b, [] {}));
    CHECK(slots.withPreload(b, [&] { b->loaded = true; }));
    CHECK(slots.takeReadyPreload(isReady) == nullptr);   // key still on the way
    b->keyReady = true;

    // A load waiting beats the preload at the end of the track.
    auto *c = new FakeTrack(3);
    slots.swapLoad(c);
    uint32_t loadIdC = c->loadId;
    CHECK(slots.latestId() != playing);   // events of A are now stale
    CHECK(slots.takeReadyPreload(isReady) == nullptr);
    delete slots.takeLoad();

    // Natural end with no load: B takes over with a new id.
    FakeTrack *next = slots.takeReadyPreload(isReady);
    CHECK(next == b);
    CHECK_EQ(b->loadId.load(), slots.latestId());
    CHECK(b->loadId.load() > loadIdC);
    CHECK(slots.takePreload() == nullptr);

    // handleLoad adopting a matching preload, dropping another.
    auto *d = new FakeTrack(4);
    slots.swapPreload(d);
    CHECK(slots.takePreloadIf([](FakeTrack &t) { return t.gid == 5; }) == nullptr);
    FakeTrack *adopted = slots.takePreloadIf([](FakeTrack &t) { return t.gid == 4; });
    CHECK(adopted == d);
    uint32_t before = slots.latestId();
    slots.swapLoad(adopted);
    CHECK_EQ(adopted->loadId.load(), before + 1);
    CHECK(slots.cancelLoad() == adopted);
    CHECK(!slots.hasLoad());
    CHECK(slots.latestId() != adopted->loadId);   // its events are stale too
    delete adopted;
    delete a;
    delete b;
}

// The cspot thread swaps loads while the player thread takes them: every
// track is taken or replaced exactly once (ASan reports a double delete, the
// counts a leak), and a taken track is stale exactly when a newer one exists.
void trackSlotsThreads() {
    tests++;
    TrackSlots<FakeTrack> slots;
    std::atomic<bool> done{false};
    std::atomic<int> played{0}, replaced{0};
    const int loads = 3000;

    std::thread player([&] {
        while (!done || slots.hasLoad()) {
            FakeTrack *t = slots.takeReadyLoad(isLoaded);
            if (t == nullptr) {
                std::this_thread::yield();
                continue;
            }
            CHECK(t->loadId <= slots.latestId());
            played++;
            delete t;
        }
    });
    for (int i = 0; i < loads; i++) {
        auto *t = new FakeTrack(i);
        t->loaded = true;
        FakeTrack *old = slots.swapLoad(t);
        if (old != nullptr) {
            replaced++;
            delete old;
        }
        if (i % 7 == 0) delete slots.swapPreload(new FakeTrack(-i));
    }
    done = true;
    player.join();
    delete slots.takePreload();
    CHECK_EQ(played.load() + replaced.load(), loads);
    CHECK_EQ(slots.latestId(), static_cast<uint32_t>(loads));
}

void loudness() {
    tests++;
    auto level = [](float gain, float peak) {
        uint8_t bytes[8];
        memcpy(bytes, &gain, 4);
        memcpy(bytes + 4, &peak, 4);
        return spotivita::songLevel(bytes);
    };
    const int32_t full = spotivita::kFullLevel;
    CHECK_EQ(level(0, 1), full);
    CHECK_EQ(level(-20, 1), full / 10 + 1);   // rounded
    CHECK_EQ(level(6, 0.1f), full);           // never louder
    CHECK_EQ(level(6, 2), full / 2);          // its peaks do not clip
    CHECK_EQ(level(-20, 2), full / 10 + 1);
    // Not a gain: a damaged header.
    CHECK_EQ(level(NAN, 1), full);
    CHECK_EQ(level(-10, NAN), full);
    CHECK_EQ(level(-10, 0), full);
    CHECK_EQ(level(-INFINITY, 1), full);
    CHECK_EQ(level(-41, 1), full);

    int16_t samples[] = {32767, -32768, 100, -100, 0};
    spotivita::setLevel(samples, 5, full);
    CHECK(samples[0] == 32767 && samples[1] == -32768);
    spotivita::setLevel(samples, 5, full / 2);
    CHECK(samples[0] == 16383 && samples[1] == -16384 && samples[2] == 50 && samples[3] == -50 && samples[4] == 0);
}

}  // namespace

int main() {
    loudness();
    keyRetries();
    keysRestForAllSongs();
    seekAfterTheDecoder();
    preloadTime();
    upcoming();
    failurePolicy();
    issues();
    keyTable();
    deferredCalls();
    trackSlots();
    trackSlotsThreads();
    return check_report("playback_rules", tests);
}
