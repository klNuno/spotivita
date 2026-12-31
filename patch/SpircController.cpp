#include "SpircController.h"
#include "ConfigJSON.h"
#include "Logger.h"
#include "SongFiles.h"
#include "SpotifyTrack.h"
#include <algorithm>
#include <cstring>

// The account is told the whole queue, about 10 KB for a hundred songs.
#define TELL_EVERY_MS 250
// The same while the network takes nothing.
#define TELL_AGAIN_MS 50
// A song that is still silent after this can be asked for again.
#define LOAD_PATIENCE_MS 15000
// Next and previous pressed again within this time move on without loading.
#define SKIP_AGAIN_MS 300

SpircController::SpircController(std::shared_ptr<MercuryManager> manager,
                                 std::string username,
                                 std::shared_ptr<AudioSink> audioSink) {

    this->manager = manager;
    this->player = std::make_unique<Player>(manager, audioSink);
    this->state = std::make_unique<PlayerState>(manager->timeProvider);
    this->username = username;

    // The player posts these to the cspot thread, like frames and app commands.
    player->endOfFileCallback = [this]() {
        consecutiveFailures = 0;   // that track played to its end
        if (!advanceQueue(isPaused())) endQueue();
    };
    player->preloadCallback = [this]() { preloadUpcoming(); };
    player->preloadFailed = [this](const std::vector<uint8_t> &gid) {
        unplayable.push_back(gid);
        preloadUpcoming();
    };
    player->trackAdvanced = [this](const std::vector<uint8_t> &gid, const TrackInfo &info, bool hasInfo) {
        onGaplessAdvance(gid, info, hasInfo);
    };
    player->trackFailed = [this](const spotivita::TrackFailure &failure) { onTrackFailed(failure); };

    player->flushOutput = [this]() { flushAudio(); };
    player->positionDecoded = [this](uint32_t positionMs) {
        if (!loading) starting = false;   // else the end of the song before
        if (!inTransition) positionDecoded(positionMs);
    };

    player->setVolume(configMan->volume);
    subscribe();
}

SpircController::~SpircController() {
    cancelTransition();
    releaseSkip();
    manager->cancelRunLater(&untold);
    manager->cancelRunLater(this);
}

// Moves to the track after the current one, as at the end of a track. False
// when the queue is over and nothing loads.
bool SpircController::advanceQueue(bool paused) {
    passUnplayable();
    if (state->nextTrack()) {
        loadSkipped(paused);
    } else if (spotivita::continueInApp(window, repeatQueue)) {
        asksForMore = true;
        queueEnded();   // the app sends the next part of a long list
    } else if (repeatQueue) {
        loadSkipped(paused);
    } else {
        return false;
    }
    return true;
}

// The last track ended. PlayerState is back on the first one, paused: play
// starts the queue again. The screen follows once the sink drained.
void SpircController::endQueue() {
    reloadOnPlay = queueOver = true;
    loadPositionMs = 0;
    finishAudio();
    manager->runLater(outputLatencyMs ? outputLatencyMs() : 0, [this]() {
        if (!queueOver) return;
        sendEvent(CSpotEventType::PLAY_PAUSE, true);
        queueFinished();
    }, this);
    notify();
}

// The user took out what was left of the list.
void SpircController::endOfList() {
    if (!asksForMore) return;
    asksForMore = false;
    if (loading.exchange(false)) sendEvent(CSpotEventType::PLAYBACK_START, 0);
    endQueue();
}

// The index that plays after the current one, -1 for none. Past the unplayable
// songs, unless they are so many in a row that the usual way has to stop on them.
int SpircController::upcoming() const {
    const State &s = state->innerFrame.state;
    int next = s.playing_track_index;
    for (int passed = 0; passed < spotivita::kMaxConsecutiveFailures; passed++) {
        next = spotivita::upcomingIndex(next, s.track_count, s.repeat, repeatQueue,
                                        spotivita::continueInApp(window, repeatQueue));
        if (next < 0 || s.track == NULL) return -1;
        const std::vector<uint8_t> gid = TrackReference(&s.track[next]).gid;
        if (std::find(unplayable.begin(), unplayable.end(), gid) == unplayable.end()) return next;
    }
    return -1;
}

// PlayerState::nextTrack() then lands on the song that was prepared.
void SpircController::passUnplayable() {
    State &s = state->innerFrame.state;
    const int next = unplayable.empty() || s.repeat ? -1 : upcoming();
    if (next >= 0) s.playing_track_index = next > 0 ? next - 1 : s.track_count - 1;
}

