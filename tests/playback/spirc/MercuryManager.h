// The link, held by spirc_test.cpp: frames go nowhere, runLater() calls wait
// for pass().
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

    static uint64_t monotonicMs() { return 0; }
    void execute(MercuryType, std::string, mercuryCallback &, mercuryCallback &frames) { subscription = frames; }
    void execute(MercuryType, std::string, mercuryCallback &, mercuryParts &) {}

    void runLater(uint32_t, std::function<void()> fn, const void *owner) { later_.push_back({owner, std::move(fn)}); }
    void cancelRunLater(const void *owner) {
        for (auto it = later_.begin(); it != later_.end();) it = it->first == owner ? later_.erase(it) : it + 1;
    }
    void pass() {
        auto due = std::move(later_);
        later_.clear();
        for (auto &call : due) call.second();
    }

 private:
    std::vector<std::pair<const void *, std::function<void()>>> later_;
};
