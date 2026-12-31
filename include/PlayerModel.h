#pragma once

#include <psp2/kernel/processmgr.h>
#include <algorithm>
#include <atomic>
#include <mutex>  // NOLINT
#include <string>
#include <cstdint>
#include <cstdlib>

// Observable playback state shared between the cspot worker thread (writer) and
// the GUI thread (reader). This is the decoupling layer: the UI never touches
// cspot directly, so a protocol break stays contained to the adapter in main.
//
// The position runs from the last anchor (track load, seek, play or pause) with
// the wall clock, and the decoder corrects it: syncPosition says what is heard
// after each block. The clock never passes the last decoded sample, so it holds
// while a track or a seek buffers, and during a network stall.
class PlayerModel {
 public:
    void setTrack(const std::string& name, const std::string& album,
                  const std::string& artist, const std::string& imageUrl,
                  int durationMs, const std::string& uri, int queueIndex = -1) {
        std::lock_guard<std::mutex> g(mutex_);
        uri_ = uri;
        name_ = name;
        album_ = album;
        artist_ = artist;
        imageUrl_ = imageUrl;
        durationMs_ = durationMs;
        queueIndex_ = queueIndex;
        starts_++;
        jumpLocked(0);
        version_++;
    }

    void setPaused(bool paused) {
        std::lock_guard<std::mutex> g(mutex_);
        // Re-anchor at the current interpolated position so the clock freezes
        // (or resumes) cleanly across the state flip.
        positionAnchorMs_ = interpLocked();
        anchorAtUs_ = nowUs();
        paused_ = paused;
        version_++;
    }

    // From SEEK / LOAD / PLAYBACK_START events, or an optimistic local seek.
    void setPosition(int positionMs) {
        std::lock_guard<std::mutex> g(mutex_);
        jumpLocked(positionMs);
        version_++;
    }

    // A decoder feeds this model and calls syncPosition. Without one (offline
    // demo) the wall clock runs alone.
    void setDecoderClock(bool on) {
        std::lock_guard<std::mutex> g(mutex_);
        decoderClock_ = on;
    }

    // Player thread, after each block: the last sample decoded, and how much
    // audio waits between it and the speaker.
    void syncPosition(int decodedMs, int bufferedMs) {
        std::lock_guard<std::mutex> g(mutex_);
        if (loading_) return;
        // Below zero the speaker still plays the end of the previous track.
        int heard = decodedMs > bufferedMs ? decodedMs - bufferedMs : 0;
        // Decoded before a jump that has not reached the decoder yet.
        if (abs(heard - interpLocked()) > STALE_DRIFT_MS && nowUs() - jumpAtUs_ < STALE_WINDOW_US) return;
        decodedMs_ = decodedMs;
        // Against the clock itself: held at the last sample, it still runs.
        if (abs(heard - clockLocked()) > MAX_DRIFT_MS) {
            positionAnchorMs_ = heard;
            anchorAtUs_ = nowUs();
            version_++;
        }
    }

    // Between LOAD and PLAYBACK_START: the clock holds still and the UI shows
    // a spinner instead of a dead button.
    void setLoading(bool loading) {
        std::lock_guard<std::mutex> g(mutex_);
        positionAnchorMs_ = interpLocked();
        anchorAtUs_ = nowUs();
        loading_ = loading;
        loadingAtUs_ = nowUs();
        version_++;
    }

    void setIssue(const std::string &message, bool stopped) {
        std::lock_guard<std::mutex> g(mutex_);
        issue_ = message;
        if (stopped) {
            loading_ = false;
            paused_ = true;
        }
        version_++;
    }

    void setVolume(int volume0_65535) {
        volume_.store(volume0_65535);
        version_++;
    }

    // Changes with everything the screen shows but the running clock.
    unsigned version() const { return version_.load(); }

    bool playing() {
        std::lock_guard<std::mutex> g(mutex_);
        return !paused_;
    }