void SpircController::dropPrepared() {
    unplayable.clear();
    player->dropPreload();
}

// Load the song that follows the playing one, so it starts at once on a skip and
// without a break at the end. Nothing when the app sends the next part of its list (its
// first track loads the usual way) or while a load or a failure stop is on.
void SpircController::preloadUpcoming() {
    if (loading || reloadOnPlay || signedOut) return;
    const int next = upcoming();
    if (next < 0) return;
    player->preload(std::make_shared<TrackReference>(&state->innerFrame.state.track[next]));
}

// The preload took over at the end of the last track: the queue moves on as
// in advanceQueue, without a load. The sink still plays the end of the last
// track, so the screen and the position follow once that drained.
void SpircController::onGaplessAdvance(const std::vector<uint8_t> &gid, const TrackInfo &info, bool hasInfo) {
    consecutiveFailures = 0;
    bool wasPaused = state->innerFrame.state.status == PlayStatus_kPlayStatusPause;
    passUnplayable();
    bool wrapped = !state->nextTrack();
    if ((wrapped && !repeatQueue) || state->getCurrentTrack()->gid != gid) {
        // The queue changed without dropping the preload: play what it says.
        CSPOT_LOG(error, "Gapless track does not match the queue, loading it again");
        skipTo();
        if (wrapped && !repeatQueue) {
            endQueue();
        } else {
            loadTrack(0, wasPaused);
            notify();
        }
        return;
    }
    state->setPlaybackState(wasPaused ? PlaybackState::Paused : PlaybackState::Playing);
    state->updatePositionMs(0);
    loadPositionMs = 0;
    clearIssue();

    cancelTransition();
    pendingStart = PendingStart{info, hasInfo, outputLatencyMs ? outputLatencyMs() : 0};
    inTransition = true;
    pauseTransition(wasPaused);
}

void SpircController::cancelTransition() {
    if (!pendingStart) return;
    manager->cancelRunLater(&pendingStart);
    pendingStart.reset();
    inTransition = false;
}

// Only time spent draining the previous track counts towards the change.
void SpircController::pauseTransition(bool paused) {
    if (!pendingStart) return;
    auto &start = *pendingStart;
    uint64_t now = MercuryManager::monotonicMs();
    if (paused) {
        if (start.dueMs) {
            manager->cancelRunLater(&pendingStart);
            start.remainingMs = start.dueMs > now ? start.dueMs - now : 0;
            start.dueMs = 0;
        }
        return;
    }
    if (start.dueMs) return;
    auto publish = [this]() {
        state->updatePositionMs(0);
        if (pendingStart->hasInfo) sendEvent(CSpotEventType::TRACK_INFO, pendingStart->info);
        pendingStart.reset();
        sendEvent(CSpotEventType::PLAYBACK_START);
        inTransition = false;
        notify();
    };
    if (start.remainingMs == 0) {
        publish();
    } else {
        start.dueMs = now + start.remainingMs;
        manager->runLater(start.remainingMs, publish, &pendingStart);
    }
}

void SpircController::showIssue(const spotivita::PlaybackIssue &issue) {
    issueShown = issue.kind != spotivita::PlaybackIssue::Kind::None;
    if (playbackIssue != nullptr) playbackIssue(issue);
}

void SpircController::clearIssue() {
    if (!issueShown || signedOut) return;
    showIssue(spotivita::PlaybackIssue());
}

// Playback stops paused on the current track; play loads it again.
void SpircController::stopOnFailure(const spotivita::PlaybackIssue &issue) {
    const bool played = !isPaused();
    loading = false;
    reloadOnPlay = true;
    player->pause();
    state->setPlaybackState(PlaybackState::Paused);
    sendEvent(CSpotEventType::PLAY_PAUSE, true);
    notify();
    showIssue(issue);
    if (played) queueFinished();
}

