// Host tests for the Vita audio path: the ring buffer and the output queue
// between the decoder and the audio port (tests/playback/run.sh).
#include <algorithm>
#include <atomic>
#include <chrono>  // NOLINT
#include <cstdint>
#include <cstring>
#include <thread>  // NOLINT
#include <vector>

#include "../check.h"
#include "AudioOutputQueue.h"
#include "CircularBuffer.h"

namespace {

std::vector<uint8_t> pattern(size_t n, uint8_t start) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; i++) v[i] = static_cast<uint8_t>(start + i);
    return v;
}

void ringBasics() {
    CircularBuffer ring(8);
    CHECK_EQ(ring.capacity(), 8u);
    CHECK_EQ(ring.size(), 0u);
    CHECK_EQ(ring.available(), 8u);

    auto a = pattern(6, 1);
    CHECK_EQ(ring.write(a.data(), a.size()), 6u);
    uint8_t out[8] = {};
    CHECK_EQ(ring.read(out, 4), 4u);
    CHECK(memcmp(out, a.data(), 4) == 0);

    // Wraps: 2 queued at offset 4, 6 more fit (2 at the end, 4 at the start).
    auto b = pattern(7, 50);
    CHECK_EQ(ring.write(b.data(), b.size()), 6u);   // only 6 free
    CHECK_EQ(ring.size(), 8u);
    CHECK_EQ(ring.available(), 0u);
    CHECK_EQ(ring.write(b.data(), 1), 0u);

    CHECK_EQ(ring.read(out, 8), 8u);
    const uint8_t want[8] = {5, 6, 50, 51, 52, 53, 54, 55};
    CHECK(memcmp(out, want, 8) == 0);
    CHECK_EQ(ring.read(out, 8), 0u);

    ring.write(a.data(), 3);
    ring.emptyBuffer();
    CHECK_EQ(ring.size(), 0u);
    CHECK_EQ(ring.read(out, 1), 0u);
    CHECK_EQ(ring.write(a.data(), a.size()), 6u);
    CHECK_EQ(ring.available(), 2u);
}

void ringZeroCapacity() {
    CircularBuffer ring(0);
    uint8_t byte = 7;
    CHECK_EQ(ring.write(&byte, 1), 0u);
    CHECK_EQ(ring.read(&byte, 1), 0u);
    CHECK_EQ(ring.available(), 0u);
}

void ringManyWraps() {
    // Odd sizes against a prime capacity cross the end in every position.
    CircularBuffer ring(13);
    uint8_t next = 0, expect = 0;
    for (int round = 0; round < 500; round++) {
        uint8_t in[11];
        size_t n = 1 + round % 11;
        for (size_t i = 0; i < n; i++) in[i] = static_cast<uint8_t>(next + i);
        size_t w = ring.write(in, n);
        next = static_cast<uint8_t>(next + w);
        uint8_t out[11];
        size_t r = ring.read(out, 1 + (round * 7) % 11);
        for (size_t i = 0; i < r; i++) CHECK_EQ(out[i], static_cast<uint8_t>(expect + i));
        expect = static_cast<uint8_t>(expect + r);
        CHECK(ring.size() <= ring.capacity());
    }
}

