#pragma once

// PCM queue between the decoder and the audio output thread.
//
// The decoder pushes whatever size it decodes; the output thread takes fixed
// blocks (one hardware buffer each). Pause holds the queued audio, flush drops
// it and frees a push that waits for room, close ends both sides.
//
// Nothing polls: every change notifies the side that waits for it, so a paused
// player costs no CPU. Every caller must be a pthread (start_pthread), since a
// raw kernel thread may not touch a condition variable.
//
// A push that finds the ring full waits for a quarter of it, not for one block:
// the decoder then works in bursts of about 0.4 s and sleeps in between,
// instead of waking 43 times a second.

// After a cut, the sound starts again with half a ring: a block at a time, as
// they came in, was a rattle.

#include <algorithm>
#include <chrono>              // NOLINT
#include <condition_variable>  // NOLINT
#include <cstddef>
#include <cstdint>
#include <mutex>               // NOLINT

#include "CircularBuffer.h"

class AudioOutputQueue {
 public:
    AudioOutputQueue(size_t capacity, size_t blockBytes)
        : ring_(capacity), block_(blockBytes), refill_(std::max(blockBytes, capacity / 4)),
          resume_(std::max(blockBytes, capacity / 2)) {}

    // Copies `bytes`, waiting for room. Returns fewer when a flush or close
    // happened meanwhile: the rest belonged to the dropped audio.
    size_t push(const uint8_t *data, size_t bytes) {
        std::unique_lock<std::mutex> lock(mutex_);
        const uint64_t epoch = epoch_;
        size_t done = 0;
        while (done < bytes && !closed_ && epoch == epoch_) {
            size_t n = ring_.write(data + done, bytes - done);
            done += n;
            if (n > 0) {
                pushedAt_ = Clock::now();
                data_.notify_one();
            }
            if (done == bytes) break;
            room_.wait(lock, [&] {
                return closed_ || epoch != epoch_ || ring_.available() >= refill_;
            });
        }
        return done;
    }

    // Fills `out` with one block. Waits while paused or while less than a
    // block is queued (the last partial block of a stream waits for the next
    // track, which keeps tracks back to back). False once closed.
    bool popBlock(uint8_t *out) {
        std::unique_lock<std::mutex> lock(mutex_);
        // Running dry while it plays is a cut in the sound.
        if (flowing_ && !paused_ && ring_.size() < block_) {
            cuts_++;
            dry_ = true;
        }
        while (true) {
            data_.wait(lock, [&] { return closed_ || (!paused_ && ring_.size() >= block_); });
            if (closed_) return false;
            if (!dry_ || ring_.size() >= resume_) break;
            // Nothing more for a while: the end of a song, or all there is.
            const auto quiet = pushedAt_ + std::chrono::milliseconds(kQuietMs);
            if (Clock::now() >= quiet) break;
            data_.wait_until(lock, quiet);
        }
        dry_ = false;
        flowing_ = true;
        ring_.read(out, block_);
        if (ring_.available() >= refill_) room_.notify_one();
        return true;
    }

    void setPaused(bool paused) {
        std::lock_guard<std::mutex> guard(mutex_);
        paused_ = paused;
        data_.notify_one();
    }

    bool paused() const {
        std::lock_guard<std::mutex> guard(mutex_);
        return paused_;
    }

    void flush() {
        std::lock_guard<std::mutex> guard(mutex_);
        ring_.emptyBuffer();
        flowing_ = false;
        dry_ = false;
        epoch_++;
        room_.notify_one();
        data_.notify_one();
    }

    void close() {
        std::lock_guard<std::mutex> guard(mutex_);
        closed_ = true;
        room_.notify_all();
        data_.notify_all();
    }

    bool closed() const {
        std::lock_guard<std::mutex> guard(mutex_);
        return closed_;
    }

    // How many times the sound stopped for want of data. A flush is not one.
    uint32_t cuts() const {
        std::lock_guard<std::mutex> guard(mutex_);
        return cuts_;
    }

    size_t queuedBytes() const { return ring_.size(); }
    size_t blockBytes() const { return block_; }
    size_t capacity() const { return ring_.capacity(); }

 private:
    using Clock = std::chrono::steady_clock;
    static constexpr int kQuietMs = 500;

    mutable std::mutex mutex_;
    std::condition_variable room_;
    std::condition_variable data_;
    CircularBuffer ring_;
    const size_t block_;
    const size_t refill_;   // free bytes that wake a push waiting for room
    const size_t resume_;   // queued bytes that end a cut
    bool paused_ = false;
    bool closed_ = false;
    bool flowing_ = false;   // a block left since the last flush
    bool dry_ = false;       // cut, and not started again yet
    Clock::time_point pushedAt_{};   // when bytes last came in
    uint32_t cuts_ = 0;
    uint64_t epoch_ = 0;   // bumped by flush
};
