#include "Player.h"
#include <algorithm>
#include "ConfigJSON.h"
#include "Logger.h"

// #include <valgrind/memcheck.h>

namespace {

// The player task may take a track once spirc accepted it.
bool loadReady(SpotifyTrack &track)
{
    return track.loaded;
}

// A preload that gave up. The reason may be over by the time its song is due:
// it is then loaded afresh.
bool broken(SpotifyTrack &track)
{
    return track.failed || (track.audioStream != nullptr && track.audioStream->byteStream->failed());
}

// A preload plays at the end of the current track only with its key and
// stream ready; otherwise the end of file loads the next track the usual way,
// and handleLoad still adopts this preload.
bool preloadReady(SpotifyTrack &track)
{
    return track.loaded && track.keyReady && !broken(track);
}

}  // namespace

Player::Player(std::shared_ptr<MercuryManager> manager, std::shared_ptr<AudioSink> audioSink): bell::Task("player", 10 * 1024, -2, 1)
{
    this->audioSink = audioSink;
    this->manager = manager;
    startTask();
}

Player::~Player()
{
    this->manager->cancelRunLater(this);
}

// Runs `fn` on the cspot thread unless a newer track took over meanwhile.
void Player::post(uint32_t loadId, std::function<void()> fn)
{
    this->manager->runLater(0, [this, loadId, fn]() {
        if (this->slots.latestId() != loadId) return;
        fn();
    }, this);
}

// currentTrackMutex guards currentTrack: the player task deletes it when a
// track ends while the spirc thread pauses, seeks or cancels it. Upstream
// declared the mutex and never took it.
void Player::pause()
{
    currentTrackMutex.lock();
    this->paused = true;
    if (currentTrack != nullptr)
    {
        if (currentTrack->audioStream != nullptr)
        {
            this->currentTrack->audioStream->setPaused(true);
        }
    }
    currentTrackMutex.unlock();
}

void Player::play()
{
    currentTrackMutex.lock();
    this->paused = false;
    if (currentTrack != nullptr)
    {
        if (currentTrack->audioStream != nullptr)
        {
            this->currentTrack->audioStream->setPaused(false);
        }
    }
    currentTrackMutex.unlock();
}

bool Player::isIdle()
{
    currentTrackMutex.lock();
    bool idle = currentTrack == nullptr;
    currentTrackMutex.unlock();
    return idle;
}

void Player::setVolume(uint32_t volume)
{
    this->volume = (volume / (double)MAX_VOLUME) * 255;

    // Calculate and cache log volume value
    auto vol = 255 - this->volume;
    uint32_t value = (log10(255 / ((float)vol + 1)) * 105.54571334);
    if (value >= 254) value = 256;
    logVolume = value << 8; // *256

    // Pass volume event to the sink if volume is sink-handled
    if (!this->audioSink->softwareVolumeControl)
    {
        this->audioSink->volumeChanged(volume);
    }
}

void Player::seekMs(size_t positionMs)
{
    currentTrackMutex.lock();
    if (currentTrack != nullptr)
    {
        if (currentTrack->audioStream != nullptr)
        {
            // Asked for the song before, whose end still plays: spirc has not
            // heard of this one yet, so it starts at its beginning.
            if (currentTrack->loadId == this->unannouncedId) positionMs = 0;
            this->currentTrack->audioStream->seekMs(positionMs);
        }
    }
    currentTrackMutex.unlock();
    // VALGRIND_DO_LEAK_CHECK;
}

void Player::feedPCM(uint8_t *data, size_t len)
{
    // Simple digital volume control alg
    // @TODO actually extract it somewhere
    if (this->audioSink->softwareVolumeControl)
    {
        int16_t* psample;
        int32_t temp;
        psample = (int16_t*)(data);
        size_t half_len = len / 2;
        for (uint32_t i = 0; i < half_len; i++)
        {
            // Offset data for unsigned sinks
            if (this->audioSink->usign)
            {
                temp = ((int32_t)psample[i] + 0x8000) * logVolume;
            }
            else
            {
                temp = ((int32_t)psample[i]) * logVolume;
            }
            psample[i] = (temp >> 16) & 0xFFFF;
        }
    }

    this->audioSink->feedPCMFrames(data, len);
}

