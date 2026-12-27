// The link, held by spirc_test.cpp: frames are only counted, runLater() calls
// wait for pass().
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "TimeProvider.h"

typedef std::vector<std::vector<uint8_t>> mercuryParts;
struct MercuryResponse {
    mercuryParts parts;
};
typedef std::function<void(std::unique_ptr<MercuryResponse>)> mercuryCallback;
enum class MercuryType { SUB, SEND };

class MercuryManager {
 public:
    std::shared_ptr<TimeProvider> timeProvider = std::make_shared<TimeProvider>();
    mercuryCallback subscription;

    static inline uint64_t clockMs = 0;
    int frames = 0;            // sent to the account
    bool networkTakes = true;  // what is written leaves the console

    static uint64_t monotonicMs() { return clockMs; }
    bool flush() { return networkTakes; }
    void execute(MercuryType, std::string, mercuryCallback &, mercuryCallback &answers) { subscription = answers; }
    void execute(MercuryType, std::string, mercuryCallback &, mercuryParts &) { frames++; }

    void runLater(uint32_t delayMs, std::function<void()> fn, const void *owner) {
        later_.push_back({owner, clockMs + delayMs, std::move(fn)});
    }
    void cancelRunLater(const void *owner) {
        for (auto it = later_.begin(); it != later_.end();) it = it->owner == owner ? later_.erase(it) : it + 1;
    }
    // One pass of the cspot thread, `ms` after the last one.
    void pass(uint32_t ms = 1000) {
        clockMs += ms;
        std::vector<Call> due, rest;
        for (auto &call : later_) (call.dueMs <= clockMs ? due : rest).push_back(std::move(call));
        later_ = std::move(rest);
        for (auto &call : due) call.fn();
    }

 private:
    struct Call {
        const void *owner;
        uint64_t dueMs;
        std::function<void()> fn;
    };
    std::vector<Call> later_;
};
