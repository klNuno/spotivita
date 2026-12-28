// Spotivita: playback rules shared by SpotifyTrack, Player and SpircController.
// Plain C++ with no cspot types, so tests/playback can run them on a PC.
#ifndef SPOTIVITA_PLAYER_SUPPORT_H
#define SPOTIVITA_PLAYER_SUPPORT_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace spotivita {

// ---- Loudness ---------------------------------------------------------------

// The gain and the peak of the song, two floats, start here in its file.
constexpr size_t kLoudnessOffset = 144;
constexpr size_t kLoudnessBytes = 8;
// kFullLevel leaves the samples as they are.
constexpr int32_t kFullLevel = 1 << 15;

// What to multiply the samples by. Never more than kFullLevel: a quiet song
// made louder would clip, or need a limiter.
inline int32_t songLevel(const uint8_t (&bytes)[kLoudnessBytes]) {
    float gain, peak;   // little endian, as the console and the PC are
    memcpy(&gain, bytes, sizeof(gain));
    memcpy(&peak, bytes + sizeof(gain), sizeof(peak));
    if (!std::isfinite(gain) || std::fabs(gain) > 40 || !std::isfinite(peak) || peak <= 0) return kFullLevel;
    const float factor = std::min({std::pow(10.0f, gain / 20), 1 / peak, 1.0f});
    return static_cast<int32_t>(std::lround(factor * kFullLevel));
}

inline void setLevel(int16_t *samples, size_t count, int32_t level) {
    for (size_t i = 0; i < count; i++) samples[i] = static_cast<int16_t>((samples[i] * level) >> 15);
}

// ---- Audio key refusals ----------------------------------------------------

// Error code given to a key request that got no answer in time.
constexpr uint16_t kKeyTimeoutCode = 0xFFFF;
// Refused for good, to this song or to the whole account: asked again, Spotify
// says the same. Code 2 is about too many requests. Both from users' reports.
constexpr uint16_t kKeyRefusedCode = 1;
constexpr uint16_t kKeyThrottledCode = 2;

enum class TrackFailureKind {
    KeyRetrying,   // a key request failed, another one is scheduled
    KeyRefused,    // every key request failed: the track gives up
    KeyDenied,     // kKeyRefusedCode twice: no key for this track
    Unavailable,   // no playable file (country restriction, no Vorbis file)
    StreamFailed,  // the stream could not be opened or kept failing to decode
};

struct TrackFailure {
    TrackFailureKind kind = TrackFailureKind::StreamFailed;
    uint16_t code = 0;        // access point key error code, kKeyTimeoutCode for a timeout
    int attempt = 0;          // key requests sent so far
    uint32_t retryInMs = 0;   // KeyRetrying: delay before the next request
    bool oldIds = false;      // StreamFailed: of a file known from before, which is now forgotten
};

// Delay before the next audio key request after `failures` failed requests in
// a row, 0 once the track gives up. After a burst of key requests the access
// point answers error 2 for about 30 s: five retries spread
// over 42 s outlast that window while sending only six requests in all.
inline uint32_t keyRetryDelayMs(int failures) {
    static const uint32_t delays[] = {1000, 3000, 8000, 15000, 15000};
    const int count = static_cast<int>(sizeof(delays) / sizeof(delays[0]));
    if (failures < 1 || failures > count) return 0;
    return delays[failures - 1];
}

// kKeyThrottledCode is about the account: the next song would be refused too.
// None asks until the rest is over, longer after each refusal in a row,
// whichever song it was for.
class KeyRest {
 public:
    void refused(uint64_t nowMs) {
        const uint32_t next = keyRetryDelayMs(inARow_ + 1);
        if (next > 0) inARow_++;
        untilMs_ = nowMs + (next > 0 ? next : keyRetryDelayMs(inARow_));
    }
    void given() {
        inARow_ = 0;
        untilMs_ = 0;
    }
    uint32_t leftMs(uint64_t nowMs) const { return untilMs_ > nowMs ? static_cast<uint32_t>(untilMs_ - nowMs) : 0; }

 private:
    int inARow_ = 0;
    uint64_t untilMs_ = 0;
};

// ---- Gapless playback ------------------------------------------------------

// A playlist can be larger than one cspot queue. Only a middle window
// always continues. Repeating the last one goes back to the first window.
enum class QueueWindow { Whole, More, Last };

inline bool continueInApp(QueueWindow window, bool repeatQueue) {
    return window == QueueWindow::More || (window == QueueWindow::Last && repeatQueue);
}

// Status of an answer that a server gives while it is overloaded or broken: the
// same question may bring the song a moment later.
constexpr bool statusMayPass(int status) {
    return status == 429 || (status >= 500 && status < 600);
}

constexpr uint32_t kPcmBytesPerSecond = 44100 * 2 * 2;   // s16 stereo at 44.1 kHz