// Player task, for each decoded block of `track`.
void Player::onPcm(SpotifyTrack *track, uint8_t *data, size_t len)
{
    track->pcmBytes += len;
    const int asked = track->preloadAsked;
    auto due = [track](uint32_t afterMs) {
        return spotivita::timeToPreload(track->durationMs, track->positionBaseMs, track->pcmBytes, track->preloadSince, afterMs);
    };
    int step = 0;
    if (asked < 2 && due(spotivita::kPreloadAfterMs)) step = 2;
    else if (asked < 1 && due(spotivita::kPrepareAfterMs) && track->audioStream->byteStream->hasAhead(spotivita::kPrepareRanges)) step = 1;
    if (step > 0)
    {
        track->preloadAsked = step;
        post(track->loadId, [this, step]() {
            this->preloadKeys = step == 2;
            if (this->preloadCallback != nullptr) this->preloadCallback();
        });
    }
    // Here rather than at the sink, which still holds the end of the song before.
    const int32_t level = track->audioStream->level;
    if (configMan->levelLoudness && level != spotivita::kFullLevel)
    {
        spotivita::setLevel(reinterpret_cast<int16_t *>(data), len / 2, level);
    }
    feedPCM(data, len);
    if (this->positionDecoded != nullptr && track->loadId != this->unannouncedId)
    {
        this->positionDecoded(spotivita::decodedPositionMs(track->positionBaseMs, track->pcmBytes));
    }
}

// Player task, right before the decoder moves. The block it was pushing when
// spirc flushed the sink may have landed after that flush.
void Player::onSeek(SpotifyTrack *track, uint32_t positionMs)
{
    if (this->flushOutput != nullptr) this->flushOutput();
    // The preload follows the decoder position: start counting again.
    track->positionBaseMs = positionMs;
    track->pcmBytes = 0;
    track->preloadSince = 0;
}

// Points the stream of `track` at this player. Callers hold the slot lock, so
// the player task cannot take the track half wired.
void Player::wire(SpotifyTrack *track)
{
    track->audioStream->pcmCallback = [this, track](uint8_t *frames, size_t len) {
        this->onPcm(track, frames, len);
    };
    track->audioStream->seekCallback = [this, track](uint32_t positionMs) {
        this->onSeek(track, positionMs);
    };
}

// Cspot thread, inside a callback of `track`: hand the failure to spirc on a
// later pass, where it may load another track and delete this one.
void Player::reportFailure(SpotifyTrack *track, const spotivita::TrackFailure &failure)
{
    post(track->loadId, [this, failure]() {
        if (this->trackFailed != nullptr) this->trackFailed(failure);
    });
}

// Plays `track` to its end or until it is cancelled. Returns the preload that
// follows it without a break, or nullptr.
SpotifyTrack *Player::playTrack(SpotifyTrack *track, uint8_t *pcmOut, size_t pcmOutLen)
{
    uint32_t id = track->loadId;
    currentTrackMutex.lock();
    // Taken out of its slot just as spirc loaded a newer track: that load
    // already ran cancelCurrentTrack, so this one must not start.
    bool stale = this->slots.latestId() != id;
    if (!stale)
    {
        currentTrack = track;
        track->audioStream->setPaused(this->paused);
    }
    currentTrackMutex.unlock();
    if (stale)
    {
        delete track;
        return nullptr;
    }

    StreamEnd end = track->audioStream->startPlaybackLoop(pcmOut, pcmOutLen);
    // Cancelled: the block it was pushing may have landed after spirc's flush.
    if (end == StreamEnd::None && this->isRunning && this->flushOutput != nullptr) this->flushOutput();

    // Cleared before any event goes out: spirc reads isIdle() when it handles
    // them, and the end of file leaves the tail of this track in the sink.
    currentTrackMutex.lock();
    currentTrack = nullptr;
    currentTrackMutex.unlock();

    SpotifyTrack *next = nullptr;
    if (end == StreamEnd::Finished && this->isRunning)
    {
        next = this->slots.takeReadyPreload(preloadReady);
        if (next != nullptr)
        {
            // Copied here: the cspot thread may delete `next` before the post.
            std::vector<uint8_t> gid = next->gid;
            TrackInfo info = next->info;
            bool hasInfo = next->hasInfo;
            CSPOT_LOG(info, "Gapless: next track follows without a reload");
            const uint32_t nextId = next->loadId;
            this->unannouncedId = nextId;
            post(nextId, [this, nextId, gid, info, hasInfo]() {
                if (this->trackAdvanced != nullptr) this->trackAdvanced(gid, info, hasInfo);
                uint32_t announced = nextId;
                this->unannouncedId.compare_exchange_strong(announced, 0);
            });
        }
        else
        {
            post(id, [this]() {
                if (this->endOfFileCallback != nullptr) this->endOfFileCallback();
            });
        }
    }
    else if (end == StreamEnd::OpenFailed || end == StreamEnd::DecodeFailed)
    {
        spotivita::TrackFailure failure;
        failure.kind = spotivita::TrackFailureKind::StreamFailed;
        failure.oldIds = track->oldIds && end == StreamEnd::OpenFailed;
        if (failure.oldIds) spotivita::songFiles().forget(track->gid);
        post(id, [this, failure]() {
            if (this->trackFailed != nullptr) this->trackFailed(failure);
        });
    }

    track->loadedTrackCallback = nullptr;
    // Deleted outside the locks: the destructor waits for a Mercury callback
    // on the cspot thread, which may be taking them.
    delete track;
    return next;
}

