#ifndef SPIRCCONTROLLER_H
#define SPIRCCONTROLLER_H

#include <vector>
#include <string>
#include <functional>
#include "Utils.h"
#include "MercuryManager.h"
#include "Session.h"
#include "PlayerState.h"
#include "SpotifyTrack.h"
#include "ConstantParameters.h"
#include "Player.h"
#include "PlayerSupport.h"
#include "ConfigJSON.h"
#include <cassert>
#include <variant>
#include <atomic>
#include <optional>

enum class CSpotEventType {
    PLAY_PAUSE,
    VOLUME,
    TRACK_INFO,
    DISC,
    NEXT,
    PREV,
    SEEK,
	LOAD,
    PLAYBACK_START
};

struct CSpotEvent {
    CSpotEventType eventType;
    std::variant<TrackInfo, int, bool> data;
};

typedef std::function<void(CSpotEvent&)> cspotEventHandler;

class SpircController {
private:
    std::shared_ptr<MercuryManager> manager;
    std::string username;
    bool firstFrame = true;
    bool repeatQueue = false;
    spotivita::QueueWindow window = spotivita::QueueWindow::Whole;
    // PlayerState reports "paused" for every loading track, so a toggle during a
    // load reads these instead, and a pause asked then holds once it loads.
    std::atomic<bool> loading{false};
    std::atomic<bool> pausedWhileLoading{false};
    uint32_t loadPositionMs = 0;   // arguments of the running load, for reloadAfterReconnect
    // A song was asked for and no sample of it came out of the decoder yet.
    std::atomic<bool> starting{false};
    uint64_t loadedAtMs = 0;
    bool untold = false;           // a frame to the account waits, see notify()
    uint64_t toldAtMs = 0;
    std::unique_ptr<Player> player;
    std::unique_ptr<PlayerState> state;
    std::shared_ptr<AudioSink> audioSink;
    std::shared_ptr<ConfigJSON> config;

    cspotEventHandler eventHandler;
    void sendCmd(MessageType typ);
    // Tells the account what plays, soon and once for all that just changed.
    void notify();
    void tellIn(uint32_t delayMs);
	void sendEvent(CSpotEventType eventType, std::variant<TrackInfo, int, bool> data = 0);
    void handleFrame(std::vector<uint8_t> &data);
    // `again`: the same song, for the screen that already shows it loading.
    void loadTrack(uint32_t position_ms = 0, bool isPaused = 0, bool again = false);
    // Next and previous. Of several in a row the first one loads at once and
    // the last one once they stop: the songs between cost no request.
    void loadSkipped(bool paused);
    void releaseSkip();
    uint64_t skippedAtMs = 0;
    bool skipping = false;   // next or previous was pressed again right away
    bool skipWaits = false;  // the current song is not asked for yet
    void showLoading(uint32_t positionMs, bool isPaused, bool again);
    void skipTo();
    // The song of this gid loads, from its start.
    bool aboutToPlay(const pb_bytes_array_t *gid) const;
    bool leaveSong();
    void replaceQueue();
    bool takeRemoteQueue();

    // Failed tracks in a row (key refused, unavailable, undecodable). Back to
    // 0 when a track plays to its end or the user picks a track.
    int consecutiveFailures = 0;
    bool keysDenied = false;   // each of them for its key
    // Stopped on a failure or at the end of the queue: play loads the current
    // track again.
    bool reloadOnPlay = false;
    // The last track ended and nothing follows it.
    bool queueOver = false;
    // queueEnded was called: the app sends more songs, or says there are none.
    bool asksForMore = false;
    bool issueShown = false;
    bool signedOut = false;
    struct PendingStart {
        TrackInfo info;
        bool hasInfo;
        uint32_t remainingMs;
        uint64_t dueMs = 0;
    };
    std::optional<PendingStart> pendingStart;
    // pendingStart is set, for the player thread.
    std::atomic<bool> inTransition{false};
    void pauseTransition(bool paused);
    void cancelTransition();
    bool isPaused() const;
    bool advanceQueue(bool paused = false);
    void endQueue();
    // Songs of this queue, by gid, that turned out unplayable while the one
    // before them played: the queue passes over them.
    std::vector<std::vector<uint8_t>> unplayable;
    // Where the songs added to this queue by hand stand, see addToQueue().
    uint32_t addedFrom = 0, addedEnd = 0;
    int upcoming() const;
    std::vector<uint8_t> upcomingGid() const;
    void passUnplayable();
    void preloadUpcoming();
    void dropPrepared();
    void onGaplessAdvance(const std::vector<uint8_t> &gid, const TrackInfo &info, bool hasInfo);
    void onTrackFailed(const spotivita::TrackFailure &failure);
    void stopOnFailure(const spotivita::PlaybackIssue &issue);
    void showIssue(const spotivita::PlaybackIssue &issue);
    void clearIssue();
public:
    // The next song was prepared with settings that just changed: again.
    void prepareNextAgain() { dropPrepared(); }

    /**
     * @brief Drops the PCM already queued in the sink
     *
     * The sink buffers about 1.5 s; without this a skip or a seek kept playing
     * the old audio until the buffer drained.
     */
    std::function<void()> flushAudio = []() {};
    // The last song ended: what the sink holds plays, however short.
    std::function<void()> finishAudio = []() {};

    /**
     * @brief Position of the last sample decoded, in ms. Runs on the player
     * thread after each block, so it must be cheap. Silent while the sink
     * still plays the end of the previous track.
     */
    std::function<void(uint32_t)> positionDecoded = [](uint32_t) {};

