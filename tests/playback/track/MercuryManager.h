// The link, held by track_test.cpp: it answers the requests, and the clock
// only moves with pass(), the one that plays the cspot thread.
#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>  // NOLINT
#include <string>
#include <utility>
#include <vector>

#include "ConstantParameters.h"
#include "MercuryResponse.h"
#include "PlayerSupport.h"
#include "platform/WrappedMutex.h"
#include "platform/WrappedSemaphore.h"

typedef std::function<void(std::unique_ptr<MercuryResponse>)> mercuryCallback;
typedef std::function<void(bool, std::vector<uint8_t>)> audioKeyCallback;
enum class MercuryType { GET };

class MercuryManager {
 public:
    char countryCode[2] = {'F', 'R'};
    static inline std::atomic<uint64_t> clockMs{1000};
    static uint64_t monotonicMs() { return clockMs; }
    bool isConnected() const { return true; }
    bool silent = false;   // the whole link, not one answer
    bool talks = true;     // other answers come all the time, not only the audio
    uint64_t unansweredMs(uint64_t askedMs) const {
        return silent || (talks ? clockMs.load() : heardMs) <= askedMs ? 0 : clockMs - askedMs;
    }

    uint32_t packets = 0;  // of audio, for any song
    uint64_t heardMs = 0;
    void hearAudio() {
        packets++;
        heardMs = clockMs;
    }
    uint32_t audioPackets() const { return packets; }

    int metadataAsked = 0;
    int keysAsked = 0;
    std::vector<uint8_t> keyFile;    // of the last key request
    std::vector<uint8_t> keyTrack;

    uint64_t execute(MercuryType, std::string, mercuryCallback &callback) {
        std::lock_guard<std::recursive_mutex> guard(callbacks_);
        metadata_[++metadataAsked] = callback;
        return metadataAsked;
    }
    void unregisterMercuryCallback(uint64_t id) {
        std::lock_guard<std::recursive_mutex> guard(callbacks_);
        metadata_.erase(id);
    }
    // Answers every metadata request with Wire::track, or with a refusal.
    void answerMetadata(int status = 200) {
        std::lock_guard<std::recursive_mutex> guard(callbacks_);
        for (auto &request : std::exchange(metadata_, {})) {
            auto answer = std::make_unique<MercuryResponse>();
            if (status == 200) answer->parts.push_back({1});
            answer->mercuryHeader.status_code = status;
            request.second(std::move(answer));
        }
    }

    void requestAudioKey(std::vector<uint8_t> track, std::vector<uint8_t> file, audioKeyCallback &callback, const void *owner) {
        std::lock_guard<std::recursive_mutex> guard(callbacks_);
        keysAsked++;
        keyTrack = track;
        keyFile = file;
        keys_[owner] = callback;
    }
    void freeAudioKeyCallback(const void *owner) {
        std::lock_guard<std::recursive_mutex> guard(callbacks_);
        keys_.erase(owner);
    }
    spotivita::KeyRest rest;
    uint32_t keyRestMs() {
        std::lock_guard<std::recursive_mutex> guard(callbacks_);
        return rest.leftMs(clockMs);
    }
    bool keyWanted() const { return !keys_.empty(); }
    void giveKeys() {
        std::lock_guard<std::recursive_mutex> guard(callbacks_);
        if (keyWanted()) rest.given();
        for (auto &request : std::exchange(keys_, {})) request.second(true, std::vector<uint8_t>(20, 7));
    }
    void refuseKeys(uint16_t code) {
        std::lock_guard<std::recursive_mutex> guard(callbacks_);
        const std::vector<uint8_t> answer = {0, 0, 0, 0, static_cast<uint8_t>(code >> 8), static_cast<uint8_t>(code)};
        if (keyWanted() && code == spotivita::kKeyThrottledCode) rest.refused(clockMs);
        for (auto &request : std::exchange(keys_, {})) request.second(false, answer);
    }

    void runLater(uint32_t delayMs, std::function<void()> fn, const void *owner) {
        std::lock_guard<std::mutex> guard(laterMutex_);
        later_.push_back({owner, clockMs + delayMs, std::move(fn)});
    }
    void cancelRunLater(const void *owner) {
        std::lock_guard<std::recursive_mutex> running(callbacks_);
        std::lock_guard<std::mutex> guard(laterMutex_);
        for (auto it = later_.begin(); it != later_.end();) it = it->owner == owner ? later_.erase(it) : it + 1;
    }
    // One pass of the cspot thread, `ms` after the last one.
    void pass(uint32_t ms = 0) {
        clockMs += ms;
        std::lock_guard<std::recursive_mutex> running(callbacks_);
        for (size_t due = count(); due > 0; due--) {
            std::function<void()> fn;
            {
                std::lock_guard<std::mutex> guard(laterMutex_);
                auto it = later_.begin();
                while (it != later_.end() && it->dueMs > clockMs) ++it;
                if (it == later_.end()) return;
                fn = std::move(it->fn);
                later_.erase(it);
            }
            fn();
        }
    }

 private:
    struct Call {
        const void *owner;
        uint64_t dueMs;
        std::function<void()> fn;
    };
    size_t count() {
        std::lock_guard<std::mutex> guard(laterMutex_);
        return later_.size();
    }
    std::recursive_mutex callbacks_;
    std::map<uint64_t, mercuryCallback> metadata_;
    std::map<const void *, audioKeyCallback> keys_;
    std::mutex laterMutex_;
    std::vector<Call> later_;
};