void Player::runTask()
{
    // The largest Vorbis block of a stereo stream: one read, one push each.
    const size_t pcmOutLen = 2048 * 2 * sizeof(int16_t);
    uint8_t *pcmOut = (uint8_t *) malloc(pcmOutLen);
    std::scoped_lock lock(this->runningMutex);
    this->isRunning = true;
    while (isRunning)
    {
        SpotifyTrack *track = this->slots.takeReadyLoad(loadReady);
        if (track == nullptr)
        {
            wake.twait(1000);
            continue;
        }
        while (track != nullptr)
        {
            track = playTrack(track, pcmOut, pcmOutLen);
        }
    }
    free(pcmOut);
}

void Player::stop() {
    CSPOT_LOG(info, "Trying to stop");
    this->isRunning = false;
    cancelCurrentTrack();
    wake.give();
    std::scoped_lock lock(this->runningMutex);
    delete this->slots.takeLoad();
    delete this->slots.takePreload();
    this->isRunning = false;
    CSPOT_LOG(info, "Track cancelled");
    cancelCurrentTrack();
    CSPOT_LOG(info, "Stopping player");
}

void Player::cancelCurrentTrack()
{
    currentTrackMutex.lock();
    if (currentTrack != nullptr)
    {
        if (currentTrack->audioStream != nullptr)
        {
            currentTrack->audioStream->cancel();
        }
    }
    currentTrackMutex.unlock();
}

void Player::preload(std::shared_ptr<TrackReference> trackReference)
{
    std::lock_guard<std::mutex> guard(loadTrackMutex);
    const std::vector<uint8_t> &gid = trackReference->gid;
    if (gid.empty()) return;
    // Without its key only this thread takes it.
    SpotifyTrack *waiting = nullptr;
    if (this->slots.preloadMatches([&gid, &waiting](SpotifyTrack &t) {
            if (!t.keyReady) waiting = &t;
            return t.gid == gid;
        }))
    {
        if (waiting != nullptr && this->preloadKeys) waiting->askKey();
        return;
    }
    delete this->slots.takePreload();

    CSPOT_LOG(info, "Preloading the next track");
    SpotifyTrack *track = new SpotifyTrack(this->manager, trackReference, 0, false, !this->preloadKeys);
    // Silent until handleLoad adopts it: no track info, no failure on screen.
    track->failureCallback = [this, track](const spotivita::TrackFailure &failure) {
        this->onPreloadFailed(track, failure);
    };
    track->loadedTrackCallback = [this, track]() {
        this->slots.withPreload(track, [this, track]() {
            this->wire(track);
            track->loaded = true;
        });
    };
    delete this->slots.swapPreload(track);
    if (track->keyReady) track->loadedTrackCallback();
}