void SpircController::onTrackFailed(const spotivita::TrackFailure &failure) {
    using Kind = spotivita::PlaybackIssue::Kind;
    switch (failure.kind) {
    case spotivita::TrackFailureKind::KeyRetrying:
        if (loading) showIssue(spotivita::makeIssue(Kind::KeyRetrying, failure));
        return;
    case spotivita::TrackFailureKind::KeyRefused:
        // Every request failed for this track: more skips would only ask
        // more keys while the access point throttles them.
        stopOnFailure(spotivita::makeIssue(Kind::KeyRefused, failure));
        return;
    case spotivita::TrackFailureKind::KeyDenied:
    case spotivita::TrackFailureKind::Unavailable:
    case spotivita::TrackFailureKind::StreamFailed:
        if (!failure.oldIds) break;
        // Its file has another id by now: from the start of its load.
        loadTrack(loadPositionMs, isPaused());
        notify();
        return;
    }

    if (signedOut) {
        stopOnFailure(spotivita::stoppedIssue(spotivita::makeIssue(Kind::SignedOut, {})));
        return;
    }
    const bool denied = failure.kind == spotivita::TrackFailureKind::KeyDenied;
    Kind kind = denied ? Kind::KeyDenied
                : failure.kind == spotivita::TrackFailureKind::Unavailable ? Kind::Unavailable
                                                                          : Kind::StreamFailed;
    keysDenied = denied && (consecutiveFailures == 0 || keysDenied);
    consecutiveFailures++;
    spotivita::PlaybackIssue issue = spotivita::makeIssue(kind, failure);
    if (spotivita::stopAfterFailures(consecutiveFailures, state->innerFrame.state.track_count)) {
        if (keysDenied && consecutiveFailures < spotivita::kMaxConsecutiveFailures) {
            stopOnFailure(spotivita::stoppedIssue(issue));   // too few songs to blame the account
        } else {
            stopOnFailure(spotivita::makeIssue(keysDenied ? Kind::AccountDenied : Kind::TooManyFailures, failure));
        }
        return;
    }
    showIssue(issue);
    // nextTrack() wraps to zero even without repeat. Keep the failed
    // track selected when there is no successor, so play retries it. The same
    // during a pause: the next song would start by itself.
    const auto &s = state->innerFrame.state;
    bool last = !s.repeat && !repeatQueue && window != spotivita::QueueWindow::More &&
                s.playing_track_index + 1 >= s.track_count;
    if (isPaused() || last || !advanceQueue()) {
        stopOnFailure(spotivita::stoppedIssue(issue));
        return;
    }
    notify();
}

void SpircController::subscribe() {
    mercuryCallback responseLambda = [=](std::unique_ptr<MercuryResponse> res) {
        // this->trackInformationCallback(std::move(res));
        sendCmd(MessageType_kMessageTypeHello);
        CSPOT_LOG(debug, "Sent kMessageTypeHello!");
    };
    mercuryCallback subLambda = [=](std::unique_ptr<MercuryResponse> res) {
        if (!res->parts.empty()) this->handleFrame(res->parts[0]);
    };

    manager->execute(MercuryType::SUB,
                     "hm://remote/user/" + this->username + "/", responseLambda,
                     subLambda);
}

void SpircController::setPause(bool isPaused, bool notifyPlayer) {
    // Playing nothing would only silence the device that plays.
    if (state->innerFrame.state.track_count == 0) return;
    if (!isPaused && reloadOnPlay) {
        CSPOT_LOG(info, "Play after a stop, loading the track again");
        consecutiveFailures = 0;
        if (!state->isActive()) state->setActive(true);
        loadTrack(loadPositionMs, false);
        notify();
        return;
    }
    if (loading) pausedWhileLoading = isPaused;
    // Playing again after yieldPlayback: claim the active slot back, so Spotify
    // stops the device that took it.
    if (!isPaused && !state->isActive()) state->setActive(true);
    sendEvent(CSpotEventType::PLAY_PAUSE, isPaused);
    pauseTransition(isPaused);
    if (isPaused) {
        CSPOT_LOG(debug, "External pause command");
        if (notifyPlayer) player->pause();
        state->setPlaybackState(PlaybackState::Paused);
    } else {
        CSPOT_LOG(debug, "External play command");
        if (notifyPlayer) player->play();
        state->setPlaybackState(PlaybackState::Playing);
    }
    notify();
}

void SpircController::disconnect(void) {
    skipTo();
    dropPrepared();
    state->setActive(false);
    // Now: no pass of this thread follows it.
    manager->cancelRunLater(&untold);
    sendCmd(MessageType_kMessageTypeNotify);
    // Send the event at the end at it might be a last gasp
    sendEvent(CSpotEventType::DISC);
}

void SpircController::yieldPlayback() {
    state->setActive(false);
    setPause(true);
}

bool SpircController::isPaused() const {
    return loading ? pausedWhileLoading.load() : state->innerFrame.state.status == PlayStatus_kPlayStatusPause;
}

void SpircController::playToggle() {
    setPause(!isPaused());
}