    /**
     * @brief Runs on the cspot thread when a local queue window
     * runs out (end of its last track, or next on it): the app then sends the
     * next part of its list, or calls endOfList when it has none left.
     * Repeat-all does not wrap such a queue.
     */
    std::function<void()> externalQueue = []() {};
    std::function<void()> queueEnded = []() {};
    // The player stopped by itself: the last song was heard to its end and
    // nothing follows it, or songs failed.
    std::function<void()> queueFinished = []() {};

    /**
     * @brief Runs on the cspot thread when playback hits a problem the user
     * should see, or when it is over (Kind::None, once a track starts).
     *
     * A refused audio key is retried with a growing delay (KeyRetrying), then
     * playback stops paused on the track (KeyRefused, stopped): play tries it
     * again. An unavailable or undecodable track, or one whose key is denied,
     * is skipped (skipping), and several failures in a row stop playback
     * (TooManyFailures or AccountDenied, stopped).
     * issue.message is ready to show. Copy what you need: do not call this
     * controller from it.
     */
    std::function<void(const spotivita::PlaybackIssue &)> playbackIssue =
        [](const spotivita::PlaybackIssue &) {};

    /**
     * @brief Audio queued after the decoder, in ms (the sink's ring). When a
     * track follows the previous one without a break, its TRACK_INFO and
     * PLAYBACK_START events wait this long, so the screen changes when the
     * new song is heard. Called on the cspot thread.
     */
    std::function<uint32_t()> outputLatencyMs = []() -> uint32_t { return 0; };

    SpircController(std::shared_ptr<MercuryManager> manager, std::string username, std::shared_ptr<AudioSink> audioSink);
    ~SpircController();
    void subscribe();

    /**
     * @brief Loads the current track again if a load was running (cspot thread)
     *
     * Its metadata or audio key request may have gone out on the link that
     * died, and that answer never comes: the track then never started.
     */
    void reloadAfterReconnect();
    // Spotify refuses the login: no song loads from now on, and the app says so.
    void signOut();

    /** 
     * @brief Pauses / Plays current song
     *
     * Calling this function will pause or resume playback, setting the 
     * necessary state value and notifying spotify SPIRC.
     *
     * @param pause if true pause content, play otherwise
     */
    void setPause(bool pause, bool notifyPlayer = true);

    /** 
     * @brief Toggle Play/Pause
     */
	void playToggle();

    /** 
     * @brief Notifies spotify servers about volume change
     *
     * @param volume int between 0 and `MAX_VOLUME`
     */
    void setRemoteVolume(int volume);

	/** 
     * @brief Set device volume and notifies spotify
     *
     * @param volume int between 0 and `MAX_VOLUME`
     */
	void setVolume(int volume);

	/** 
     * @brief change volume by a given value
     *
     * @param volume int between 0 and `MAX_VOLUME`
     */
    void adjustVolume(int by);

    /** 
     * @brief Goes back to previous track and notfies spotify SPIRC
     */
    void prevSong();

    /** 
    * @brief Skips to next track and notfies spotify SPIRC
    */
    void nextSong();
    /**
     * @brief Starts local playback of a track list, no remote controller needed
     *
     * The Web API player endpoints answer 429 to tokens minted for this
     * client, so the Vita builds its own queue and becomes the active device.
     *
     * @param uris spotify:track:<base62> URIs, played in order
     * @param contextUri playlist URI shown to other clients, may be empty
     * @param index position in `uris` to start from
     */
    void playTracks(const std::vector<std::string> &uris, const std::string &contextUri, uint32_t index,
                    spotivita::QueueWindow part = spotivita::QueueWindow::Whole,
                    bool shuffled = false, bool reorder = false);

    /**
     * @brief Adds a song after the one the decoder plays
     *
     * Songs added one after another play in that order. The queue starts again
     * with the song when it was over.
     *
     * @return its index among the tracks of this queue, -1 when there is no
     * queue or the URI is not a track
     */
    int addToQueue(const std::string &uri);

    /**
     * @brief Moves a song that is to come, or takes it out, or puts one in
     *
     * Both places are among the tracks of this queue, and `to` counts without
     * the song itself. The song that plays goes on.
     *
     * @param from where `uri` is, -1 when this queue does not hold it yet
     * @param to where it goes, no sooner than the next song. -1: out of here
     * @return where the song went, or was when it is out. -1 when it is not at
     * `from`, or not to come any more
     */
    int editQueue(const std::string &uri, int from, int to);

    /**
     * @brief The answer to queueEnded when the app has no more songs: the
     * queue is over
     *
     * Without a question it does nothing.
     */
    void endOfList();

    /**
     * @brief Where the song it plays or loads is, among the tracks last sent
     */
    int currentIndex() const { return state->innerFrame.state.playing_track_index; }

    /**
     * @brief Seeks the current track and notifies spotify SPIRC
     */
    void seek(uint32_t positionMs);

    /**
     * @brief The same, and plays if it was paused
     */
    void playFrom(uint32_t positionMs);

    /**
     * @brief Sets shuffle on the local queue and notifies spotify SPIRC
     */
    void setShuffle(bool shuffle);

    /**
     * @brief Sets repeat: 0 off, 1 whole queue, 2 current track
     */
    void setRepeat(int mode);

    void setEventHandler(cspotEventHandler handler);
    void stopPlayer();

    /** 
     * @brief Disconnect players and notify
     */
    void disconnect();

    /**
     * @brief Another device of the account started playing: pause here and
     * give up the active slot. Phones announce it through connect-state only,
     * never with a notify frame, so the app calls this.
     */
    void yieldPlayback();
};

#endif