// Cspot thread, inside a callback of `track`. A failure that may pass leaves the
// song in its place in the queue.
void Player::onPreloadFailed(SpotifyTrack *track, const spotivita::TrackFailure &failure)
{
    const bool refused = failure.kind == spotivita::TrackFailureKind::KeyDenied;
    if (!refused && failure.kind != spotivita::TrackFailureKind::Unavailable) return;
    if (refused) this->denied.push_back({track->gid, track->info, failure});
    this->manager->runLater(0, [this, gid = track->gid]() {
        // Still the song that follows?
        if (!this->slots.preloadMatches([&gid](SpotifyTrack &t) { return t.gid == gid && t.failed; })) return;
        if (this->preloadFailed != nullptr) this->preloadFailed(gid);
    }, this);
}

// The load of a song whose key was denied a moment ago. Asked for once more, it
// is tried again.
bool Player::loadDenied(const std::vector<uint8_t> &gid)
{
    auto known = std::find_if(this->denied.begin(), this->denied.end(), [&gid](const Denied &d) { return d.gid == gid; });
    if (known == this->denied.end()) return false;
    Denied refusal = std::move(*known);
    this->denied.erase(known);
    delete this->slots.cancelLoad();
    if (this->trackChanged != nullptr) this->trackChanged(refusal.info);
    post(this->slots.latestId(), [this, failure = refusal.failure]() {
        if (this->trackFailed != nullptr) this->trackFailed(failure);
    });
    return true;
}

void Player::dropLoad()
{
    delete this->slots.cancelLoad();
}

void Player::dropPreload()
{
    this->denied.clear();
    delete this->slots.takePreload();
    currentTrackMutex.lock();
    if (currentTrack != nullptr)
    {
        currentTrack->preloadSince = currentTrack->pcmBytes.load();
        currentTrack->preloadAsked = 0;
    }
    currentTrackMutex.unlock();
}

void Player::handleLoad(std::shared_ptr<TrackReference> trackReference, std::function<void()>& trackLoadedCallback, uint32_t position_ms, bool isPaused)
{
    std::lock_guard<std::mutex> guard(loadTrackMutex);

    const std::vector<uint8_t> &gid = trackReference->gid;
    if (loadDenied(gid)) return;

    // A preload of this very track, asked from its start, has a head start.
    // Any other preload belongs to a queue position spirc just left.
    SpotifyTrack *adopted = nullptr;
    if (position_ms == 0 && !gid.empty())
    {
        adopted = this->slots.takePreloadIf([&gid](SpotifyTrack &t) { return t.gid == gid && !broken(t); });
    }
    if (SpotifyTrack *left = this->slots.takePreload())
    {
        if (left->oldIds && broken(*left)) spotivita::songFiles().forget(left->gid);
        delete left;
    }

    SpotifyTrack *track = adopted;
    if (track == nullptr)
    {
        track = new SpotifyTrack(this->manager, trackReference, position_ms, isPaused);
    }
    else
    {
        CSPOT_LOG(info, "Loading from the preload");
        track->loaded = false;   // spirc accepts it again below
    }

    track->loadedTrackCallback = [this, trackLoadedCallback, track]() {
        // Not replaced while its key was on the way?
        if (!this->slots.withLoad(track, []() {})) return;
        trackLoadedCallback();
        // Once loaded is visible the decoder may already own this track.
        // Cancel the previous one before publishing its replacement.
        cancelCurrentTrack();
        this->slots.withLoad(track, [this, track]() {
            this->wire(track);
            track->loaded = true;
        });
        wake.give();
    };
    track->failureCallback = [this, track](const spotivita::TrackFailure &failure) {
        this->reportFailure(track, failure);
    };

    // The track being replaced is deleted outside the slot lock: its
    // destructor waits for its Mercury callback, which takes that lock in
    // loadedTrackCallback. Skipping fast used to delete it under the callback
    // (use after free in the audio key callback).
    delete this->slots.swapLoad(track);

    // Known already for a preload, or a song whose file was: see songFiles().
    if (track->hasInfo)
    {
        TrackInfo info = track->info;
        if (this->trackChanged != nullptr) this->trackChanged(info);
    }
    else
    {
        track->trackInfoReceived = this->trackChanged;
    }
    if (track->keyReady) track->loadedTrackCallback();
    else track->askKey();
}