// The next song starts loading once this one has played for a while: it is then
// ready when the user skips, and has minutes to arrive when they do not. Quick
// skips ask no key for songs never played: Spotify counts those. What it is and
// the start of its file come sooner, once kPrepareRanges of this song wait for
// the decoder (10 s at 320 kb/s). Near the end it does not wait.
constexpr uint32_t kPrepareAfterMs = 2000;
constexpr uint32_t kPrepareRanges = 3;
constexpr uint32_t kPreloadAfterMs = 10000;
constexpr uint32_t kPreloadLeadMs = 30000;

// Position the decoder reached: where it started (load or seek) plus the PCM
// it produced since.
inline uint32_t decodedPositionMs(uint32_t baseMs, uint64_t pcmBytes) {
    return baseMs + static_cast<uint32_t>(pcmBytes * 1000 / kPcmBytesPerSecond);
}

// `sinceBytes`: the PCM count when the song started or the queue last changed.
// An unknown duration (0) never preloads: the end of the track then loads the
// next one the old way.
inline bool timeToPreload(uint32_t durationMs, uint32_t baseMs, uint64_t pcmBytes, uint64_t sinceBytes,
                          uint32_t afterMs = kPreloadAfterMs) {
    if (durationMs == 0) return false;
    if (pcmBytes >= sinceBytes + uint64_t{afterMs} * kPcmBytesPerSecond / 1000) return true;
    return static_cast<uint64_t>(decodedPositionMs(baseMs, pcmBytes)) + kPreloadLeadMs >= durationMs;
}

// Queue index that plays when the track at `index` ends by itself, following
// PlayerState::nextTrack and SpircController's end of file: repeat-one stays,
// the end wraps only with repeat-all, and a queue the app continues has no
// known next track (the app sends the next window after queueEnded). -1: none.
inline int upcomingIndex(uint32_t index, uint32_t count, bool repeatOne, bool repeatQueue,
                         bool queueContinues) {
    if (count == 0 || index >= count) return -1;
    if (repeatOne) return static_cast<int>(index);
    if (index + 1 < count) return static_cast<int>(index + 1);
    if (queueContinues) return -1;
    if (repeatQueue) return 0;
    return -1;
}

// A seek has nothing to move once the decoder is done with the song, up to
// 1.5 s before its end is heard, or once the queue is over: load it again.
inline bool seekReloads(bool queueOver, bool playing, bool loading, bool playerIdle, uint32_t queueCount) {
    return queueCount > 0 && (queueOver || (playing && !loading && playerIdle));
}

// ---- Failure policy --------------------------------------------------------

// Unplayable tracks in a row before playback stops instead of skipping again.
constexpr int kMaxConsecutiveFailures = 3;

// After `consecutive` failed tracks in a row (this one included) in a queue of
// `queueCount`: stop instead of moving on. A queue shorter than the limit stops
// once each of its tracks failed, so repeat-all never cycles through failures.
inline bool stopAfterFailures(int consecutive, uint32_t queueCount) {
    int limit = kMaxConsecutiveFailures;
    if (queueCount > 0 && queueCount < static_cast<uint32_t>(limit)) {
        limit = static_cast<int>(queueCount);
    }
    return consecutive >= limit;
}

// ---- What the app shows ----------------------------------------------------

struct PlaybackIssue {
    enum class Kind {
        None,             // the last issue is over: a track started
        KeyRetrying,      // Spotify refused the key, another request is scheduled
        KeyRefused,       // every key request failed: stopped on this track
        KeyDenied,        // no key for this track: skipped
        AccountDenied,    // nor for the ones before it: stopped
        Unavailable,      // this track has no playable file: skipped
        StreamFailed,     // this track could not be decoded: skipped
        TooManyFailures,  // several tracks in a row failed: stopped
        SignedOut,        // the login is refused: nothing more can load
    };
    Kind kind = Kind::None;
    uint16_t code = 0;        // key error code, kKeyTimeoutCode for a timeout
    int attempt = 0;          // key requests sent for this track
    uint32_t retryInMs = 0;   // KeyRetrying
    bool stopped = false;     // playback stopped and paused; play tries the track again
    bool skipping = false;    // the queue moves on by itself
    std::string message;      // English, ready to show; empty for None
};

inline std::string issueMessage(const PlaybackIssue &issue) {
    std::string code = issue.code == kKeyTimeoutCode ? std::string("no answer")
                                                     : "code " + std::to_string(issue.code);
    switch (issue.kind) {
    case PlaybackIssue::Kind::None:
        return "";
    case PlaybackIssue::Kind::KeyRetrying:
        return "Spotify refused the audio key (" + code + "). Retrying in " +
               std::to_string((issue.retryInMs + 999) / 1000) + " s.";
    case PlaybackIssue::Kind::KeyRefused:
        return "Spotify refused the audio key (" + code + "). Press play to try again.";
    case PlaybackIssue::Kind::KeyDenied:
        return issue.skipping ? "Spotify refused the key of this song. Skipping it."
                              : "Spotify refused the key of this song.";
    case PlaybackIssue::Kind::AccountDenied:
        return "Spotify refuses audio keys to this account. Playback stopped.";
    case PlaybackIssue::Kind::Unavailable:
        return issue.skipping ? "This song is not available. Skipping it."
                              : "This song is not available.";
    case PlaybackIssue::Kind::StreamFailed:
        return issue.skipping ? "This song could not be played. Skipping it."
                              : "This song could not be played.";
    case PlaybackIssue::Kind::TooManyFailures:
        return "Several songs in a row could not be played. Playback stopped.";
    case PlaybackIssue::Kind::SignedOut:
        return "Spotify refused to sign in again. Close Spotivita, then open it to sign in.";
    }
    return "";
}