void SpircController::adjustVolume(int by) {
    if (state->innerFrame.device_state.has_volume) {
        int volume = state->innerFrame.device_state.volume + by;
        if (volume < 0) volume = 0;
        else if (volume > MAX_VOLUME) volume = MAX_VOLUME;
        setVolume(volume);
    }
}

void SpircController::setVolume(int volume) {
    setRemoteVolume(volume);
    player->setVolume(volume);
    configMan->save();
}

void SpircController::setRemoteVolume(int volume) {
    state->setVolume(volume);
    notify();
}

// A skip asked by a user (here or on another device): stop the current track and
// its buffered audio now instead of letting them play while the next one loads.
// The end of a track takes endOfFileCallback instead and stays gapless.
void SpircController::skipTo() {
    cancelTransition();
    releaseSkip();
    starting = false;
    // Nothing decodes between a natural end and the next load: the sink then
    // holds the end of the last track, which plays out (the app's next part
    // of a long list starts this way).
    bool playing = !player->isIdle();
    player->cancelCurrentTrack();
    if (playing) flushAudio();
}

// Pressed again, a song that takes a few seconds to come started over each time,
// from its first request.
bool SpircController::aboutToPlay(const pb_bytes_array_t *gid) const {
    const State &queue = state->innerFrame.state;
    if (!starting || reloadOnPlay || issueShown || loadPositionMs != 0) return false;
    if (MercuryManager::monotonicMs() - loadedAtMs > LOAD_PATIENCE_MS) return false;
    if (gid == NULL || queue.playing_track_index >= queue.track_count) return false;
    const pb_bytes_array_t *own = queue.track[queue.playing_track_index].gid;
    return own != NULL && own->size == gid->size && memcmp(own->bytes, gid->bytes, gid->size) == 0;
}

// Next and previous count from the song on screen. False without a queue.
bool SpircController::leaveSong() {
    State &queue = state->innerFrame.state;
    if (queue.track_count == 0) return false;
    if (queueOver) queue.playing_track_index = queue.track_count - 1;
    consecutiveFailures = 0;
    player->dropLoad();
    skipTo();
    const uint64_t now = MercuryManager::monotonicMs();
    skipping = skippedAtMs != 0 && now - skippedAtMs < SKIP_AGAIN_MS;
    skippedAtMs = now;
    return true;
}

void SpircController::nextSong() {
    if (!leaveSong()) return;
    const bool moved = advanceQueue();
    skipping = false;
    if (moved) {
        notify();
    } else {
        sendEvent(CSpotEventType::PLAY_PAUSE, true);
        if (loading.exchange(false)) sendEvent(CSpotEventType::PLAYBACK_START, 0);
        endQueue();
    }
}

void SpircController::prevSong() {
    const State &queue = state->innerFrame.state;
    // Nothing comes before the first song.
    if (queue.track_count != 0 && queue.playing_track_index == 0 && !queue.repeat && aboutToPlay(queue.track[0].gid)) {
        if (isPaused()) setPause(false);
        return;
    }
    if (!leaveSong()) return;
    state->prevTrack();
    loadSkipped(false);
    skipping = false;
    notify();
}

// The queue in remoteFrame replaces this one. updateTracks alone lost the names
// of the old songs, and kept the song of a slot whose new entry is an episode.
void SpircController::replaceQueue() {
    State &queue = state->innerFrame.state;
    unplayable.clear();
    addedFrom = addedEnd = 0;
    player->forgetRefusals();
    for (pb_size_t i = 0; i < queue.track_count; i++) {
        TrackRef &song = queue.track[i];
        free(song.gid);
        free(song.uri);
        free(song.context);
        song.gid = NULL;
        song.uri = song.context = NULL;
    }
    state->updateTracks();
}

// The same, sent by another device. False when it holds no song.
bool SpircController::takeRemoteQueue() {
    State &remote = state->remoteFrame.state;
    if (remote.track_count == 0) return false;
    // updateTracks copies the name of the list, which some have not.
    if (remote.context_uri == NULL) remote.context_uri = strdup("");
    if (remote.playing_track_index >= remote.track_count) remote.playing_track_index = 0;
    externalQueue();
    window = spotivita::QueueWindow::Whole;   // not the app's long list
    if (state->innerFrame.state.track_count == 0) reloadOnPlay = true;   // nothing is loaded yet
    replaceQueue();
    return true;
}

