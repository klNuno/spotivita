#ifndef PLAYER_H
#define PLAYER_H

#include <vector>
#include <string>
#include <functional>
#include <atomic>
#include <mutex>

#include "Utils.h"
#include "MercuryManager.h"
#include "TrackReference.h"
#include "Session.h"
#include "SpotifyTrack.h"
#include "AudioSink.h"
#include "PlayerSupport.h"
#include "Task.h"

// Spotivita: plays one track at a time on its own thread and keeps two more:
// the load spirc asked for, and a preload of the next queue track, taken
// without a break when the playing one ends.
//
// Threads. The player task decodes. Every callback below runs on the cspot
// thread (posted through MercuryManager::runLater) and only while the track it
// is about is still the newest, so spirc never sees a stale event. Tracks are
// deleted outside currentTrackMutex and the slot lock: a SpotifyTrack
// destructor waits for its callbacks on the cspot thread, which take them.
class Player : public bell::Task {
private:
    std::shared_ptr<MercuryManager> manager;
    SpotifyTrack *currentTrack = nullptr;   // guarded by currentTrackMutex
    std::shared_ptr<AudioSink> audioSink;
    std::mutex loadTrackMutex;
    WrappedMutex currentTrackMutex;
    spotivita::TrackSlots<SpotifyTrack> slots;
    std::atomic<bool> paused{false};
    // A preload that plays before spirc handled trackAdvanced: its position
    // would show under the title of the last track.
    std::atomic<uint32_t> unannouncedId{0};
    // Given when a track may start or the player stops: the task sleeps on it.
    WrappedSemaphore wake;
    // Songs whose key was denied while they were prepared (cspot thread): their
    // load says so at once, the same answer would cost two more requests.
    struct Denied {
        std::vector<uint8_t> gid;
        TrackInfo info;
        spotivita::TrackFailure failure;
    };
    std::vector<Denied> denied;
    bool preloadKeys = true;   // cspot thread: false the first time
    void onPreloadFailed(SpotifyTrack *track, const spotivita::TrackFailure &failure);
    bool loadDenied(const std::vector<uint8_t> &gid);
    void runTask();
    SpotifyTrack *playTrack(SpotifyTrack *track, uint8_t *pcmOut, size_t pcmOutLen);
    void wire(SpotifyTrack *track);
    void onPcm(SpotifyTrack *track, uint8_t *data, size_t len);
    void onSeek(SpotifyTrack *track, uint32_t positionMs);
    void post(uint32_t loadId, std::function<void()> fn);
    void reportFailure(SpotifyTrack *track, const spotivita::TrackFailure &failure);

public:
    Player(std::shared_ptr<MercuryManager> manager, std::shared_ptr<AudioSink> audioSink);
    ~Player();
    // A track ended by itself and no preload was ready: spirc moves the queue on.
    std::function<void()> endOfFileCallback;
    // timeToPreload(): spirc may preload(). Called a first time to prepare the
    // song, a second one for its key.
    std::function<void()> preloadCallback;
    // The song prepared, by its gid, cannot be played: spirc may preload() the
    // one after it.
    std::function<void(const std::vector<uint8_t> &)> preloadFailed;
    // The preload took over without a break. Arguments: its gid, its metadata
    // and whether that metadata arrived (it always has once a key did).
    std::function<void(const std::vector<uint8_t> &, const TrackInfo &, bool)> trackAdvanced;
    // The loading or playing track failed, or its key request is retried.
    std::function<void(const spotivita::TrackFailure &)> trackFailed;
    // Player thread: drops the PCM queued before a seek, and the position of
    // the last decoded sample (the sink still has to play what is queued).
    std::function<void()> flushOutput;
    std::function<void(uint32_t)> positionDecoded;
    int volume = 255;
    uint32_t logVolume;
    std::atomic<bool> isRunning = false;
    trackChangedCallback trackChanged;
    std::mutex runningMutex;

    void setVolume(uint32_t volume);
    // Loads a track for spirc. A position of 0 takes a matching preload, which
    // may already have its key and first chunks.
    void handleLoad(std::shared_ptr<TrackReference> track, std::function<void()> &trackLoadedCallback, uint32_t position_ms, bool isPaused);
    // Loads `track` ahead, silently: only preloadFailed hears of its failures.
    void preload(std::shared_ptr<TrackReference> track);
    // Forgets the track that loads and the end of the one that played.
    void dropLoad();
    // The queue changed: forget the preload and ask preloadCallback again later.
    void dropPreload();
    // Another queue: a key denied in the last one is asked for again.
    void forgetRefusals() { denied.clear(); }
    // No track decodes (between a natural end and the next load, or stopped).
    bool isIdle();
    void pause();
    void cancelCurrentTrack();
    void seekMs(size_t positionMs);
    void feedPCM(uint8_t *data, size_t len);
    void play();
    void stop();
};

#endif
