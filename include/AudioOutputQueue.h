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
//
// A song starts with a quarter of the ring, about 30 ms of decoding: with its
// first block alone it stopped again at once, for 60 ms. After a cut the sound
// waits for half a ring: a block at a time, as they came in, was a rattle.
//
// A sound cut anywhere in its wave clicks. Pause plays a few more blocks that
// fall to silence, resume rises, and what a flush drops falls under the start
// of what comes next.

#include <algorithm>
#include <chrono>              // NOLINT
#include <condition_variable>  // NOLINT
#include <cstddef>
#include <cstdint>
#include <mutex>               // NOLINT
#include <vector>

#include "CircularBuffer.h"

class AudioOutputQueue {
 public:
    // fadeBlocks: how long a fade lasts, for 16-bit stereo. 0 for none.
    AudioOutputQueue(size_t capacity, size_t blockBytes, int fadeBlocks = 0)
        : ring_(capacity), block_(blockBytes), refill_(std::max(blockBytes, capacity / 4)),
          resume_(std::max(blockBytes, capacity / 2)), needed_(refill_), fade_(fadeBlocks),
          dropped_(fadeBlocks * blockBytes / 2), droppedAt_(dropped_.size()), scratch_(blockBytes / 2) {}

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

    // Fills `out` with one block. Waits while paused, while too little is queued
    // to start, or while less than a block is (the last partial block of a
    // stream waits for the next track, which keeps tracks back to back). False
    // once closed.
    bool popBlock(uint8_t *out) {
        std::unique_lock<std::mutex> lock(mutex_);
        // Running dry while it plays is a cut in the sound.
        if (flowing_ && !paused_ && ring_.size() < block_) {
            cuts_++;
            needed_ = resume_;
        }
        while (true) {
            data_.wait(lock, [&] {
                return closed_ || falling() || (ring_.size() >= block_ && (!paused_ || level_ > 0));
            });
            if (closed_) return false;
            // Nothing more for a while: the end of a song, or all there is.
            const auto quiet = pushedAt_ + std::chrono::milliseconds(kQuietMs);
            if (ring_.size() >= block_ && (ring_.size() >= needed_ || Clock::now() >= quiet)) needed_ = 0;
            if (needed_ == 0 || paused_ || falling()) break;
            data_.wait_until(lock, quiet);
        }
        int16_t *samples = reinterpret_cast<int16_t *>(out);
        if (ring_.size() >= block_ && needed_ == 0 && (!paused_ || level_ > 0)) {
            const int left = static_cast<int>(ring_.size() / block_);
            ring_.read(out, block_);
            const int from = level_;
            // All the way down before the ring is empty.
            level_ = paused_ ? from - (from + left - 1) / left : std::min(from + 1, fade_);
            scale(samples, from, level_);
            flowing_ = true;
            if (ring_.available() >= refill_) room_.notify_one();
        } else {
            std::fill_n(out, block_, uint8_t{0});
        }
        if (falling()) {
            mix(samples, &dropped_[droppedAt_]);
            droppedAt_ += block_ / 2;
        }
        return true;
    }

    void setPaused(bool paused) {
        std::lock_guard<std::mutex> guard(mutex_);
        paused_ = paused;
        if (paused && silent()) level_ = 0;
        data_.notify_one();
    }

    bool paused() const {
        std::lock_guard<std::mutex> guard(mutex_);
        return paused_;
    }

    void flush() {
        std::lock_guard<std::mutex> guard(mutex_);
        keepEnd();
        ring_.emptyBuffer();
        level_ = 0;
        flowing_ = false;
        needed_ = refill_;
        epoch_++;
        room_.notify_one();
        data_.notify_one();
    }

    // Nothing more comes: what is queued plays, however short.
    void finish() {
        std::lock_guard<std::mutex> guard(mutex_);
        needed_ = 0;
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

    // Nothing of the ring is heard now.
    bool silent() const { return !flowing_ || needed_ > 0 || ring_.size() < block_; }
    // What a flush dropped still plays.
    bool falling() const { return droppedAt_ < dropped_.size(); }

    // One block, from a level to another, in fade_ steps.
    void scale(int16_t *samples, int from, int to) const {
        if (from == fade_ && to == fade_) return;
        const int frames = static_cast<int>(block_ / 4);
        for (int i = 0; i < frames; i++) {
            const int gain = (from * frames + (to - from) * i) * 4096 / (fade_ * frames);
            samples[2 * i] = static_cast<int16_t>(samples[2 * i] * gain / 4096);
            samples[2 * i + 1] = static_cast<int16_t>(samples[2 * i + 1] * gain / 4096);
        }
    }

    void mix(int16_t *samples, const int16_t *more) const {
        for (size_t i = 0; i < block_ / 2; i++) {
            samples[i] = static_cast<int16_t>(std::clamp(samples[i] + more[i], -32768, 32767));
        }
    }

    // Takes the next blocks out of the ring and lets them fall to silence. Two
    // skips in a row: the first song may still fall.
    void keepEnd() {
        std::copy(dropped_.begin() + droppedAt_, dropped_.end(), dropped_.begin());
        size_t end = dropped_.size() - droppedAt_;
        std::fill(dropped_.begin() + end, dropped_.end(), int16_t{0});
        const int blocks = silent() ? 0 : std::min(level_, static_cast<int>(ring_.size() / block_));
        for (int i = 0; i < blocks; i++) {
            ring_.read(reinterpret_cast<uint8_t *>(scratch_.data()), block_);
            scale(scratch_.data(), level_ - level_ * i / blocks, level_ - level_ * (i + 1) / blocks);
            mix(&dropped_[i * block_ / 2], scratch_.data());
            end = std::max(end, (i + 1) * block_ / 2);
        }
        // Its end is where the ones that wait for it look.
        droppedAt_ = dropped_.size() - end;
        std::copy_backward(dropped_.begin(), dropped_.begin() + end, dropped_.end());
    }

    mutable std::mutex mutex_;
    std::condition_variable room_;
    std::condition_variable data_;
    CircularBuffer ring_;
    const size_t block_;
    const size_t refill_;   // free bytes that wake a push waiting for room, queued bytes that start a song
    const size_t resume_;   // queued bytes that end a cut
    size_t needed_;         // queued bytes the sound waits for, 0 while it plays
    const int fade_;
    int level_ = 0;          // how loud the next block starts, fade_ is full
    std::vector<int16_t> dropped_;   // the end of what was flushed, played from droppedAt_
    size_t droppedAt_;
    std::vector<int16_t> scratch_;
    bool paused_ = false;
    bool closed_ = false;
    bool flowing_ = false;   // a block left since the last flush
    Clock::time_point pushedAt_{};   // when bytes last came in
    uint32_t cuts_ = 0;
    uint64_t epoch_ = 0;   // bumped by flush
};
