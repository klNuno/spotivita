#pragma once

// PCM queue between the decoder and the audio output thread.
//
// The decoder pushes whatever size it decodes; the output thread takes fixed
// blocks (one hardware buffer each). Pause holds the queued audio, flush drops
// it and frees a push that waits for room, close ends both sides.
//
// Waits poll every 10 ms on top of the condition variables: setPaused, flush
// and close may run on the cspot thread, a raw kernel thread that must not
// touch a condition variable, so they only change state under the lock.
// push and popBlock themselves must run on pthreads (start_pthread).

#include <chrono>              // NOLINT
#include <condition_variable>  // NOLINT
#include <cstddef>
#include <cstdint>
#include <mutex>               // NOLINT

#include "CircularBuffer.h"

class AudioOutputQueue {
 public:
    AudioOutputQueue(size_t capacity, size_t blockBytes) : ring_(capacity), block_(blockBytes) {}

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
                data_.notify_one();
            } else {
                room_.wait_for(lock, kPoll);
            }
        }
        return done;
    }

    // Fills `out` with one block. Waits while paused or while less than a
    // block is queued (the last partial block of a stream waits for the next
    // track, which keeps tracks back to back). False once closed.
    bool popBlock(uint8_t *out) {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!closed_) {
            if (!paused_ && ring_.size() >= block_) {
                ring_.read(out, block_);
                room_.notify_one();
                return true;
            }
            data_.wait_for(lock, kPoll);
        }
        return false;
    }

    void setPaused(bool paused) {
        std::lock_guard<std::mutex> guard(mutex_);
        paused_ = paused;
    }

    bool paused() const {
        std::lock_guard<std::mutex> guard(mutex_);
        return paused_;
    }

    void flush() {
        std::lock_guard<std::mutex> guard(mutex_);
        ring_.emptyBuffer();
        epoch_++;
    }

    void close() {
        std::lock_guard<std::mutex> guard(mutex_);
        closed_ = true;
    }

    bool closed() const {
        std::lock_guard<std::mutex> guard(mutex_);
        return closed_;
    }

    size_t queuedBytes() const { return ring_.size(); }
    size_t blockBytes() const { return block_; }
    size_t capacity() const { return ring_.capacity(); }

 private:
    static constexpr std::chrono::milliseconds kPoll{10};

    mutable std::mutex mutex_;
    std::condition_variable room_;
    std::condition_variable data_;
    CircularBuffer ring_;
    const size_t block_;
    bool paused_ = false;
    bool closed_ = false;
    uint64_t epoch_ = 0;   // bumped by flush
};
