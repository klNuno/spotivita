// Test double for the access point: serves ranges of a file in memory through
// the real AudioChunkManager, with lost answers, failures and delays on demand.
#pragma once

#include <arpa/inet.h>

#include <algorithm>
#include <atomic>
#include <chrono>  // NOLINT
#include <condition_variable>  // NOLINT
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>  // NOLINT
#include <thread>  // NOLINT
#include <utility>
#include <vector>

#include "AudioChunk.h"
#include "AudioChunkManager.h"
#include "Crypto.h"

#define AUDIO_CHUNK_SIZE 0x20000

class MercuryManager {
 public:
    enum class Answer { Serve, Lose, Fail };
    struct Request {
        size_t number;   // from 0, in the order asked
        size_t start;    // bytes
        size_t end;
    };

    explicit MercuryManager(std::vector<uint8_t> plain) : plain_(std::move(plain)) {}
    ~MercuryManager() {
        for (auto &t : servers_) t.join();
        chunkManager_.close();
    }

    // As a lost link does: every range on its way fails.
    void cutLink() {
        connected = false;
        chunkManager_.failAllChunks();
    }

    // How many times faster than real time the clock runs: at 100, a timeout of
    // 10 s takes 100 ms, and a busy computer can pass for a lost answer.
    inline static std::atomic<int> clockSpeed{1};
    static uint64_t monotonicMs() {
        using std::chrono::steady_clock;
        static const auto start = steady_clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(steady_clock::now() - start).count() * clockSpeed / 1000;
    }

    // A silent link leaves nothing unanswered: the real one judges it.
    uint64_t unansweredMs(uint64_t askedMs) const { return silent ? 0 : monotonicMs() - askedMs; }
    std::atomic<bool> silent{false};

    std::shared_ptr<AudioChunk> fetchAudioChunk(std::vector<uint8_t> file, std::vector<uint8_t> &key, uint16_t index) {
        return fetchAudioChunk(file, key, index * (AUDIO_CHUNK_SIZE / 4u), (index + 1) * (AUDIO_CHUNK_SIZE / 4u));
    }

    std::shared_ptr<AudioChunk> fetchAudioChunk(std::vector<uint8_t>, std::vector<uint8_t> &key, uint32_t start,
                                                uint32_t end) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (!connected) {
            auto dead = std::make_shared<AudioChunk>(sequence_, key, start * 4, end * 4);
            dead->fail(true);
            return dead;
        }
        Request request{requests_.size(), start * size_t{4}, end * size_t{4}};
        requests_.push_back(request);
        const uint16_t seq = sequence_++;
        auto chunk = chunkManager_.registerNewChunk(seq, key, start, end);
        onTheirWay_.push_back(chunk);
        Answer how = answer ? answer(request) : Answer::Serve;
        if (how != Answer::Lose) {
            // Spotify encrypts with the song's key, whatever the reader knows.
            auto cipher = songKey.empty() ? key : songKey;
            servers_.emplace_back([this, request, seq, cipher, how] { serve(request, seq, cipher, how); });
        }
        return chunk;
    }

    bool isConnected() const { return connected; }
    bool gaveUp() const { return signedOut; }
    uint32_t audioPackets() const { return chunkManager_.packets; }

    std::vector<Request> requests() {
        std::lock_guard<std::mutex> guard(mutex_);
        return requests_;
    }

    // Nothing is on its way: a reader that waits for this is slower than the
    // link, however busy the computer is.
    bool settled() {
        std::lock_guard<std::mutex> guard(mutex_);
        onTheirWay_.erase(std::remove_if(onTheirWay_.begin(), onTheirWay_.end(), [](const std::weak_ptr<AudioChunk> &one) {
            auto chunk = one.lock();
            return chunk == nullptr || chunk->isLoaded || chunk->isFailed;
        }), onTheirWay_.end());
        return onTheirWay_.empty();
    }

    std::function<Answer(const Request &)> answer;
    std::vector<uint8_t> songKey;        // empty: the key passed with the request
    std::atomic<bool> connected{true};
    std::atomic<bool> signedOut{false};  // with connected at false: no link comes back
    std::atomic<int> delayMs{0};         // before an answer starts
    std::atomic<int> packetMs{0};        // between two packets: a slow link
    std::atomic<bool> oneAtATime{false};   // each answer waits for the ones before, all served

 private:
    void serve(Request request, uint16_t seq, std::vector<uint8_t> key, Answer how) {
        if (delayMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delayMs.load()));
        auto packet = [seq](size_t extra) {
            std::vector<uint8_t> data(2 + extra);
            data[0] = static_cast<uint8_t>(seq >> 8);
            data[1] = static_cast<uint8_t>(seq);
            return data;
        };
        if (how == Answer::Fail) {
            chunkManager_.handleChunkData(packet(2), true);
            return;
        }
        std::unique_lock<std::mutex> link(link_, std::defer_lock);
        if (oneAtATime) {
            link.lock();
            turn_.wait(link, [&] { return served_ == request.number; });
        }
        auto header = packet(22);
        const uint32_t words = htonl(static_cast<uint32_t>(plain_.size() / 4));
        memcpy(header.data() + 5, &words, 4);
        chunkManager_.handleChunkData(std::move(header));
        const size_t end = std::min(request.end, plain_.size());
        for (size_t at = request.start; at < end;) {
            const size_t n = std::min<size_t>(end - at, 4096);
            if (packetMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(packetMs.load()));
            auto data = packet(n);
            for (size_t i = 0; i < n; i++) {
                const size_t p = at + i;
                const uint32_t block = 0x3f630d93u + static_cast<uint32_t>(p / 16);
                data[2 + i] = plain_[p] ^ Crypto::keystream(key, block, p % 16);
            }
            chunkManager_.handleChunkData(std::move(data));
            at += n;
        }
        chunkManager_.handleChunkData(packet(0));
        if (oneAtATime) {
            served_++;
            turn_.notify_all();
        }
    }

    std::vector<uint8_t> plain_;
    AudioChunkManager chunkManager_;
    std::mutex mutex_;
    std::mutex link_;
    std::condition_variable turn_;   // with link_
    size_t served_ = 0;
    std::vector<Request> requests_;
    std::vector<std::weak_ptr<AudioChunk>> onTheirWay_;
    std::vector<std::thread> servers_;
    uint16_t sequence_ = 0;
};