void SpircController::handleFrame(std::vector<uint8_t> &data) {
    pb_release(Frame_fields, &state->remoteFrame);
    pbDecode(state->remoteFrame, Frame_fields, data);

    // Every spirc device of the account gets every frame: a phone that loads
    // a song on the PC sends it to all of them. Upstream cspot ran them all,
    // so the Vita played what was meant for the PC and took it over. Like
    // librespot, act only on frames from another device that name this one
    // or nobody.
    const char *self = state->innerFrame.ident != NULL ? state->innerFrame.ident : "";
    const char *from = state->remoteFrame.ident != NULL ? state->remoteFrame.ident : "";
    std::string to;
    bool forUs = state->remoteFrame.recipient_count == 0;
    for (pb_size_t i = 0; i < state->remoteFrame.recipient_count; i++) {
        const char *r = state->remoteFrame.recipient[i];
        if (r == NULL) continue;
        if (!to.empty()) to += ",";
        to += std::string(r).substr(0, 8);
        if (strcmp(r, self) == 0) forUs = true;
    }
    bool mine = strcmp(from, self) == 0;
    CSPOT_LOG(info, "spirc frame %d from %.8s to [%s] active=%d%s", (int) state->remoteFrame.typ, from,
              to.c_str(), (int) state->remoteFrame.device_state.is_active,
              mine || !forUs ? ", ignored" : "");
    if (mine || !forUs) return;

    switch (state->remoteFrame.typ) {
    case MessageType_kMessageTypeNotify: {
        CSPOT_LOG(debug, "Notify frame");
        // Another player took control. Upstream dropped the track here: play
        // then gave the slot back to a player with nothing to play.
        if (state->isActive() &&
            state->remoteFrame.device_state.is_active) {
            yieldPlayback();
        }
        break;
    }
    case MessageType_kMessageTypeSeek: {
        CSPOT_LOG(debug, "Seek command");
        seek(state->remoteFrame.position);
        break;
    }
    case MessageType_kMessageTypeVolume:
        sendEvent(CSpotEventType::VOLUME, (int) state->remoteFrame.volume);
        setVolume(state->remoteFrame.volume);
        break;
    case MessageType_kMessageTypePause:
        setPause(true);
        break;
    case MessageType_kMessageTypePlay:
        setPause(false);
        break;
    case MessageType_kMessageTypeNext:
        sendEvent(CSpotEventType::NEXT);
        nextSong();
        break;
    case MessageType_kMessageTypePrev:
        sendEvent(CSpotEventType::PREV);
        prevSong();
        break;
    case MessageType_kMessageTypeLoad: {
        CSPOT_LOG(debug, "Load frame!");
        if (!takeRemoteQueue()) break;

        state->setActive(true);
        consecutiveFailures = 0;
        skipTo();

        // bool isPaused = (state->remoteFrame.state->status.value() ==
        // PlayStatus::kPlayStatusPlay) ? false : true;
        loadTrack(state->remoteFrame.state.position_ms, false);
        state->updatePositionMs(state->remoteFrame.state.position_ms);

        this->notify();
        break;
    }
    case MessageType_kMessageTypeReplace: {
        if (!takeRemoteQueue()) break;
        dropPrepared();
        this->notify();
        break;
    }
    case MessageType_kMessageTypeShuffle: {
        externalQueue();
        window = spotivita::QueueWindow::Whole;
        setShuffle(state->remoteFrame.state.shuffle);
        break;
    }
    case MessageType_kMessageTypeRepeat: {
        CSPOT_LOG(debug, "Got repeat frame");
        dropPrepared();
        state->setRepeat(state->remoteFrame.state.repeat);
        this->notify();
        break;
    }
    default:
        break;
    }
}

// spotify:track:<22 base62 chars> -> the 16-byte big-endian gid. Returns an
// empty vector for anything else (episodes, local files, bad input).
static std::vector<uint8_t> trackGid(const std::string &uri) {
    static const std::string header = "spotify:track:";
    static const char alphabet[] =
        "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    if (uri.compare(0, header.size(), header) != 0) return {};
    std::string id = uri.substr(header.size());
    if (id.size() != 22) return {};
    std::vector<uint8_t> gid(16, 0);
    for (char c : id) {
        const char *pos = strchr(alphabet, c);
        if (pos == NULL || pos - alphabet >= 62) return {};  // strchr also finds the terminator
        uint32_t carry = static_cast<uint32_t>(pos - alphabet);
        for (int i = 15; i >= 0; i--) {
            carry += gid[i] * 62u;
            gid[i] = carry & 0xFF;
            carry >>= 8;
        }
        if (carry != 0) return {};
    }
    return gid;
}

