#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>  // NOLINT
#include <string>
#include <utility>

// Buttons pressed for the song another device plays. Each is a request that
// takes a second or more on this Wi-Fi: queued one behind the other, they went
// out long after the thumb had given up, and out of date.
//
// press() keeps only what still means something; one thread at a time carries
// the presses out with next().
class RemotePresses {
 public:
    struct Press {
        std::string device;     // its id
        std::string name;
        std::string endpoint;   // pause, resume, seek_to, skip_next, skip_prev
        int64_t valueMs = -1;
        uint64_t atUs = 0;
    };

    // True when nobody carries the presses out: the caller then does, by
    // calling next() until it returns false.
    bool press(Press press) {
        std::lock_guard<std::mutex> guard(mutex_);
        drop([&](const Press &p) { return p.device != press.device; });
        if (isState(press)) {
            const char *opposite = press.endpoint == "pause" ? "resume" : "pause";
            // Two presses before the first one left: nothing to say.
            const bool undone = drop([&](const Press &p) { return p.endpoint == opposite; });
            if (undone) return false;
            drop([&](const Press &p) { return p.endpoint == press.endpoint; });
        } else {
            // Where to go in a song that a skip leaves, or before the last jump.
            drop([](const Press &p) { return p.endpoint == "seek_to"; });
            if (isSkip(press) && std::count_if(waiting_.begin(), waiting_.end(), isSkip) >= kSkips) return false;
        }
        waiting_.push_back(std::move(press));
        if (running_) return false;
        running_ = true;
        return true;
    }

    // The next press to carry out. False when none is left.
    bool next(Press *out, uint64_t nowUs) {
        std::lock_guard<std::mutex> guard(mutex_);
        // The last pause or resume is still the state to reach, however late.
        drop([&](const Press &p) { return !isState(p) && nowUs - p.atUs > kTooOldUs; });
        if (waiting_.empty()) {
            running_ = false;
            return false;
        }
        *out = std::move(waiting_.front());
        waiting_.pop_front();
        return true;
    }

 private:
    static constexpr uint64_t kTooOldUs = 8000000;
    static constexpr int kSkips = 5;

    // Forgets the presses `gone` picks. True when there was one.
    template <typename F>
    bool drop(F gone) {
        const size_t before = waiting_.size();
        waiting_.erase(std::remove_if(waiting_.begin(), waiting_.end(), gone), waiting_.end());
        return waiting_.size() != before;
    }

    static bool isState(const Press &p) { return p.endpoint == "pause" || p.endpoint == "resume"; }
    static bool isSkip(const Press &p) { return p.endpoint.compare(0, 5, "skip_") == 0; }

    std::mutex mutex_;
    std::deque<Press> waiting_;
    bool running_ = false;
};
