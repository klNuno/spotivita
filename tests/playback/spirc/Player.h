// The player as spirc sees it: spirc_test.cpp ends its loads and its tracks.
#pragma once
#include <functional>
#include <memory>
#include <vector>

#include "MercuryManager.h"
#include "PlayerSupport.h"
#include "SpotifyTrack.h"

struct AudioSink {};

struct Player {
    static inline Player *last = nullptr;

    Player(std::shared_ptr<MercuryManager>, std::shared_ptr<AudioSink>) { last = this; }

    std::function<void()> endOfFileCallback;
    std::function<void()> preloadCallback;
    std::function<void(const std::vector<uint8_t> &)> preloadFailed;
    std::function<void(const std::vector<uint8_t> &, const TrackInfo &, bool)> trackAdvanced;
    std::function<void(const spotivita::TrackFailure &)> trackFailed;
    std::function<void()> flushOutput;
    std::function<void(uint32_t)> positionDecoded;
    trackChangedCallback trackChanged;

    int loads = 0;
    std::vector<uint8_t> gid;   // of the last load
    bool idle = true;
    bool paused = false;
    std::function<void()> loaded;

    uint32_t positionMs = 0;
    void handleLoad(std::shared_ptr<TrackReference> track, std::function<void()> &done, uint32_t position, bool) {
        loads++;
        positionMs = position;
        gid = track->gid;
        loaded = done;
    }
    void finishLoad() {
        if (!loaded) return;   // dropped
        idle = false;
        loaded();
    }
    void finishTrack() {
        idle = true;
        endOfFileCallback();
    }

    void setVolume(uint32_t) {}
    std::vector<uint8_t> prepared;   // gid
    void preload(std::shared_ptr<TrackReference> track) { prepared = track->gid; }
    void dropPreload() { prepared.clear(); }
    int refusalsForgotten = 0;
    void forgetRefusals() { refusalsForgotten++; }
    void dropLoad() { loaded = nullptr; }
    bool isIdle() { return idle; }
    void pause() { paused = true; }
    void play() { paused = false; }
    void cancelCurrentTrack() { idle = true; }
    void seekMs(size_t) {}
    void stop() {}
};