void SpircController::playTracks(const std::vector<std::string> &uris,
                                 const std::string &contextUri, uint32_t index,
                                 spotivita::QueueWindow part, bool shuffled, bool reorder) {
    std::vector<std::pair<std::string, std::vector<uint8_t>>> tracks;
    uint32_t start = 0;
    for (size_t i = 0; i < uris.size(); i++) {
        auto gid = trackGid(uris[i]);
        if (gid.empty()) continue;
        if (i == index) start = tracks.size();
        tracks.push_back({uris[i], gid});
    }
    if (tracks.empty()) {
        CSPOT_LOG(error, "playTracks: no playable track");
        return;
    }
    if (reorder) {
        // The decoder may already have advanced while the old title is
        // still audible. Keep the decoder's track in the new order.
        if (!state->innerFrame.state.track_count) return;
        auto current = state->getCurrentTrack();
        if (tracks[start].second != current->gid) {
            size_t i = 0;
            while (i < tracks.size() && tracks[i].second != current->gid) ++i;
            if (i == tracks.size()) {
                if (externalQueue) externalQueue();
                return;
            }
            start = i;
        }
    }
    window = part;
    consecutiveFailures = 0;

    // Build the queue in remoteFrame and let updateTracks copy it, the same
    // path a Load frame from a phone takes.
    pb_release(Frame_fields, &state->remoteFrame);
    memset(&state->remoteFrame, 0, sizeof(Frame));
    State &rs = state->remoteFrame.state;
    rs.track = (TrackRef *) calloc(tracks.size(), sizeof(TrackRef));
    rs.track_count = tracks.size();
    for (size_t i = 0; i < tracks.size(); i++) {
        const auto &gid = tracks[i].second;
        rs.track[i].gid = (pb_bytes_array_t *) malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(gid.size()));
        rs.track[i].gid->size = gid.size();
        memcpy(rs.track[i].gid->bytes, gid.data(), gid.size());
        rs.track[i].uri = strdup(tracks[i].first.c_str());
        rs.track[i].context = strdup(contextUri.c_str());
    }
    rs.context_uri = strdup(contextUri.c_str());
    rs.has_playing_track_index = true;
    rs.playing_track_index = start;

    // The local list is already in play order. Reordering it must not
    // restart the decoder or shuffle its window a second time.
    const bool goesOn = !reorder && aboutToPlay(rs.track[start].gid);
    if (!reorder) state->setActive(true);
    if (reorder || goesOn) dropPrepared();
    else skipTo();
    replaceQueue();
    state->innerFrame.state.shuffle = shuffled;
    if (reorder || goesOn) {
        if (goesOn && isPaused()) setPause(false);
        notify();
        return;
    }
    state->updatePositionMs(0);
    loadTrack(0, false);
    notify();
}

static TrackRef queuedTrack(const std::string &uri, const std::vector<uint8_t> &gid) {
    TrackRef song = {};
    song.gid = static_cast<pb_bytes_array_t *>(malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(gid.size())));
    song.gid->size = gid.size();
    memcpy(song.gid->bytes, gid.data(), gid.size());
    song.uri = strdup(uri.c_str());
    song.has_queued = song.queued = true;
    return song;
}

static void putTrack(State &queue, uint32_t at, const TrackRef &song) {
    queue.track = static_cast<TrackRef *>(realloc(queue.track, (queue.track_count + 1) * sizeof(TrackRef)));
    memmove(queue.track + at + 1, queue.track + at, (queue.track_count - at) * sizeof(TrackRef));
    queue.track[at] = song;
    queue.track_count++;
}

static TrackRef takeTrack(State &queue, uint32_t at) {
    const TrackRef song = queue.track[at];
    queue.track_count--;
    memmove(queue.track + at, queue.track + at + 1, (queue.track_count - at) * sizeof(TrackRef));
    return song;
}

int SpircController::addToQueue(const std::string &uri) {
    State &queue = state->innerFrame.state;
    const std::vector<uint8_t> gid = trackGid(uri);
    if (gid.empty() || queue.track_count == 0) return -1;
    // Once the queue is over PlayerState is back on its first song.
    const uint32_t next = queueOver ? queue.track_count : queue.playing_track_index + 1;
    if (next < addedFrom || next > addedEnd) addedFrom = addedEnd = next;
    const uint32_t at = addedEnd++;

    putTrack(queue, at, queuedTrack(uri, gid));

    // Behind songs that cannot play, it may be what comes next all the same.
    if (at == next || static_cast<int>(at) == upcoming()) dropPrepared();
    if (queueOver) {
        queue.playing_track_index = at;
        loadTrack(0, false);
    }
    notify();
    return static_cast<int>(at);
}

