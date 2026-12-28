// Host tests for the download side of playback: audio chunks, their manager,
// the timed semaphore and the byte stream the Vorbis decoder reads.
// The access point is a stub (stubs/MercuryManager.h).
#include <algorithm>
#include <atomic>
#include <chrono>  // NOLINT
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <thread>  // NOLINT
#include <vector>

#include "../check.h"
#include "ChunkedByteStream.h"

// Memory for a whole range runs out on demand.
static std::atomic<bool> outOfMemory{false};
void *operator new(size_t bytes) {
    void *p = outOfMemory && bytes >= 0x10000 ? nullptr : malloc(bytes);
    if (p == nullptr) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }

namespace {

using Clock = std::chrono::steady_clock;
using Answer = MercuryManager::Answer;
using Request = MercuryManager::Request;

constexpr size_t kChunk = AUDIO_CHUNK_SIZE;

long elapsedMs(Clock::time_point since) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - since).count();
}

std::vector<uint8_t> song(size_t bytes) {
    std::vector<uint8_t> data(bytes);
    uint32_t x = 12345;
    for (auto &b : data) {
        x = x * 1664525u + 1013904223u;
        b = static_cast<uint8_t>(x >> 24);
    }
    return data;
}

std::vector<uint8_t> key() {
    std::vector<uint8_t> k(16);
    for (size_t i = 0; i < k.size(); i++) k[i] = static_cast<uint8_t>(i * 7 + 1);
    return k;
}

std::unique_ptr<ChunkedByteStream> openStream(const std::shared_ptr<MercuryManager> &ap) {
    auto stream = std::make_unique<ChunkedByteStream>(ap);
    stream->setFileId(std::vector<uint8_t>(20, 1));
    stream->setKey(key());
    stream->open();
    return stream;
}

// Reads to the end as the Vorbis reader does, 1 KB at a time.
std::vector<uint8_t> readAll(ChunkedByteStream *stream) {
    std::vector<uint8_t> out;
    uint8_t buf[1024];
    while (size_t n = stream->read(buf, sizeof(buf))) out.insert(out.end(), buf, buf + n);
    return out;
}

bool matches(const std::vector<uint8_t> &got, const std::vector<uint8_t> &plain, size_t from) {
    return got.size() == plain.size() - from && memcmp(got.data(), plain.data() + from, got.size()) == 0;
}

// ---- AudioChunk ------------------------------------------------------------

void chunkEndsInsideAnAesBlock() {
    // 36 bytes: two AES blocks and a quarter. ASan sees a write past the end.
    auto plain = song(36);
    auto k = key();
    AudioChunk chunk(1, k, 0, 36);
    std::vector<uint8_t> sealed(plain);
    for (size_t i = 0; i < sealed.size(); i++) sealed[i] ^= Crypto::keystream(k, 0x3f630d93u + i / 16, i % 16);
    chunk.appendData(sealed.data(), sealed.size());
    chunk.finalize();
    CHECK_EQ(chunk.decryptedData.capacity(), 36u);   // one allocation, exact
    std::vector<uint8_t> got(36);
    chunk.readData(got.data(), 0, 17);
    chunk.readData(got.data() + 17, 17, 19);
    CHECK(got == plain);
    bool thrown = false;
    try {
        chunk.readData(got.data(), 30, 7);
    } catch (const std::out_of_range &) {
        thrown = true;
    }
    CHECK(thrown);
}

void managerReadsPackets() {
    AudioChunkManager manager;
    auto k = key();
    auto chunk = manager.registerNewChunk(0x0102, k, 0, 1024);
    std::vector<uint8_t> header(24);
    header[0] = 1;
    header[1] = 2;
    header[8] = 25;   // file size in words: 100 bytes
    manager.processPacket(header, false);
    CHECK_EQ(chunk->headerFileSize.load(), 100u);
    manager.processPacket({9}, false);                 // too short: ignored
    manager.processPacket(std::vector<uint8_t>(24), false);   // sequence 0: nobody
    std::vector<uint8_t> data(2 + 78, 0x55);
    data[0] = 1;
    data[1] = 2;
    manager.processPacket(data, false);
    // Audio data of the size of a header is still audio data.
    std::vector<uint8_t> tail(24, 0x66);
    tail[0] = 1;
    tail[1] = 2;
    manager.processPacket(tail, false);
    CHECK_EQ(chunk->headerFileSize.load(), 100u);
    CHECK(!chunk->isLoaded);
    manager.processPacket({1, 2}, false);
    CHECK(chunk->isLoaded);
    CHECK_EQ(chunk->decryptedData.size(), 100u);
    CHECK_EQ(chunk->startPosition.load(), 0u);
    CHECK_EQ(chunk->endPosition.load(), 100u);

    auto refused = manager.registerNewChunk(7, k, 0, 1024);
    manager.processPacket({0, 7, 0, 1}, true);
    CHECK(refused->isFailed);
    CHECK_EQ(refused->isLoadedSemaphore->twait(0), 0);
    auto pending = manager.registerNewChunk(8, k, 0, 1024);
    manager.failAllChunks();
    CHECK(pending->isFailed);
    CHECK(!chunk->isFailed);   // already complete
    manager.close();
}