inline PlaybackIssue makeIssue(PlaybackIssue::Kind kind, const TrackFailure &failure) {
    PlaybackIssue issue;
    issue.kind = kind;
    issue.code = failure.code;
    issue.attempt = failure.attempt;
    issue.retryInMs = failure.retryInMs;
    issue.stopped = kind == PlaybackIssue::Kind::KeyRefused ||
                    kind == PlaybackIssue::Kind::AccountDenied ||
                    kind == PlaybackIssue::Kind::TooManyFailures;
    issue.skipping = kind == PlaybackIssue::Kind::KeyDenied ||
                     kind == PlaybackIssue::Kind::Unavailable ||
                     kind == PlaybackIssue::Kind::StreamFailed;
    issue.message = issueMessage(issue);
    return issue;
}

// The same issue once nothing is left to skip to: playback stopped on it.
inline PlaybackIssue stoppedIssue(PlaybackIssue issue) {
    issue.skipping = false;
    issue.stopped = true;
    issue.message = issueMessage(issue);
    return issue;
}

// ---- Player track slots ----------------------------------------------------

// The two tracks the player holds besides the one it decodes: `load`, asked by
// spirc (a skip, a new queue, the end of a track without a preload), and
// `preload`, the next track of the queue loaded ahead for gapless playback.
// Every call takes the slot lock; tracks taken out are the caller's to delete,
// outside this lock (a SpotifyTrack destructor waits for its callbacks on the
// cspot thread, and those take this lock).
//
// Each track that becomes the playing or loading one gets a new id; latestId()
// names the newest. Events posted from the player thread carry the id of their
// track and are dropped once a newer track took over.
template <typename Track>
class TrackSlots {
 public:
    // Installs `track` as the load and returns the one it replaces.
    Track *swapLoad(Track *track) {
        std::lock_guard<std::mutex> guard(mutex_);
        Track *old = load_;
        load_ = track;
        if (track != nullptr) track->loadId = ++lastId_;
        return old;
    }

    Track *swapPreload(Track *track) {
        std::lock_guard<std::mutex> guard(mutex_);
        Track *old = preload_;
        preload_ = track;
        return old;
    }

    // Forgets the load, and the events that the tracks so far still post.
    Track *cancelLoad() {
        std::lock_guard<std::mutex> guard(mutex_);
        Track *old = load_;
        load_ = nullptr;
        ++lastId_;
        return old;
    }

    Track *takeLoad() { return swapLoad(nullptr); }
    Track *takePreload() { return swapPreload(nullptr); }

    // Takes the preload when `match(preload)` holds.
    template <typename Match>
    Track *takePreloadIf(Match match) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (preload_ == nullptr || !match(*preload_)) return nullptr;
        Track *taken = preload_;
        preload_ = nullptr;
        return taken;
    }

    template <typename Match>
    bool preloadMatches(Match match) {
        std::lock_guard<std::mutex> guard(mutex_);
        return preload_ != nullptr && match(*preload_);
    }

    // Runs `fn` under the lock when `track` is still the load (or preload), so
    // the player task cannot take it half wired.
    template <typename Fn>
    bool withLoad(const Track *track, Fn fn) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (track == nullptr || load_ != track) return false;
        fn();
        return true;
    }

    template <typename Fn>
    bool withPreload(const Track *track, Fn fn) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (track == nullptr || preload_ != track) return false;
        fn();
        return true;
    }

    // Player task: the load once `ready(load)` holds.
    template <typename Ready>
    Track *takeReadyLoad(Ready ready) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (load_ == nullptr || !ready(*load_)) return nullptr;
        Track *taken = load_;
        load_ = nullptr;
        return taken;
    }

    // Player task, at the natural end of a track: the preload once ready and
    // only when no load waits (a load always wins). It gets a new id.
    template <typename Ready>
    Track *takeReadyPreload(Ready ready) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (load_ != nullptr || preload_ == nullptr || !ready(*preload_)) return nullptr;
        Track *taken = preload_;
        preload_ = nullptr;
        taken->loadId = ++lastId_;
        return taken;
    }

    bool hasLoad() {
        std::lock_guard<std::mutex> guard(mutex_);
        return load_ != nullptr;
    }

    uint32_t latestId() {
        std::lock_guard<std::mutex> guard(mutex_);
        return lastId_;
    }

 private:
    std::mutex mutex_;
    Track *load_ = nullptr;
    Track *preload_ = nullptr;
    uint32_t lastId_ = 0;
};

}  // namespace spotivita

#endif