std::vector<uint8_t> SpircController::upcomingGid() const {
    const int next = upcoming();
    return next < 0 ? std::vector<uint8_t>() : TrackReference(&state->innerFrame.state.track[next]).gid;
}

int SpircController::editQueue(const std::string &uri, int from, int to) {
    State &queue = state->innerFrame.state;
    const std::vector<uint8_t> gid = trackGid(uri);
    const int first = static_cast<int>(queue.playing_track_index) + 1, count = queue.track_count;
    if (gid.empty() || count == 0 || queueOver || (from < 0 && to < 0)) return -1;
    if (from >= 0 && (from < first || from >= count || TrackReference(&queue.track[from]).gid != gid)) return -1;
    const std::vector<uint8_t> next = upcomingGid();

    // The songs added by hand stay together: one that leaves them or lands
    // among them moves their ends.
    const uint32_t was = from < 0 ? UINT32_MAX : from;
    const bool one = was >= addedFrom && was < addedEnd;
    if (was < addedFrom) addedFrom--, addedEnd--;
    else if (one) addedEnd--;
    TrackRef song = from < 0 ? queuedTrack(uri, gid) : takeTrack(queue, from);
    if (to >= 0) {
        to = std::clamp<int>(to, first, queue.track_count);
        putTrack(queue, to, song);
    } else {
        pb_release(TrackRef_fields, &song);
    }
    const uint32_t at = to < 0 ? UINT32_MAX : to;
    if (at < addedFrom) addedFrom++, addedEnd++;
    else if (at < addedEnd || (one && at == addedEnd)) addedEnd++;

    if (upcomingGid() != next) dropPrepared();
    notify();
    return to < 0 ? from : to;
}

void SpircController::seek(uint32_t positionMs) {
    auto &queue = state->innerFrame.state;
    if (spotivita::seekReloads(queueOver, queue.status == PlayStatus_kPlayStatusPlay, loading, player->isIdle(),
                               queue.track_count)) {
        // The screen still shows the last track once the queue is over.
        if (queueOver) queue.playing_track_index = queue.track_count - 1;
        flushAudio();
        loadTrack(positionMs, false);
        notify();
        return;
    }
    if (skipWaits) {
        loadTrack(positionMs, pausedWhileLoading);
        notify();
        return;
    }
    // A seek discards the tail of the old track immediately. Publish the
    // new title first, since TRACK_INFO also resets the GUI clock.
    if (pendingStart && pendingStart->hasInfo) sendEvent(CSpotEventType::TRACK_INFO, pendingStart->info);
    cancelTransition();
    sendEvent(CSpotEventType::SEEK, (int) positionMs);
    state->updatePositionMs(positionMs);
    // In this order: the decoder flushes again right before it moves, and what
    // it pushes after that is the new position.
    flushAudio();
    if (!loading) starting = false;   // pressed again, the song starts over
    if (reloadOnPlay) loadPositionMs = positionMs;   // nothing is loaded: play starts there
    player->seekMs(positionMs);
    notify();
}

void SpircController::playFrom(uint32_t positionMs) {
    seek(positionMs);
    if (isPaused()) setPause(false);
}

void SpircController::setShuffle(bool shuffle) {
    if (state->innerFrame.state.track_count == 0) return;
    dropPrepared();
    addedFrom = addedEnd = 0;
    state->setShuffle(shuffle);
    notify();
}

void SpircController::setRepeat(int mode) {
    // PlayerState's repeat flag replays the current track; the queue repeat
    // lives here.
    dropPrepared();
    repeatQueue = (mode == 1);
    state->setRepeat(mode == 2);
    notify();
}

void SpircController::reloadAfterReconnect() {
    // A preload may still be waiting for metadata on the lost session.
    // Do not adopt that request when the current track ends.
    dropPrepared();
    if (!loading) return;
    CSPOT_LOG(info, "Reconnected during a load, loading the track again");
    loadTrack(loadPositionMs, pausedWhileLoading, true);
}