void semaphoreWaitsTheWholeTime() {
    // Upstream dropped the carry: the wait ended at once when it crossed a
    // second, and lasted 0 ms for 1000. Fifty waits cover the second.
    WrappedSemaphore semaphore(1);
    for (int i = 0; i < 50; i++) {
        auto start = Clock::now();
        CHECK(semaphore.twait(25) != 0);
        CHECK(elapsedMs(start) >= 23);
    }
    auto start = Clock::now();
    CHECK(semaphore.twait(1000) != 0);
    CHECK(elapsedMs(start) >= 990);
    semaphore.give();
    CHECK_EQ(semaphore.twait(1000), 0);
}

// ---- ChunkedByteStream -----------------------------------------------------

void readsAWholeFile() {
    // Not a multiple of anything but the 4-byte words Spotify counts in.
    auto plain = song(5 * kChunk + 12340);
    auto ap = std::make_shared<MercuryManager>(plain);
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    CHECK_EQ(stream->size(), plain.size());
    stream->setEnableLoadAhead(true);
    CHECK(matches(readAll(stream.get()), plain, 167));
    CHECK(!stream->lost());
    // Header, end, rest of the first chunk, then chunks 1 to 4 once: the 12 KB
    // of chunk 5 came with the end.
    auto requests = ap->requests();
    CHECK_EQ(requests.size(), 3u + 4u);
    size_t asked = 0;
    for (const auto &r : requests) asked += std::min(r.end, plain.size()) - r.start;
    CHECK(asked <= plain.size() + 0x4000 + 16);
}

std::unique_ptr<ChunkedByteStream> openForward(const std::shared_ptr<MercuryManager> &ap) {
    auto stream = std::make_unique<ChunkedByteStream>(ap);
    stream->setFileId(std::vector<uint8_t>(20, 1));
    stream->setKey(key());
    stream->setReadsEnd(false);
    stream->open();
    return stream;
}

// A song whose length is known: its end comes last, once.
void readsForwardOnly() {
    auto plain = song(5 * kChunk + 12340);
    auto ap = std::make_shared<MercuryManager>(plain);
    auto stream = openForward(ap);
    CHECK(stream->waitReady());
    CHECK_EQ(ap->requests().size(), 2u);
    stream->setEnableLoadAhead(true);
    CHECK(matches(readAll(stream.get()), plain, 167));
    CHECK(!stream->lost());
    auto requests = ap->requests();
    CHECK_EQ(requests.size(), 2u + 5u);
    size_t asked = 0;
    for (const auto &r : requests) asked += std::min(r.end, plain.size()) - r.start;
    CHECK_EQ(asked, plain.size());
}

void readsShortFiles() {
    for (size_t bytes : {400u, 0x4000u, 0x10000u, 0x10010u, 0x12344u, 400u, 0x4000u, 0x10000u, 0x10010u, 0x12344u}) {
        static int round = 0;
        auto plain = song(bytes);
        auto ap = std::make_shared<MercuryManager>(plain);
        auto stream = round++ < 5 ? openStream(ap) : openForward(ap);
        CHECK(stream->waitReady());
        stream->setEnableLoadAhead(true);
        CHECK(matches(readAll(stream.get()), plain, 167));
        CHECK(!stream->lost());
    }
}