    // How long a song should have been heard and was not.
    int waitedMs() {
        std::lock_guard<std::mutex> g(mutex_);
        return waitedLocked();
    }

    struct Snapshot {
        std::string name, album, artist, imageUrl, issue;
        std::string uri;          // spotify:track:<id>, "" for an episode
        int queueIndex = -1;      // where it is among the tracks last sent, -1: unknown
        unsigned starts = 0;      // songs shown so far, the same one again too
        int durationMs = 0;
        int positionMs = 0;
        bool paused = true;
        bool loading = false;
        int waitedMs = 0;         // a song should be heard and is not, for this long
        int volume = 32767;
        unsigned version = 0;
    };

    Snapshot snapshot() {
        Snapshot s;
        refresh(&s);
        return s;
    }

    // Brings an earlier snapshot up to date. The GUI does it before each frame
    // and in each nap, so the strings are copied only after a change.
    void refresh(Snapshot *s) {
        std::lock_guard<std::mutex> g(mutex_);
        s->positionMs = interpLocked();
        s->waitedMs = waitedLocked();
        const unsigned version = version_.load();
        if (s->version == version) return;
        s->version = version;
        s->name = name_;
        s->issue = issue_;
        s->uri = uri_;
        s->queueIndex = queueIndex_;
        s->starts = starts_;
        s->album = album_;
        s->artist = artist_;
        s->imageUrl = imageUrl_;
        s->durationMs = durationMs_;
        s->paused = paused_;
        s->loading = loading_;
        s->volume = volume_.load();
    }

 private:
    static uint64_t nowUs() { return sceKernelGetProcessTimeWide(); }

    // Under this the clock is left alone: one hardware buffer is 23 ms.
    static constexpr int MAX_DRIFT_MS = 80;
    static constexpr int STALE_DRIFT_MS = 2500;
    static constexpr uint64_t STALE_WINDOW_US = 5000000;
    static constexpr int SONG_END_MS = 3000;

    void jumpLocked(int positionMs) {
        positionAnchorMs_ = positionMs;
        decodedMs_ = positionMs;
        anchorAtUs_ = jumpAtUs_ = nowUs();
    }

    int clockLocked() const {
        if (paused_ || loading_) return positionAnchorMs_;
        return positionAnchorMs_ + static_cast<int>((nowUs() - anchorAtUs_) / 1000);
    }

    // Loading, or run dry: the clock passed the last sample decoded. The end of
    // a song looks the same until the next one starts.
    int waitedLocked() const {
        if (paused_) return 0;
        if (loading_) return static_cast<int>((nowUs() - loadingAtUs_) / 1000);
        if (!decoderClock_ || decodedMs_ > durationMs_ - SONG_END_MS) return 0;
        return std::max(0, clockLocked() - decodedMs_);
    }

    int interpLocked() const {
        int pos = clockLocked();
        if (decoderClock_ && !paused_ && !loading_ && pos > decodedMs_) pos = decodedMs_;
        if (durationMs_ > 0 && pos > durationMs_) pos = durationMs_;
        if (pos < 0) pos = 0;
        return pos;
    }

    std::mutex mutex_;
    std::string name_ = "Not playing";
    std::string issue_;
    std::string uri_;
    std::string album_;
    std::string artist_;
    std::string imageUrl_;
    int durationMs_ = 0;
    int queueIndex_ = -1;
    unsigned starts_ = 0;
    int positionAnchorMs_ = 0;
    uint64_t anchorAtUs_ = 0;
    int decodedMs_ = 0;
    uint64_t jumpAtUs_ = 0;
    uint64_t loadingAtUs_ = 0;
    bool decoderClock_ = false;
    bool paused_ = true;
    bool loading_ = false;
    std::atomic<int> volume_{65535};   // the app always starts at full (main.cpp)
    std::atomic<unsigned> version_{1};
};