void SpircController::loadSkipped(bool paused) {
    if (!skipping) {
        loadTrack(0, paused);
        return;
    }
    showLoading(0, paused, false);
    std::vector<uint8_t> gid = state->getCurrentTrack()->gid;
    spotivita::SongFiles song;
    if (spotivita::songFiles().find(gid, &song)) {
        TrackInfo info;
        info.name = song.name;
        info.album = song.album;
        info.artist = song.artist;
        info.imageUrl = song.imageUrl;
        info.duration = song.durationMs;
        info.gid = bytesToHexString(gid);
        sendEvent(CSpotEventType::TRACK_INFO, info);
    }
    skipWaits = true;
    manager->runLater(SKIP_AGAIN_MS, [this]() { loadTrack(0, pausedWhileLoading, true); }, &skipWaits);
}

void SpircController::releaseSkip() {
    if (!skipWaits) return;
    skipWaits = false;
    manager->cancelRunLater(&skipWaits);
}

void SpircController::showLoading(uint32_t position_ms, bool isPaused, bool again) {
    if (!again) sendEvent(CSpotEventType::LOAD, (int) position_ms);
    releaseSkip();
    cancelTransition();
    reloadOnPlay = queueOver = asksForMore = false;
    state->setPlaybackState(PlaybackState::Loading);
    pausedWhileLoading = isPaused;
    loading = starting = true;
    loadPositionMs = position_ms;
    loadedAtMs = MercuryManager::monotonicMs();
}

// The song that plays is often whole in memory: it goes on.
void SpircController::signOut() {
    signedOut = true;
    dropPrepared();   // the rest of it cannot come
    if (loading) loadTrack(loadPositionMs, pausedWhileLoading, true);
    else showIssue(spotivita::makeIssue(spotivita::PlaybackIssue::Kind::SignedOut, {}));
}

void SpircController::loadTrack(uint32_t position_ms, bool isPaused, bool again) {
    if (signedOut) {
        stopOnFailure(spotivita::stoppedIssue(spotivita::makeIssue(spotivita::PlaybackIssue::Kind::SignedOut, {})));
        return;
    }
    showLoading(position_ms, isPaused, again);
    std::function<void()> loadedLambda = [this, position_ms]() {
        // Loading finished, notify that playback started. The last pause or
        // play asked while it loaded (a tap, the sleep timer) holds.
        bool paused = pausedWhileLoading;
        loading = false;
        // The player keeps the pause for the track it starts next.
        setPause(paused, true);
        clearIssue();
        sendEvent(CSpotEventType::PLAYBACK_START, static_cast<int>(position_ms));
    };

    player->handleLoad(state->getCurrentTrack(), loadedLambda, position_ms,
                       isPaused);
}

// Upstream sent the queue at each press, twice when a song started, on the
// thread that answers the next press. Only the last word counts.
void SpircController::notify() {
    if (untold) return;
    untold = true;
    const uint64_t now = MercuryManager::monotonicMs();
    const uint64_t due = toldAtMs + TELL_EVERY_MS;
    tellIn(due > now ? due - now : 0);
}

void SpircController::tellIn(uint32_t delayMs) {
    manager->runLater(delayMs, [this]() {
        // Behind a frame that has not left the console, this one waits too.
        if (!manager->flush()) {
            tellIn(TELL_AGAIN_MS);
            return;
        }
        untold = false;
        toldAtMs = MercuryManager::monotonicMs();
        sendCmd(MessageType_kMessageTypeNotify);
    }, &untold);
}

void SpircController::sendEvent(CSpotEventType eventType, std::variant<TrackInfo, int, bool> data) {
    if (eventHandler != nullptr) {
        CSpotEvent event = {
            .eventType = eventType,
            .data = data,
        };

        eventHandler(event);
    }
}

void SpircController::setEventHandler(cspotEventHandler callback) {
    this->eventHandler = callback;

    player->trackChanged = ([this](TrackInfo &track) {
            TrackInfo info;
            info.album = track.album;
            info.artist = track.artist;
            info.imageUrl = track.imageUrl;
            info.name = track.name;
            info.duration = track.duration;
            info.gid = track.gid;
            this->sendEvent(CSpotEventType::TRACK_INFO, info);
    });
}

void SpircController::stopPlayer() { this->player->stop(); }

void SpircController::sendCmd(MessageType typ) {
    // Serialize current player state
    auto encodedFrame = state->encodeCurrentFrame(typ);

    mercuryCallback responseLambda = [=](std::unique_ptr<MercuryResponse> res) {
    };
    auto parts = mercuryParts({encodedFrame});
    this->manager->execute(MercuryType::SEND,
                           "hm://remote/user/" + this->username + "/",
                           responseLambda, parts);
}