void openingDoesNotWait() {
    auto plain = song(3 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    ap->delayMs = 60;
    auto start = Clock::now();
    auto stream = openStream(ap);
    CHECK(!stream->poll());
    CHECK(elapsedMs(start) < 50);
    // Polled from the cspot thread, the opening goes through by itself.
    while (!stream->poll() && elapsedMs(start) < 2000) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK_EQ(ap->requests().size(), 3u);
    CHECK(stream->waitReady());
    CHECK_EQ(stream->size(), plain.size());
}

void theKeyMayFollowTheFirstRanges() {
    auto plain = song(3 * kChunk + 20);
    for (bool complete : {false, true}) {
        auto ap = std::make_shared<MercuryManager>(plain);
        ap->songKey = key();
        ap->delayMs = 20;
        ChunkedByteStream stream(ap);
        stream.setFileId(std::vector<uint8_t>(20, 1));
        stream.open();
        // Asked at once, without the key; the key comes back before or after them.
        CHECK_EQ(ap->requests().size(), 1u);
        if (complete) CHECK(stream.waitReady());
        if (complete) std::this_thread::sleep_for(std::chrono::milliseconds(40));
        stream.setKey(key());
        CHECK(stream.waitReady());
        stream.setEnableLoadAhead(true);
        CHECK(matches(readAll(&stream), plain, 167));
    }
}

void seeksStayInsideTheFile() {
    auto plain = song(9 * kChunk + 400);
    auto ap = std::make_shared<MercuryManager>(plain);
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    // The second half of the first chunk is gone once the reader is far away.
    stream->setEnableLoadAhead(true);
    uint8_t buf[1024];
    for (size_t to : {8 * kChunk + 5, size_t{100000}, 4 * kChunk, 4 * kChunk - 1024, plain.size() - 3, size_t{167}}) {
        stream->seek(to);
        size_t n = stream->read(buf, sizeof(buf));
        CHECK(n > 0);
        CHECK(memcmp(buf, plain.data() + to, n) == 0);
        CHECK_EQ(stream->position(), to + n);
    }
    const size_t before = ap->requests().size();
    stream->seek(plain.size());   // the Vorbis reader asks where the file ends
    CHECK_EQ(stream->read(buf, sizeof(buf)), 0u);
    CHECK_EQ(ap->requests().size(), before);
    for (const auto &r : ap->requests()) CHECK(r.start < plain.size());
    CHECK(!stream->lost());
}

void loadsTheWholeSongAhead() {
    auto plain = song(60 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    ap->oneAtATime = true;
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    stream->setEnableLoadAhead(true);
    // The reader is still in the first ranges, with a request every 1 KB.
    uint8_t buf[1024];
    CHECK(!stream->hasAhead(3));
    const size_t asked = 3 + 59;
    const auto start = Clock::now();
    for (int i = 1; ap->requests().size() < asked && elapsedMs(start) < 20000; i++) {
        if (i % 300 == 0) stream->seek(167);   // however long the answers take
        CHECK(stream->read(buf, sizeof(buf)) > 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK_EQ(ap->requests().size(), asked);
    CHECK(stream->hasAhead(3));
    // Nothing more to ask for, forward or back.
    for (size_t to : {50 * kChunk + 9, size_t{70000}, 20 * kChunk, size_t{167}}) {
        stream->seek(to);
        CHECK_EQ(stream->read(buf, sizeof(buf)), sizeof(buf));
        CHECK(memcmp(buf, plain.data() + to, sizeof(buf)) == 0);
    }
    CHECK(matches(readAll(stream.get()), plain, 167 + 1024));
    CHECK_EQ(ap->requests().size(), asked);
}

// Longer than what the console keeps: refilled in bursts, dropped behind.
void loadsLongFilesInBursts() {
    auto plain = song(300 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    stream->setEnableLoadAhead(true);
    size_t requests = ap->requests().size();
    int bursts = 0;
    size_t lastRequestAt = 0;
    std::vector<uint8_t> buf(32 * 1024);
    for (size_t at = 167; at < 290 * kChunk;) {
        size_t n = stream->read(buf.data(), buf.size());
        CHECK(n > 0);
        if (n == 0) return;
        at += n;
        while (!ap->settled()) std::this_thread::sleep_for(std::chrono::microseconds(200));
        const size_t now = ap->requests().size();
        if (now != requests) {
            if (at - lastRequestAt > 8 * kChunk) bursts++;
            lastRequestAt = at;
            requests = now;
        }
        CHECK(ap->requests().back().start <= at + 130 * kChunk);
    }
    if (bursts < 1 || bursts > 4) std::printf("bursts: %d\n", bursts);
    CHECK(bursts >= 1 && bursts <= 4);
}

// A song prepared while another plays: its first megabyte, no more.
void preparesASongInAdvance() {
    auto plain = song(60 * kChunk);
    for (size_t bytes : {60 * kChunk, 2 * kChunk + 5000, size_t{3000}}) {
        auto ap = std::make_shared<MercuryManager>(std::vector<uint8_t>(plain.begin(), plain.begin() + bytes));
        auto stream = openStream(ap);
        const auto start = Clock::now();
        while (!stream->poll(true) && elapsedMs(start) < 2000) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        CHECK(elapsedMs(start) < 2000);
        const size_t asked = ap->requests().size();
        CHECK_EQ(asked, bytes == 3000 ? 1u : bytes < 3 * kChunk ? 3u + 1u : 3u + 8u);
        CHECK(stream->poll(true));
        CHECK_EQ(ap->requests().size(), asked);
        stream->setEnableLoadAhead(true);
        CHECK(matches(readAll(stream.get()), std::vector<uint8_t>(plain.begin(), plain.begin() + bytes), 167));
    }
}

void lostAnswersAreAskedAgain() {
    auto plain = song(6 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    // Lost: the first header answer, then the first answer for each chunk.
    std::vector<size_t> seen;
    ap->answer = [&seen](const Request &r) {
        bool first = std::find(seen.begin(), seen.end(), r.start) == seen.end();
        seen.push_back(r.start);
        return first ? Answer::Lose : Answer::Serve;
    };
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    stream->setEnableLoadAhead(true);
    CHECK(matches(readAll(stream.get()), plain, 167));
    CHECK(!stream->lost());
}

void rangesOvertakenAreAskedAgainBeforeTheReader() {
    // Two answers are lost while the ranges after them arrive. The reader goes
    // at the pace of a 320 kb/s song: 16 KB every 4 ms, a hundred times faster.
    auto plain = song(14 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    size_t at = 167;   // answer() runs on this thread, inside read()
    std::vector<size_t> askedAt[14];
    ap->answer = [&](const Request &r) {
        const size_t index = r.start / kChunk;
        if (r.start % kChunk != 0 || (index != 3 && index != 8)) return Answer::Serve;
        askedAt[index].push_back(at);
        return askedAt[index].size() == 1 ? Answer::Lose : Answer::Serve;
    };
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    stream->setEnableLoadAhead(true);
    std::vector<uint8_t> got;
    uint8_t buf[1024];
    while (size_t n = stream->read(buf, sizeof(buf))) {
        got.insert(got.end(), buf, buf + n);
        at += n;
        if (at % (16 * 1024) < n) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    CHECK(matches(got, plain, 167));
    for (size_t index : {3, 8}) {
        CHECK_EQ(askedAt[index].size(), 2u);
        CHECK(askedAt[index].back() < index * kChunk);
    }
}

void slowLinksKeepPlaying() {
    // 160 ms a range, past the timeout of 100 ms: the sound stops and resumes,
    // but nothing is thrown away and asked again.
    auto plain = song(4 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    ap->packetMs = 5;
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    stream->setEnableLoadAhead(true);
    CHECK(matches(readAll(stream.get()), plain, 167));
    CHECK(!stream->lost());
    CHECK_EQ(ap->requests().size(), 3u + 3u);

    // The range of a seek waits for the two asked before it.
    auto longer = song(9 * kChunk);
    ap = std::make_shared<MercuryManager>(longer);
    ap->oneAtATime = true;
    stream = openStream(ap);
    CHECK(stream->waitReady());
    uint8_t buf[1024];
    CHECK(stream->read(buf, sizeof(buf)) > 0);
    ap->packetMs = 5;
    for (size_t chunk : {2, 4, 6}) stream->seek(chunk * kChunk);
    CHECK_EQ(stream->read(buf, sizeof(buf)), sizeof(buf));
    CHECK(memcmp(buf, longer.data() + 6 * kChunk, sizeof(buf)) == 0);
    CHECK_EQ(ap->requests().size(), 3u + 3u);

    // After a skip, the ranges of the last song are still ahead on the link.
    ap = std::make_shared<MercuryManager>(longer);
    ap->oneAtATime = true;
    ap->packetMs = 5;
    auto k = key();
    for (uint16_t index : {3, 4, 5}) ap->fetchAudioChunk({}, k, index);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    stream = openStream(ap);
    CHECK(stream->waitReady());
    CHECK_EQ(ap->requests().size(), 3u + 3u);   // one header, the end, the rest of chunk 0
}

void rangesWithAHoleAreAskedAgain() {
    auto plain = song(4 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    uint8_t buf[1024];
    CHECK(stream->read(buf, sizeof(buf)) > 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // the opening is over
    ap->packetMs = 1;
    outOfMemory = true;
    const size_t inside = 2 * kChunk + 100000;   // past the hole
    stream->seek(inside);
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    outOfMemory = false;
    CHECK(matches(readAll(stream.get()), plain, inside));
    CHECK(!stream->lost());
}

void aLostLinkOnlyPausesTheStream() {
    // The opening: asked before the loss, or while there is no link at all.
    auto plain = song(12 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    ap->connected = false;
    auto stream = openStream(ap);
    CHECK(!stream->poll());
    std::thread back([&ap] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        ap->connected = true;
    });
    CHECK(stream->waitReady());
    back.join();
    CHECK_EQ(ap->requests().size(), 3u);   // no attempt was spent on the dead link

    // While it plays: the ranges ahead still play, then the reader waits.
    stream->setEnableLoadAhead(true);
    std::vector<uint8_t> got;
    auto readTo = [&](size_t bytes) {
        uint8_t buf[1024];
        while (got.size() < bytes) {
            size_t n = stream->read(buf, sizeof(buf));
            CHECK(n > 0);
            if (n == 0) return;
            got.insert(got.end(), buf, buf + n);
        }
    };
    readTo(300 * 1024);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ap->cutLink();
    const size_t before = ap->requests().size();
    readTo(600 * 1024);
    CHECK_EQ(ap->requests().size(), before);
    back = std::thread([&ap] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        ap->connected = true;
    });
    auto rest = readAll(stream.get());
    back.join();
    got.insert(got.end(), rest.begin(), rest.end());
    CHECK(matches(got, plain, 167));
    CHECK(!stream->lost());

    // A link that comes and goes while the same range is on its way.
    ap = std::make_shared<MercuryManager>(plain);
    stream = openStream(ap);
    CHECK(stream->waitReady());
    ap->delayMs = 60;
    std::thread flap([&ap] {
        for (int i = 0; i < 6; i++) {
            const size_t asked = ap->requests().size();
            for (int ms = 0; ms < 2000 && ap->requests().size() == asked; ms++) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            ap->cutLink();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            ap->connected = true;
        }
    });
    stream->setEnableLoadAhead(false);
    CHECK(matches(readAll(stream.get()), plain, 167));
    CHECK(!stream->lost());
    flap.join();

    // A skip ends the wait.
    ap = std::make_shared<MercuryManager>(plain);
    stream = openStream(ap);
    CHECK(stream->waitReady());
    ap->cutLink();
    std::thread cancel([&stream] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        stream->abort();
    });
    auto start = Clock::now();
    readAll(stream.get());
    CHECK(elapsedMs(start) < 1000);
    cancel.join();
    CHECK(!stream->lost());
}

// Spotify refuses the login for good: what is in memory plays, then it ends.
void aLinkGivenUpEndsEveryWait() {
    auto plain = song(4 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    ap->connected = false;
    ap->signedOut = true;
    auto opening = openStream(ap);
    std::atomic<bool> over{false};
    std::thread limit([&] {
        for (int i = 0; i < 200 && !over; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!over) opening->abort();
    });
    CHECK(!opening->waitReady());
    CHECK(!over.exchange(true));
    limit.join();
    CHECK(opening->failed());

    ap = std::make_shared<MercuryManager>(plain);
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    over = false;
    limit = std::thread([&] {
        for (int i = 0; i < 200 && !over; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!over) stream->abort();
    });
    uint8_t first[1024];
    CHECK_EQ(stream->read(first, sizeof(first)), sizeof(first));
    ap->signedOut = true;
    ap->cutLink();
    CHECK(readAll(stream.get()).size() < plain.size() - 167 - sizeof(first));
    over = true;
    limit.join();
    CHECK(stream->lost());   // cut, not finished
}

void failuresAreAskedAgainThenGiveUp() {
    auto plain = song(4 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    ap->answer = [](const Request &r) { return r.number % 2 == 0 ? Answer::Fail : Answer::Serve; };
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    CHECK(matches(readAll(stream.get()), plain, 167));

    // One chunk never comes: the stream ends early and says so.
    auto gone = std::make_shared<MercuryManager>(plain);
    gone->answer = [](const Request &r) { return r.start == 2 * kChunk ? Answer::Fail : Answer::Serve; };
    stream = openStream(gone);
    CHECK(stream->waitReady());
    CHECK_EQ(readAll(stream.get()).size(), 2 * kChunk - 167);
    CHECK(stream->lost());

    // No header at all: the open fails after four requests.
    auto dead = std::make_shared<MercuryManager>(plain);
    dead->answer = [](const Request &) { return Answer::Lose; };
    stream = openStream(dead);
    CHECK(!stream->waitReady());
    CHECK_EQ(stream->size(), 0u);
    CHECK_EQ(dead->requests().size(), 4u);
}

void refusedRangesWaitBetweenAttempts() {
    auto plain = song(6 * kChunk);
    std::vector<uint64_t> asked;   // the dates of the requests for range `refused`
    size_t refused = 0;
    auto refusing = [&](size_t start) {
        refused = start;
        asked.clear();
        auto ap = std::make_shared<MercuryManager>(plain);
        ap->answer = [&](const Request &r) {
            if (r.start != refused) return Answer::Serve;
            asked.push_back(MercuryManager::monotonicMs());
            return Answer::Fail;
        };
        return ap;
    };
    auto spaced = [&](size_t requests) {
        CHECK_EQ(asked.size(), requests);
        for (size_t i = 1; i < asked.size(); i++) CHECK(asked[i] - asked[i - 1] >= (500u << std::min<size_t>(i - 1, 2)));
    };
    // The opening, from the cspot thread alone.
    auto ap = refusing(0);
    auto stream = openStream(ap);
    const auto start = Clock::now();
    while (!stream->poll() && elapsedMs(start) < 3000) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK(stream->failed());
    spaced(4);

    // The range that the reader needs.
    ap = refusing(2 * kChunk);
    stream = openStream(ap);
    CHECK(stream->waitReady());
    CHECK_EQ(readAll(stream.get()).size(), 2 * kChunk - 167);
    CHECK(stream->lost());
    spaced(4);

    // One it has not reached: while it plays, then while the song is prepared.
    for (bool plays : {true, false}) {
        ap = refusing(3 * kChunk);
        stream = openStream(ap);
        CHECK(stream->waitReady());
        stream->setEnableLoadAhead(plays);
        uint8_t buf[64];
        const auto since = Clock::now();
        while (elapsedMs(since) < 500) {
            if (plays) CHECK(stream->read(buf, sizeof(buf)) > 0);
            else stream->poll(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(asked.size() >= 2);   // the ranges before it start the count again
        for (size_t i = 1; i < asked.size(); i++) CHECK(asked[i] - asked[i - 1] >= 500);
    }

    // A skip ends the pause.
    MercuryManager::clockSpeed = 1;
    ap = refusing(2 * kChunk);
    stream = openStream(ap);
    CHECK(stream->waitReady());
    std::thread cancel([&stream] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        stream->abort();
    });
    const auto before = Clock::now();
    readAll(stream.get());
    CHECK(elapsedMs(before) < 450);
    cancel.join();
}

void aStartInTheMiddleAsksForItsPlaceFirst() {
    const size_t bytes = 10 * kChunk + 5000;
    auto plain = song(bytes);
    // The first bytes of the ranges asked after the header, a song of 100 s.
    auto asked = [&](uint32_t positionMs, uint32_t durationMs) {
        auto ap = std::make_shared<MercuryManager>(plain);
        ChunkedByteStream stream(ap);
        stream.setFileId(std::vector<uint8_t>(20, 1));
        stream.setKey(key());
        stream.setReadsEnd(false);
        stream.setStart(positionMs, durationMs);
        stream.open();
        CHECK(stream.waitReady());
        std::vector<size_t> starts;
        for (const auto &r : ap->requests()) starts.push_back(r.start);
        CHECK(!starts.empty() && starts[0] == 0);
        starts.erase(starts.begin());
        // What was not asked is found all the same.
        uint8_t buf[1024];
        stream.seek(0x10000);
        CHECK(stream.read(buf, sizeof(buf)) > 0 && buf[0] == plain[0x10000]);
        return starts;
    };
    auto at = [&](size_t byte) { return static_cast<uint32_t>(uint64_t{byte} * 100000 / bytes); };
    const size_t half = kChunk / 2;
    using Starts = std::vector<size_t>;
    CHECK(asked(0, 100000) == Starts{0x10000});
    CHECK(asked(at(4 * kChunk + half), 100000) == Starts{4 * kChunk});
    // The guess can miss by a little: the neighbour too, near an edge.
    CHECK(asked(at(4 * kChunk + 9000), 100000) == (Starts{4 * kChunk, 3 * kChunk}));
    CHECK(asked(at(5 * kChunk - 9000), 100000) == (Starts{4 * kChunk, 5 * kChunk}));
    CHECK(asked(at(kChunk + 9000), 100000) == (Starts{kChunk, 0x10000}));
    CHECK(asked(at(half + 9000), 100000) == Starts{0x10000});
    // Past the end, then with no duration.
    CHECK(asked(200000, 100000) == (Starts{10 * kChunk, 9 * kChunk}));
    CHECK(asked(50000, 0) == Starts{0x10000});
}

void theLevelOfTheSongComesFromItsHeader() {
    auto plain = song(2 * kChunk);
    const float gain = -6.0206f, peak = 1;
    memcpy(plain.data() + 144, &gain, 4);
    memcpy(plain.data() + 148, &peak, 4);
    auto ap = std::make_shared<MercuryManager>(plain);
    ap->delayMs = 30;
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    CHECK_EQ(stream->level(), 1 << 14);
    CHECK(matches(readAll(stream.get()), plain, 167));
    CHECK_EQ(ap->requests().size(), 4u);   // the header, its end, and two ranges
}

void aSilentWifiIsNotALostAnswer() {
    auto plain = song(2 * kChunk);
    auto ap = std::make_shared<MercuryManager>(plain);
    ap->silent = true;
    ap->delayMs = 150;   // one timeout alone takes 100 ms here
    auto stream = openStream(ap);
    CHECK(stream->waitReady());
    stream->setEnableLoadAhead(true);
    CHECK(matches(readAll(stream.get()), plain, 167));
    CHECK_EQ(ap->requests().size(), 4u);   // the header, the end and two ranges, once each
}

void abortEndsEveryWait() {
    auto plain = song(4 * kChunk);
    // While the header is awaited, then while a chunk is.
    for (size_t losesFrom : {size_t{0}, size_t{0x10000}}) {
        auto ap = std::make_shared<MercuryManager>(plain);
        ap->answer = [losesFrom](const Request &r) {
            return r.start >= losesFrom && r.start < 3 * kChunk ? Answer::Lose : Answer::Serve;
        };
        auto stream = openStream(ap);
        std::thread cancel([&stream] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            stream->abort();
        });
        auto start = Clock::now();
        if (stream->waitReady()) readAll(stream.get());
        CHECK(elapsedMs(start) < 900);   // one timeout alone takes 1 s here
        cancel.join();
        CHECK(!stream->lost());
        CHECK(stream->poll());
    }
}

}  // namespace

int main() {
    chunkEndsInsideAnAesBlock();
    managerReadsPackets();
    semaphoreWaitsTheWholeTime();
    readsAWholeFile();
    readsForwardOnly();
    readsShortFiles();
    openingDoesNotWait();
    theKeyMayFollowTheFirstRanges();
    seeksStayInsideTheFile();
    loadsTheWholeSongAhead();
    loadsLongFilesInBursts();
    preparesASongInAdvance();
    MercuryManager::clockSpeed = 100;   // from here on, answers get lost
    lostAnswersAreAskedAgain();
    rangesOvertakenAreAskedAgainBeforeTheReader();
    slowLinksKeepPlaying();
    rangesWithAHoleAreAskedAgain();
    aLostLinkOnlyPausesTheStream();
    aLinkGivenUpEndsEveryWait();
    failuresAreAskedAgainThenGiveUp();
    aSilentWifiIsNotALostAnswer();
    MercuryManager::clockSpeed = 10;
    abortEndsEveryWait();
    refusedRangesWaitBetweenAttempts();
    MercuryManager::clockSpeed = 1;
    aStartInTheMiddleAsksForItsPlaceFirst();
    theLevelOfTheSongComesFromItsHeader();
    return check_report("chunk stream", 24);
}