void queueBlocks() {
    AudioOutputQueue q(64, 16);
    uint8_t block[16];
    auto a = pattern(10, 0);
    CHECK_EQ(q.push(a.data(), a.size()), 10u);
    CHECK_EQ(q.queuedBytes(), 10u);

    // Less than a block: popBlock waits; it gives up only when closed.
    std::atomic<bool> got{false};
    std::thread consumer([&] {
        got = q.popBlock(block);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    CHECK(!got);
    auto b = pattern(10, 10);
    q.push(b.data(), b.size());
    consumer.join();
    CHECK(got);
    // The two pushes come out back to back: no gap between them.
    auto want = pattern(16, 0);
    CHECK(memcmp(block, want.data(), 16) == 0);
    CHECK_EQ(q.queuedBytes(), 4u);
}

void queuePauseHolds() {
    AudioOutputQueue q(64, 16);
    auto a = pattern(32, 0);
    q.push(a.data(), a.size());
    q.setPaused(true);
    CHECK(q.paused());

    std::atomic<int> popped{0};
    uint8_t block[16];
    std::thread consumer([&] {
        while (q.popBlock(block)) popped++;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    CHECK_EQ(popped.load(), 0);          // nothing plays while paused
    CHECK_EQ(q.queuedBytes(), 32u);      // and nothing is lost
    q.setPaused(false);
    for (int i = 0; i < 100 && popped.load() < 2; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK_EQ(popped.load(), 2);
    q.close();
    consumer.join();
    CHECK(q.closed());
}

// Only a queue that runs dry while it plays cuts the sound: not the start, a
// pause or a flush.
void queueCountsCuts() {
    AudioOutputQueue q(64, 16);
    std::atomic<int> popped{0};
    std::thread consumer([&] {
        uint8_t block[16];
        while (q.popBlock(block)) popped++;
    });
    auto a = pattern(16, 0);
    auto play = [&](int upTo) {
        q.push(a.data(), a.size());
        for (int i = 0; i < 200 && popped.load() < upTo; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));   // back in its wait
    };
    CHECK_EQ(q.cuts(), 0u);
    play(1);
    CHECK_EQ(q.cuts(), 1u);
    q.flush();
    play(2);
    CHECK_EQ(q.cuts(), 2u);
    q.setPaused(true);
    q.push(a.data(), a.size());
    q.push(a.data(), a.size());
    q.setPaused(false);
    for (int i = 0; i < 200 && popped.load() < 4; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(q.cuts(), 3u);   // the two blocks followed each other
    q.close();
    consumer.join();
}

// After a cut the sound waits for half the ring, or for all there is; a flush
// ends that wait.
void queueStartsAgainWithAReserve() {
    AudioOutputQueue q(128, 16);
    std::atomic<int> popped{0};
    std::thread consumer([&] {
        uint8_t block[16];
        while (q.popBlock(block)) popped++;
    });
    auto a = pattern(64, 0);
    const auto reaches = [&](int blocks) {
        for (int i = 0; i < 400 && popped.load() < blocks; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return popped.load() == blocks;
    };
    const auto since = [](std::chrono::steady_clock::time_point from) { return std::chrono::steady_clock::now() - from; };
    q.push(a.data(), 16);
    CHECK(reaches(1));   // the start waits for nothing
    // Dry now. Three blocks one by one are not enough, the fourth is.
    for (int i = 0; i < 3; i++) {
        q.push(a.data(), 16);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        CHECK_EQ(popped.load(), 1);
    }
    auto pushed = std::chrono::steady_clock::now();
    q.push(a.data(), 16);
    CHECK(reaches(5));
    CHECK(since(pushed) < std::chrono::milliseconds(300));
    // The last block of a song comes out without more behind it.
    q.push(a.data(), 16);
    CHECK(reaches(6));
    // A skip meanwhile: the next song starts at once.
    q.push(a.data(), 16);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    q.flush();
    pushed = std::chrono::steady_clock::now();
    q.push(a.data(), 16);
    CHECK(reaches(7));
    CHECK(since(pushed) < std::chrono::milliseconds(300));
    // A thumb on pause does not put off the end of the song.
    q.push(a.data(), 16);
    pushed = std::chrono::steady_clock::now();
    for (bool paused = true; popped.load() < 8 && since(pushed) < std::chrono::seconds(2); paused = !paused) {
        q.setPaused(paused);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    CHECK_EQ(popped.load(), 8);
    q.close();
    consumer.join();
}

void queueFlushFreesPush() {
    AudioOutputQueue q(32, 16);
    q.setPaused(true);
    auto a = pattern(100, 0);
    std::atomic<size_t> accepted{0};
    std::atomic<bool> done{false};
    std::thread producer([&] {
        accepted = q.push(a.data(), a.size());   // full after 32, waits for room
        done = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    CHECK(!done);
    q.flush();                                   // a skip: drop the rest
    producer.join();
    CHECK_EQ(accepted.load(), 32u);
    CHECK_EQ(q.queuedBytes(), 0u);

    // The next track pushes normally after the flush.
    CHECK_EQ(q.push(a.data(), 20), 20u);
    CHECK_EQ(q.queuedBytes(), 20u);
}

void queueCloseEndsBoth() {
    AudioOutputQueue q(32, 16);
    auto a = pattern(100, 0);
    std::atomic<size_t> accepted{0};
    std::thread producer([&] { accepted = q.push(a.data(), a.size()); });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    q.close();
    producer.join();
    CHECK_EQ(accepted.load(), 32u);
    uint8_t block[16];
    CHECK(!q.popBlock(block));
    CHECK_EQ(q.push(a.data(), 4), 0u);
}

// One decoder thread pushes two "tracks" in odd sizes while the output thread
// pops blocks and a third thread pauses and resumes: every byte comes out once,
// in order, with the second track right after the first.
void queueStreamsInOrder() {
    AudioOutputQueue q(4096, 256);
    const size_t trackBytes = 40000;
    std::vector<uint8_t> stream(trackBytes * 2);
    for (size_t i = 0; i < stream.size(); i++) stream[i] = static_cast<uint8_t>((i * 31) ^ (i >> 8));

    std::thread producer([&] {
        size_t pos = 0, step = 1;
        while (pos < stream.size()) {
            size_t n = std::min(stream.size() - pos, 1 + (step * 97) % 1023);
            CHECK_EQ(q.push(stream.data() + pos, n), n);
            pos += n;
            step++;
        }
    });
    std::atomic<bool> stopToggling{false};
    std::thread toggler([&] {
        bool p = false;
        while (!stopToggling) {
            p = !p;
            q.setPaused(p);
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        q.setPaused(false);
    });

    std::vector<uint8_t> out;
    uint8_t block[256];
    size_t full = (stream.size() / 256) * 256;
    while (out.size() < full && q.popBlock(block)) {
        out.insert(out.end(), block, block + 256);
    }
    producer.join();
    stopToggling = true;
    toggler.join();
    CHECK_EQ(out.size(), full);
    CHECK(memcmp(out.data(), stream.data(), full) == 0);
    // The partial last block waits for more audio instead of padding.
    CHECK_EQ(q.queuedBytes(), stream.size() - full);
    q.close();
}

}  // namespace

int main() {
    ringBasics();
    ringZeroCapacity();
    ringManyWraps();
    queueBlocks();
    queuePauseHolds();
    queueCountsCuts();
    queueStartsAgainWithAReserve();
    queueFlushFreesPush();
    queueCloseEndsBoth();
    queueStreamsInOrder();
    return check_report("audio_queue", 10);
}
