// The real VitaAudioSink on an audio port that fails, is refused and comes back.
#include <atomic>
#include <chrono>  // NOLINT
#include <memory>
#include <thread>  // NOLINT
#include <vector>

#include "../check.h"
#include "PortRecovery.h"
#include "VitaAudioSink.h"
#include "psp2/audioout.h"

namespace {

void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

template <class Ready>
bool within(int ms, Ready ready) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!ready()) {
        if (std::chrono::steady_clock::now() > limit) return false;
        sleepMs(2);
    }
    return true;
}

// Blocks whose samples say which one it is, from 1.
void feed(VitaAudioSink *sink, int first, int count) {
    for (int n = first; n < first + count; n++) {
        std::vector<int16_t> block(2048, static_cast<int16_t>(n));
        sink->feedPCMFrames(reinterpret_cast<uint8_t *>(block.data()), block.size() * 2);
    }
}

void whenToOpenAgain() {
    PortRecovery port;
    CHECK(!port.due(0));
    port.failed();
    port.failed();
    CHECK(port.mayPass() && !port.due(100));
    port.worked();   // not in a row
    port.failed();
    port.failed();
    CHECK(!port.due(200));
    port.failed();
    CHECK(!port.mayPass());
    CHECK(port.due(1000));
    // It did not help: 1, 2, 5, then every 5 s.
    uint64_t now = 1000;
    for (uint64_t wait : {1000, 2000, 5000, 5000}) {
        port.refused(now);
        port.failed();
        CHECK(!port.due(now + wait - 1));
        now += wait;
        CHECK(port.due(now));
    }
    port.worked();
    CHECK(!port.due(now + 60000));
    // Refused from the start: after a second.
    PortRecovery none;
    none.refused(500);
    CHECK(!none.mayPass() && !none.due(1499) && none.due(1500));
}

// A port that fails returned at once: the song raced by in silence.
void aFailingPortKeepsThePace() {
    auto sink = std::make_unique<VitaAudioSink>();
    sink->volumeChanged(32768);
    feed(sink.get(), 1, 4);
    CHECK(within(3000, [] { return Port::blocks() >= 2; }));
    Port::refuses = true;
    Port::failing = -1;
    Port::calls = 0;
    const uint32_t before = sink->bufferedMs();
    feed(sink.get(), 5, 50);
    sleepMs(300);
    CHECK(Port::calls < 30);
    CHECK(sink->bufferedMs() > before + 500);   // 50 blocks are 1160 ms
    // Opened again once it is possible, at the volume it had.
    Port::refuses = false;
    CHECK(within(2500, [] { return Port::opened == 2; }));
    const size_t heard = Port::blocks();
    feed(sink.get(), 55, 20);
    CHECK(within(3000, [&] { return Port::blocks() > heard; }));
    CHECK_EQ(Port::volume.load(), 16384);
    CHECK_EQ(Port::released.load(), 1);
}

// Three errors, and the new port plays on from the block that failed.
void nothingIsLostToAShortFailure() {
    Port::opened = Port::released = 0;
    {
        std::lock_guard<std::mutex> guard(Port::mutex);
        Port::heard.clear();
    }
    auto sink = std::make_unique<VitaAudioSink>();
    Port::failing = 2;
    feed(sink.get(), 1, 4);
    CHECK(within(3000, [] { return Port::blocks() == 4; }));
    CHECK_EQ(Port::opened.load(), 1);
    Port::failing = -1;
    feed(sink.get(), 5, 24);
    CHECK(within(4000, [] { return Port::blocks() == 28; }));
    CHECK_EQ(Port::opened.load(), 2);
    std::lock_guard<std::mutex> guard(Port::mutex);
    // The first three rise from silence.
    for (size_t i = 3; i < Port::heard.size(); i++) CHECK_EQ(Port::heard[i], static_cast<int>(i) + 1);
}

// Without the right to play in the background, the sound goes on and the right
// is asked again.
void theBackgroundIsAskedAgain() {
    Port::background = false;
    Port::acquired = 0;
    auto sink = std::make_unique<VitaAudioSink>();
    const size_t heard = Port::blocks();
    feed(sink.get(), 1, 60);
    CHECK(within(3000, [&] { return Port::blocks() > heard; }));
    CHECK(within(4000, [] { return Port::acquired == 2; }));
    Port::background = true;
}

}  // namespace

int main() {
    whenToOpenAgain();
    aFailingPortKeepsThePace();
    nothingIsLostToAShortFailure();
    theBackgroundIsAskedAgain();
    return check_report("audio_sink", 4);
}
