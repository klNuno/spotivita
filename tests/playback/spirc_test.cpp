// The real SpircController and PlayerState, with a player and a link held by
// the test: what the buttons and the other devices of the account do.
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../check.h"
#include "SongFiles.h"
#include "SpircController.h"

std::shared_ptr<ConfigJSON> configMan = std::make_shared<ConfigJSON>();
char deviceId[] = "vita";

namespace {

struct Vita {
    std::shared_ptr<MercuryManager> link = std::make_shared<MercuryManager>();
    SpircController spirc{link, "someone", std::make_shared<AudioSink>()};
    Player *player = Player::last;
    bool screenPaused = false;
    bool screenLoads = false;
    std::string title;

    explicit Vita(int songs = 0, int index = 0) {
        Wire::sent = {};
        spirc.setEventHandler([this](CSpotEvent &event) {
            if (event.eventType == CSpotEventType::PLAY_PAUSE) screenPaused = std::get<bool>(event.data);
            if (event.eventType == CSpotEventType::LOAD) screenLoads = true;
            if (event.eventType == CSpotEventType::TRACK_INFO) title = std::get<TrackInfo>(event.data).name;
            if (event.eventType == CSpotEventType::PLAYBACK_START) screenLoads = false;
        });
        if (songs == 0) return;
        choose(songs, index);
        player->finishLoad();
        CHECK(plays(index));
        player->positionDecoded(23);   // heard
    }
    // A tap on song `index` of a list.
    void choose(int songs, int index) {
        std::vector<std::string> uris;
        for (int i = 0; i < songs; i++) uris.push_back("spotify:track:000000000000000000000" + std::to_string(i));
        spirc.playTracks(uris, "", index);
    }
    ~Vita() { pb_release(Frame_fields, &Wire::incoming); }

    static std::vector<uint8_t> gidOf(uint8_t number) {
        std::vector<uint8_t> gid(16);
        gid[15] = number;
        return gid;
    }
    int song() const { return player->gid.empty() ? -1 : player->gid.back(); }
    // Song `index` is loaded and heard, and everyone was told so.
    bool plays(int index) const {
        link->pass();
        return song() == index && !player->idle && !player->paused && !screenPaused && !screenLoads &&
               Wire::sent.device_state.is_active && Wire::sent.state.status == PlayStatus_kPlayStatusPlay;
    }

    static void oneSongFromThePhone() {
        Wire::incoming.state.track_count = 1;
        Wire::incoming.state.track = static_cast<TrackRef *>(calloc(1, sizeof(TrackRef)));
        Wire::incoming.state.track[0].uri = strdup("spotify:episode:0000000000000000000007");
    }
    // A frame from the phone. What the caller set in Wire::incoming goes with it.
    void phone(MessageType type) {
        Wire::incoming.ident = strdup("phone");
        Wire::incoming.typ = type;
        auto message = std::make_unique<MercuryResponse>();
        message->parts.push_back({1});
        link->subscription(std::move(message));
    }
};

void anotherDeviceTakesOverAndPlayGoesOn() {
    Vita vita(3, 1);
    Wire::incoming.device_state.is_active = true;
    vita.phone(MessageType_kMessageTypeNotify);
    CHECK(vita.player->paused);
    CHECK(vita.screenPaused);
    vita.link->pass();
    CHECK(!Wire::sent.device_state.is_active);

    vita.spirc.playToggle();
    if (vita.player->loads > 1) vita.player->finishLoad();
    CHECK(vita.plays(1));
    CHECK_EQ(vita.player->loads, 1);   // where it was, not from its start
}

void theLastButtonPressedDuringALoadHolds() {
    Vita vita(3);
    vita.spirc.nextSong();
    vita.spirc.playToggle();   // paused while it loads
    vita.screenLoads = false;
    vita.spirc.reloadAfterReconnect();
    CHECK(!vita.screenLoads);  // it shows the wait since its start
    vita.spirc.playToggle();
    vita.player->finishLoad();
    CHECK(vita.plays(1));

    vita.spirc.nextSong();
    vita.spirc.playToggle();
    vita.spirc.reloadAfterReconnect();
    vita.player->finishLoad();
    CHECK(vita.player->paused && vita.screenPaused);
}

void theSinkIsToldThatTheQueueIsOver() {
    Vita vita(3, 1);
    int told = 0;
    vita.spirc.finishAudio = [&] { told++; };
    vita.player->finishTrack();
    vita.player->finishLoad();
    CHECK_EQ(told, 0);
    int finished = 0;
    vita.spirc.queueFinished = [&] { finished++; };
    vita.player->finishTrack();
    CHECK_EQ(told, 1);
    vita.link->pass();
    CHECK_EQ(finished, 1);
}

void nextOnTheLastSongStops() {
    Vita vita(3, 2);
    vita.spirc.nextSong();
    vita.link->pass();
    CHECK(vita.player->idle);
    CHECK(vita.screenPaused);
    CHECK_EQ(vita.player->loads, 1);

    vita.spirc.playToggle();   // the queue starts again
    CHECK_EQ(vita.player->loads, 2);
    vita.player->finishLoad();
    CHECK(vita.plays(0));
}

void nextTwiceBeforeTheLastSongStopsToo() {
    Vita vita(3, 1);
    vita.spirc.nextSong();
    CHECK(vita.screenLoads);
    vita.spirc.nextSong();   // while the last song loads
    vita.link->pass();
    vita.player->finishLoad();
    CHECK(vita.player->idle);
    CHECK(vita.screenPaused && !vita.screenLoads);
    CHECK_EQ(vita.player->loads, 2);

    vita.spirc.playToggle();
    vita.player->finishLoad();
    CHECK(vita.plays(0));
}

void theButtonsStartFromTheSongOnScreenOnceTheQueueIsOver() {
    Vita vita(3, 2);
    vita.player->finishTrack();
    vita.link->pass();
    CHECK(vita.screenPaused);
    vita.spirc.nextSong();
    vita.link->pass();
    CHECK(vita.screenPaused);
    CHECK_EQ(vita.player->loads, 1);   // nothing follows it

    vita.spirc.prevSong();
    CHECK_EQ(vita.player->loads, 2);
    vita.player->finishLoad();
    CHECK(vita.plays(1));
}

void aSongThatFailsDuringAPauseStaysQuiet() {
    Vita vita(3);
    vita.spirc.nextSong();
    vita.spirc.setPause(true);   // while it loads
    vita.player->dropLoad();
    vita.player->trackFailed({spotivita::TrackFailureKind::Unavailable});
    vita.player->finishLoad();
    CHECK(vita.player->idle && vita.screenPaused);
    CHECK_EQ(vita.player->loads, 2);

    vita.spirc.playToggle();   // tries it again
    vita.player->finishLoad();
    CHECK(vita.plays(1));
}

void aSongWhoseKeyIsRefusedIsSkipped() {
    Vita vita(3);
    vita.spirc.nextSong();
    vita.player->trackFailed({spotivita::TrackFailureKind::KeyDenied, spotivita::kKeyRefusedCode, 2, 0});
    vita.player->finishLoad();
    CHECK(vita.plays(2));
}

void anAccountWithoutKeysIsTold() {
    using spotivita::TrackFailureKind;
    const spotivita::TrackFailure denied{TrackFailureKind::KeyDenied, spotivita::kKeyRefusedCode, 2, 0};
    Vita vita(5);
    std::string message;
    vita.spirc.playbackIssue = [&](const spotivita::PlaybackIssue &now) { message = now.message; };
    vita.spirc.nextSong();
    for (int i = 0; i < 3; i++) vita.player->trackFailed(denied);
    CHECK_EQ(message, "Spotify refuses audio keys to this account. Playback stopped.");
    CHECK(vita.player->paused && vita.screenPaused);

    // One song out of three was missing: the account is not the reason.
    vita.choose(5, 0);
    vita.player->trackFailed({TrackFailureKind::Unavailable});
    for (int i = 0; i < 2; i++) vita.player->trackFailed(denied);
    CHECK_EQ(message, "Several songs in a row could not be played. Playback stopped.");

    // The only song of its queue.
    vita.choose(1, 0);
    vita.player->trackFailed(denied);
    CHECK_EQ(message, "Spotify refused the key of this song.");
}

void theSongAfterAnUnplayableOneIsPrepared() {
    Vita vita(6);
    auto preparedIs = [&](int index) { return !vita.player->prepared.empty() && vita.player->prepared.back() == index; };
    vita.player->preloadCallback();
    CHECK(preparedIs(1));
    if (vita.player->preloadFailed) vita.player->preloadFailed(vita.player->prepared);
    CHECK(preparedIs(2));
    // It follows without a break, or on a skip.
    vita.player->trackAdvanced(vita.player->prepared, TrackInfo(), true);
    CHECK(vita.player->loads == 1);
    vita.link->pass();
    CHECK_EQ(Wire::sent.state.playing_track_index, 2u);
    vita.player->preloadCallback();
    if (vita.player->preloadFailed) vita.player->preloadFailed(vita.player->prepared);
    vita.spirc.nextSong();
    vita.player->finishLoad();
    CHECK(vita.plays(4));

    // Three in a row is no accident: the usual way stops and says so.
    vita.choose(6, 0);
    vita.player->finishLoad();
    vita.player->preloadCallback();
    for (int i = 0; i < 5 && vita.player->preloadFailed; i++) vita.player->preloadFailed(vita.player->prepared);
    CHECK(preparedIs(3));
    vita.player->finishTrack();
    CHECK_EQ(vita.song(), 1);

    // The last song of a list that starts again.
    Vita round(4, 2);
    round.spirc.setRepeat(1);
    round.player->preloadCallback();
    if (round.player->preloadFailed) round.player->preloadFailed(round.player->prepared);
    round.player->finishTrack();
    round.player->finishLoad();
    CHECK(round.plays(0));
}

void aSongWithOldFileIdsIsLoadedAgain() {
    Vita vita(3, 1);
    spotivita::TrackFailure failure;
    failure.oldIds = true;
    vita.player->idle = true;
    vita.player->trackFailed(failure);
    CHECK_EQ(vita.player->loads, 2);
    vita.player->finishLoad();
    CHECK(vita.plays(1));
}

void onlyTheLastOfManySkipsLoads() {
    Vita vita(9);
    std::vector<uint8_t> third(16);
    third.back() = 3;
    spotivita::SongFiles known;
    known.name = "Third";
    spotivita::songFiles().remember(third, known);
    vita.spirc.nextSong();
    CHECK_EQ(vita.song(), 1);   // the first one at once
    for (int i = 0; i < 3; i++) {
        vita.link->pass(200);
        vita.spirc.nextSong();
        if (i == 1) CHECK_EQ(vita.title, "Third");
    }
    vita.link->pass(200);
    vita.spirc.prevSong();
    CHECK_EQ(vita.player->loads, 2);
    CHECK(vita.screenLoads && !vita.player->loaded);
    vita.link->pass(299);
    CHECK_EQ(vita.player->loads, 2);
    vita.link->pass(1);
    CHECK_EQ(vita.player->loads, 3);
    vita.player->finishLoad();
    CHECK(vita.plays(3));
    vita.spirc.nextSong();
    CHECK_EQ(vita.player->loads, 4);
}

void whatIsPressedWhileASkipWaitsHolds() {
    auto skipTwice = [](Vita *vita) {
        vita->link->pass();
        vita->spirc.nextSong();
        vita->spirc.nextSong();
        CHECK(!vita->player->loaded);
    };
    {
        Vita vita(9);
        skipTwice(&vita);
        vita.spirc.playToggle();
        vita.link->pass();
        CHECK_EQ(vita.player->loads, 3);
        vita.player->finishLoad();
        CHECK_EQ(vita.song(), 2);
        CHECK(vita.player->paused && vita.screenPaused);
    }
    {
        Vita vita(9);
        skipTwice(&vita);
        vita.spirc.seek(40000);
        CHECK_EQ(vita.player->loads, 3);
        CHECK_EQ(vita.player->positionMs, 40000u);
        vita.link->pass();
        CHECK_EQ(vita.player->loads, 3);
        vita.player->finishLoad();
        CHECK(vita.plays(2));
    }
    {
        Vita vita(9);
        skipTwice(&vita);
        vita.choose(9, 7);
        vita.link->pass();
        CHECK_EQ(vita.player->loads, 3);
        vita.player->finishLoad();
        CHECK(vita.plays(7));
    }
    {
        Vita vita(9);
        skipTwice(&vita);
        Vita::oneSongFromThePhone();
        vita.phone(MessageType_kMessageTypeLoad);
        vita.link->pass();
        CHECK_EQ(vita.player->loads, 3);
    }
    {
        Vita vita(9, 7);
        skipTwice(&vita);   // past the last one
        vita.link->pass();
        CHECK_EQ(vita.player->loads, 2);
        CHECK(vita.player->idle && vita.screenPaused && !vita.screenLoads);
    }
}

// The player's word that a song ended comes after what was pressed meanwhile.
void aSongThatEndsAsAButtonIsPressed() {
    Vita vita(3);
    vita.spirc.setPause(true);
    vita.player->finishTrack();
    vita.player->finishLoad();
    CHECK_EQ(vita.song(), 1);
    CHECK(vita.player->paused && vita.screenPaused);

    // The first song followed the last one just as repeat went off.
    Vita end(3, 2);
    end.player->idle = false;
    end.player->trackAdvanced(std::vector<uint8_t>(16, 0), TrackInfo(), true);
    end.link->pass();
    CHECK(end.player->idle && end.screenPaused);
    CHECK_EQ(end.player->loads, 1);
    end.spirc.playToggle();
    end.player->finishLoad();
    CHECK(end.plays(0));
}

void aListSentBeforeAnySongPlays() {
    Vita vita;
    Vita::oneSongFromThePhone();
    vita.phone(MessageType_kMessageTypeReplace);
    CHECK_EQ(vita.player->loads, 0);
    vita.phone(MessageType_kMessageTypePlay);
    CHECK_EQ(vita.player->loads, 1);
    vita.player->finishLoad();
    CHECK(vita.plays(7));
}

void bareFramesChangeNothing() {
    Vita empty;
    empty.link->subscription(std::make_unique<MercuryResponse>());
    empty.phone(MessageType_kMessageTypeShuffle);
    empty.phone(MessageType_kMessageTypeLoad);
    empty.phone(MessageType_kMessageTypeReplace);
    empty.phone(MessageType_kMessageTypeNext);
    empty.phone(MessageType_kMessageTypePrev);
    empty.phone(MessageType_kMessageTypePlay);
    empty.spirc.playToggle();
    empty.spirc.playToggle();
    empty.link->pass();
    CHECK_EQ(empty.player->loads, 0);
    CHECK(!Wire::sent.device_state.is_active);   // with nothing to play, the phone goes on

    // A list without a name is still a list.
    Vita vita(3);
    Vita::oneSongFromThePhone();
    vita.phone(MessageType_kMessageTypeLoad);
    vita.player->finishLoad();
    CHECK(vita.plays(7));
}

// It started over at each press, from its first request.
void theSameSongPressedAgainGoesOnLoading() {
    Vita vita(3);
    vita.choose(3, 1);
    vita.choose(3, 1);
    vita.link->pass();
    vita.choose(3, 1);
    CHECK_EQ(vita.player->loads, 2);
    vita.player->finishLoad();
    vita.choose(3, 1);   // its first bytes are on the way
    CHECK_EQ(vita.player->loads, 2);
    CHECK(vita.plays(1));

    // Paused meanwhile: the press wants it played.
    vita.choose(3, 2);
    vita.spirc.setPause(true);
    vita.choose(3, 2);
    CHECK_EQ(vita.player->loads, 3);
    vita.player->finishLoad();
    CHECK(vita.plays(2));

    // Heard, another song, or one that takes too long: a new load.
    vita.player->positionDecoded(23);
    vita.choose(3, 2);
    CHECK_EQ(vita.player->loads, 4);
    vita.choose(3, 0);
    CHECK_EQ(vita.player->loads, 5);
    vita.link->pass(16000);
    vita.choose(3, 0);
    CHECK_EQ(vita.player->loads, 6);
    vita.player->finishLoad();
    CHECK(vita.plays(0));

    // Moved before it was heard: the press wants its start.
    vita.spirc.seek(90000);
    vita.choose(3, 0);
    CHECK_EQ(vita.player->loads, 7);
}

void previousOnTheFirstSongAsItLoads() {
    Vita vita(3, 1);
    vita.spirc.prevSong();
    vita.spirc.prevSong();
    vita.spirc.prevSong();
    CHECK_EQ(vita.player->loads, 2);
    vita.player->finishLoad();
    CHECK(vita.plays(0));
    vita.player->positionDecoded(23);
    vita.spirc.prevSong();   // from its start
    CHECK_EQ(vita.player->loads, 3);
    vita.spirc.setPause(true);
    vita.spirc.prevSong();   // paused as it loads: played, as anywhere else
    CHECK_EQ(vita.player->loads, 3);
    vita.player->finishLoad();
    CHECK(vita.plays(0));
}

// Each press sent the whole queue, about 10 KB, on the thread of the buttons.
void theAccountHearsTheLastWordOnly() {
    Vita vita(3);
    vita.link->pass();
    int before = vita.link->frames;
    for (int i = 0; i < 8; i++) vita.spirc.playToggle();
    vita.spirc.setPause(true);
    CHECK_EQ(vita.link->frames, before);
    vita.link->pass(0);
    CHECK_EQ(vita.link->frames, before + 1);
    CHECK_EQ(static_cast<int>(Wire::sent.state.status), static_cast<int>(PlayStatus_kPlayStatusPause));

    vita.spirc.playToggle();   // 0 ms after that frame
    vita.link->pass(100);
    CHECK_EQ(vita.link->frames, before + 1);
    vita.link->pass(150);
    CHECK_EQ(vita.link->frames, before + 2);

    // Nothing leaves the console: no second queue behind the first one.
    vita.link->networkTakes = false;
    vita.spirc.playToggle();
    vita.link->pass();
    vita.spirc.playToggle();
    vita.link->pass();
    CHECK_EQ(vita.link->frames, before + 2);
    vita.link->networkTakes = true;
    vita.link->pass();
    vita.link->pass();
    CHECK_EQ(vita.link->frames, before + 3);
    CHECK(vita.plays(0));

    vita.spirc.disconnect();   // the last word: nothing runs after it
    CHECK_EQ(vita.link->frames, before + 4);
    CHECK(!Wire::sent.device_state.is_active);
}

void aRefusedLoginLetsTheSongEndAndIsTold() {
    Vita vita(3);
    vita.player->preloadCallback();
    CHECK(!vita.player->prepared.empty());
    spotivita::PlaybackIssue shown;
    vita.spirc.playbackIssue = [&](const spotivita::PlaybackIssue &issue) { shown = issue; };
    vita.spirc.signOut();
    CHECK(!shown.message.empty() && !shown.stopped);
    const std::string reason = shown.message;
    CHECK(vita.player->prepared.empty());   // it would wait for a link that never comes
    vita.player->preloadCallback();
    CHECK(vita.player->prepared.empty());
    CHECK(vita.plays(0));
    vita.spirc.playToggle();
    vita.spirc.playToggle();
    CHECK(vita.plays(0));
    CHECK(!shown.message.empty());
    vita.spirc.nextSong();
    vita.link->pass();
    CHECK(shown.stopped && vita.screenPaused);
    CHECK_EQ(vita.player->loads, 1);
    vita.spirc.playToggle();   // it does not wait for a song that cannot come
    vita.link->pass();
    CHECK(vita.screenPaused);
    CHECK_EQ(vita.player->loads, 1);

    Vita waits(3);
    waits.spirc.playbackIssue = [&](const spotivita::PlaybackIssue &issue) { shown = issue; };
    waits.spirc.nextSong();
    shown = {};
    waits.spirc.signOut();
    CHECK(shown.stopped && waits.screenPaused);

    // The song that plays was not whole in memory.
    Vita cut(3);
    cut.spirc.playbackIssue = [&](const spotivita::PlaybackIssue &issue) { shown = issue; };
    cut.spirc.signOut();
    cut.player->idle = true;
    cut.player->trackFailed({spotivita::TrackFailureKind::StreamFailed});
    CHECK(shown.stopped && cut.screenPaused);
    CHECK(shown.message.find(reason) == 0);
    CHECK_EQ(cut.player->loads, 1);
}

// Songs 0, 1, 2... of the queue, by number.
std::vector<int> queueSent() {
    std::vector<int> songs;
    for (pb_size_t i = 0; i < Wire::sent.state.track_count; i++) songs.push_back(Wire::sent.state.track[i].gid->bytes[15]);
    return songs;
}
std::string number(int song) { return "spotify:track:000000000000000000000" + std::to_string(song); }

void aSongAddedPlaysNext() {
    Vita vita(3);
    vita.player->preloadCallback();
    CHECK_EQ(vita.player->prepared.back(), 1);
    CHECK_EQ(vita.spirc.addToQueue(number(7)), 1);
    CHECK(vita.player->prepared.empty());
    CHECK(vita.plays(0));   // it goes on
    CHECK_EQ(vita.player->loads, 1);
    CHECK(queueSent() == std::vector<int>({0, 7, 1, 2}));
    CHECK(Wire::sent.state.track[1].queued && !Wire::sent.state.track[2].queued);
    vita.player->preloadCallback();
    CHECK_EQ(vita.player->prepared.back(), 7);

    // The next ones in the order they were added; what is prepared stays.
    CHECK_EQ(vita.spirc.addToQueue(number(8)), 2);
    CHECK_EQ(vita.spirc.addToQueue(number(9)), 3);
    CHECK_EQ(vita.player->prepared.back(), 7);
    vita.spirc.nextSong();
    vita.player->finishLoad();
    CHECK(vita.plays(7));
    CHECK_EQ(vita.spirc.addToQueue(number(6)), 4);
    vita.link->pass();
    CHECK(queueSent() == std::vector<int>({0, 7, 8, 9, 6, 1, 2}));

    // Past them all, right after the one that plays again.
    for (int i = 0; i < 4; i++) {
        vita.player->finishTrack();
        vita.player->finishLoad();
    }
    CHECK(vita.plays(1));
    CHECK_EQ(vita.spirc.addToQueue(number(5)), 6);
}

// The song added first cannot play: the one behind it is what comes next.
void aSongAddedBehindAnUnplayableOneIsPrepared() {
    Vita vita(3);
    vita.spirc.addToQueue(number(7));
    vita.player->preloadCallback();
    vita.player->preloadFailed(vita.gidOf(7));
    CHECK_EQ(vita.player->prepared.back(), 1);
    CHECK_EQ(vita.spirc.addToQueue(number(8)), 2);
    CHECK(vita.player->prepared.empty());
}

void aShuffleForgetsWhereSongsWereAdded() {
    Vita vita(3);
    vita.spirc.addToQueue(number(7));
    vita.spirc.addToQueue(number(8));
    vita.spirc.setShuffle(true);
    CHECK_EQ(vita.spirc.addToQueue(number(9)), 1);
}

void aSongAddedBehindItselfPlaysTwice() {
    Vita vita(3);
    CHECK_EQ(vita.spirc.addToQueue(number(0)), 1);
    CHECK_EQ(vita.spirc.currentIndex(), 0);
    vita.player->finishTrack();
    vita.player->finishLoad();
    CHECK(vita.plays(0));
    CHECK_EQ(vita.spirc.currentIndex(), 1);
}

// The next song plays already, under the end of the one on screen.
void aSongAddedAtTheVeryEndComesAfterTheNext() {
    Vita vita(3);
    vita.spirc.outputLatencyMs = [] { return 1500u; };
    TrackInfo next;
    next.name = "Second";
    vita.player->trackAdvanced(std::vector<uint8_t>(vita.gidOf(1)), next, true);
    CHECK(vita.title.empty());
    CHECK_EQ(vita.spirc.addToQueue(number(7)), 2);
}

void aSongAddedToAQueueThatIsOverStarts() {
    Vita vita(3, 2);
    vita.player->finishTrack();
    CHECK_EQ(vita.spirc.addToQueue(number(7)), 3);
    vita.link->pass();
    CHECK_EQ(vita.player->loads, 2);
    vita.player->finishLoad();
    CHECK(vita.plays(7));
}

void aSongAddedWithoutAQueueIsNotTaken() {
    Vita vita;
    CHECK_EQ(vita.spirc.addToQueue(number(7)), -1);
    vita.choose(2, 0);
    CHECK_EQ(vita.spirc.addToQueue("spotify:episode:0000000000000000000007"), -1);
    // Another list forgets where the last ones were put.
    CHECK_EQ(vita.spirc.addToQueue(number(7)), 1);
    CHECK_EQ(vita.spirc.addToQueue(number(8)), 2);
    vita.choose(3, 0);
    CHECK_EQ(vita.spirc.addToQueue(number(7)), 1);
}

void aSongMovesAmongThoseToCome() {
    Vita vita(5);
    vita.player->preloadCallback();
    // The last one next: what was prepared goes.
    CHECK_EQ(vita.spirc.editQueue(number(4), 4, 1), 1);
    CHECK(vita.player->prepared.empty());
    CHECK(vita.plays(0));
    CHECK_EQ(vita.player->loads, 1);
    vita.link->pass();
    CHECK(queueSent() == std::vector<int>({0, 4, 1, 2, 3}));
    vita.player->preloadCallback();
    CHECK_EQ(vita.player->prepared.back(), 4);
    // Behind it, nothing has to be prepared again.
    CHECK_EQ(vita.spirc.editQueue(number(1), 2, 4), 4);
    CHECK_EQ(vita.player->prepared.back(), 4);
    vita.link->pass();
    CHECK(queueSent() == std::vector<int>({0, 4, 2, 3, 1}));
    // Not before the next one, nor past the last.
    CHECK_EQ(vita.spirc.editQueue(number(3), 3, 0), 1);
    CHECK_EQ(vita.spirc.editQueue(number(3), 1, 40), 4);
    // The screen is late: it is somewhere else, it plays, it is over.
    CHECK_EQ(vita.spirc.editQueue(number(3), 2, 1), -1);
    CHECK_EQ(vita.spirc.editQueue(number(0), 0, 2), -1);
    CHECK_EQ(vita.spirc.editQueue(number(3), 9, 1), -1);
    vita.player->finishTrack();
    vita.player->finishLoad();
    CHECK(vita.plays(4));
    CHECK_EQ(vita.spirc.editQueue(number(4), 1, 3), -1);
    vita.link->pass();
    CHECK(queueSent() == std::vector<int>({0, 4, 2, 1, 3}));
}

void aSongLeavesTheQueueOrComesInto() {
    Vita vita(3);
    vita.player->preloadCallback();
    CHECK_EQ(vita.spirc.editQueue(number(1), 1, -1), 1);
    CHECK(vita.player->prepared.empty());
    vita.link->pass();
    CHECK(queueSent() == std::vector<int>({0, 2}));
    // From the part of a long list that the player does not hold.
    CHECK_EQ(vita.spirc.editQueue(number(7), -1, 1), 1);
    CHECK_EQ(vita.spirc.editQueue(number(8), -1, 3), 3);
    vita.link->pass();
    CHECK(queueSent() == std::vector<int>({0, 7, 2, 8}));
    CHECK_EQ(vita.spirc.editQueue(number(8), -1, -1), -1);
    for (int i = 3; i > 0; i--) CHECK_EQ(vita.spirc.editQueue(number(i == 1 ? 7 : i == 2 ? 2 : 8), i, -1), i);
    vita.player->preloadCallback();
    CHECK(vita.player->prepared.empty());
    vita.player->finishTrack();   // nothing follows it any more
    vita.link->pass();
    CHECK(vita.screenPaused);
    CHECK_EQ(vita.spirc.editQueue(number(7), -1, 1), -1);
    CHECK_EQ(Vita().spirc.editQueue(number(7), -1, 1), -1);
}

// The app holds the rest of a long list, and the user took it out.
void aListWhoseRestWasTakenOutEnds() {
    for (const bool skipped : {false, true}) {
        Vita vita(1);
        int asked = 0, finished = 0;
        vita.spirc.queueEnded = [&] { asked++; };
        vita.spirc.queueFinished = [&] { finished++; };
        vita.spirc.playTracks({number(0), number(1)}, "", 1, spotivita::QueueWindow::More, false);
        vita.player->finishLoad();
        vita.spirc.endOfList();   // nobody asked
        vita.link->pass();
        CHECK(vita.plays(1));
        if (skipped) vita.spirc.nextSong();
        else vita.player->finishTrack();
        CHECK_EQ(asked, 1);
        vita.spirc.endOfList();
        vita.link->pass();
        CHECK(vita.player->idle && vita.screenPaused && !vita.screenLoads);
        CHECK_EQ(finished, 1);
        vita.spirc.playToggle();
        vita.player->finishLoad();
        CHECK(vita.plays(0));
        // Another list came first.
        vita.spirc.playTracks({number(0), number(1)}, "", 1, spotivita::QueueWindow::More, false);
        vita.player->finishLoad();
        vita.player->finishTrack();
        vita.spirc.playTracks({number(2)}, "", 0, spotivita::QueueWindow::Last, false);
        vita.spirc.endOfList();
        vita.player->finishLoad();
        vita.link->pass();
        CHECK_EQ(finished, 1);
        CHECK(!vita.screenPaused);
    }
}

// The sleep timer waits for the player to stop by itself, whatever the reason.
void aStopOnAFailureIsAnEndToo() {
    using spotivita::TrackFailureKind;
    const auto endsAfter = [](int songs, TrackFailureKind kind, int failures, bool paused) {
        Vita vita(1);
        int finished = 0;
        vita.spirc.queueFinished = [&] { finished++; };
        vita.choose(songs, 0);
        if (paused) vita.spirc.playToggle();
        for (int i = 0; i < failures; i++) vita.player->trackFailed({kind});
        CHECK(vita.player->paused && vita.screenPaused);
        return finished;
    };
    CHECK_EQ(endsAfter(1, TrackFailureKind::Unavailable, 1, false), 1);
    CHECK_EQ(endsAfter(5, TrackFailureKind::Unavailable, 3, false), 1);
    CHECK_EQ(endsAfter(5, TrackFailureKind::KeyRefused, 1, false), 1);
    CHECK_EQ(endsAfter(5, TrackFailureKind::Unavailable, 1, true), 0);   // the user stopped it
}

// Songs added by hand keep their order, whatever moves around them.
void aSongAddedAfterAMoveJoinsTheOthers() {
    // Where one more goes, once `song` has moved in 0 1 [7 8] 2 3 4.
    const auto next = [](int song, int from, int to, bool back) {
        Vita vita(5, 1);
        vita.spirc.addToQueue(number(7));
        vita.spirc.addToQueue(number(8));
        if (back) vita.spirc.prevSong();   // 1 is to come again
        CHECK_EQ(vita.spirc.editQueue(number(song), from, to), to);
        return vita.spirc.addToQueue(number(9));
    };
    CHECK_EQ(next(7, 2, 3, false), 4);   // [8 7]
    CHECK_EQ(next(8, 3, 2, false), 4);   // [8 7]
    CHECK_EQ(next(4, 6, 2, false), 5);   // [4 7 8]
    CHECK_EQ(next(4, 6, 4, false), 4);   // right behind them
    CHECK_EQ(next(1, 1, 3, true), 3);    // the same, from the other side
    CHECK_EQ(next(1, 1, 2, true), 4);    // [7 1 8]

    Vita vita(5);
    vita.spirc.addToQueue(number(7));
    vita.spirc.addToQueue(number(8));             // 0 [7 8] 1 2 3 4
    vita.spirc.editQueue(number(7), 1, 6);        // 0 [8] 1 2 3 4 7
    CHECK_EQ(vita.spirc.addToQueue(number(9)), 2);   // 0 [8 9] 1 2 3 4 7
    vita.spirc.editQueue(number(4), 6, 1);        // 0 4 [8 9] 1 2 3 7: right before them
    vita.spirc.editQueue(number(4), 1, 2);        // 0 [8 4 9] 1 2 3 7: among them
    CHECK_EQ(vita.spirc.addToQueue(number(6)), 4);
    vita.spirc.editQueue(number(8), 1, -1);
    CHECK_EQ(vita.spirc.addToQueue(number(5)), 4);
    vita.link->pass();
    CHECK(queueSent() == std::vector<int>({0, 4, 9, 6, 5, 1, 2, 3, 7}));
}

void anotherListForgetsOldRefusals() {
    Vita vita(3);
    const int before = vita.player->refusalsForgotten;
    vita.choose(3, 1);
    CHECK_EQ(vita.player->refusalsForgotten, before + 1);
}

}  // namespace

void aLinePickedPlaysFromThere() {
    {
        Vita vita(3, 1);
        vita.spirc.playToggle();
        CHECK(vita.player->paused);
        vita.spirc.playFrom(46000);
        CHECK(vita.plays(1));
        CHECK_EQ(vita.player->loads, 1);
    }
    {
        // Paused while it loads.
        Vita vita(3);
        vita.spirc.nextSong();
        vita.spirc.playToggle();
        vita.spirc.playFrom(46000);
        vita.player->finishLoad();
        CHECK(vita.plays(1));
    }
    {
        // The queue is over: the last song, from there.
        Vita vita(3, 2);
        vita.spirc.nextSong();
        vita.link->pass();
        vita.spirc.playFrom(46000);
        CHECK_EQ(vita.player->loads, 2);
        CHECK_EQ(vita.player->positionMs, 46000u);
        vita.player->finishLoad();
        CHECK(vita.plays(2));
    }
    {
        // Its key was refused: nothing is loaded, play asks for it there.
        Vita vita(3);
        spotivita::TrackFailure refused;
        refused.kind = spotivita::TrackFailureKind::KeyRefused;
        vita.player->trackFailed(refused);
        vita.link->pass();
        CHECK(vita.player->paused);
        vita.spirc.playFrom(46000);
        CHECK_EQ(vita.player->loads, 2);
        CHECK_EQ(vita.player->positionMs, 46000u);
        vita.player->finishLoad();
        CHECK(vita.plays(0));
    }
}

int main() {
    void (*const tests[])() = {anotherDeviceTakesOverAndPlayGoesOn, theLastButtonPressedDuringALoadHolds,
                               nextOnTheLastSongStops, nextTwiceBeforeTheLastSongStopsToo,
                               theButtonsStartFromTheSongOnScreenOnceTheQueueIsOver,
                               aSongThatFailsDuringAPauseStaysQuiet, aSongWhoseKeyIsRefusedIsSkipped,
                               anAccountWithoutKeysIsTold, theSongAfterAnUnplayableOneIsPrepared,
                               aSongWithOldFileIdsIsLoadedAgain, onlyTheLastOfManySkipsLoads,
                               whatIsPressedWhileASkipWaitsHolds, aSongThatEndsAsAButtonIsPressed,
                               aListSentBeforeAnySongPlays, bareFramesChangeNothing,
                               theSameSongPressedAgainGoesOnLoading, previousOnTheFirstSongAsItLoads,
                               theAccountHearsTheLastWordOnly, aRefusedLoginLetsTheSongEndAndIsTold,
                               anotherListForgetsOldRefusals, aSongAddedPlaysNext,
                               aSongAddedAtTheVeryEndComesAfterTheNext, aSongAddedToAQueueThatIsOverStarts,
                               aSongAddedWithoutAQueueIsNotTaken, aLinePickedPlaysFromThere,
                               aSongAddedBehindAnUnplayableOneIsPrepared, aShuffleForgetsWhereSongsWereAdded,
                               aSongAddedBehindItselfPlaysTwice, aSongMovesAmongThoseToCome,
                               aSongLeavesTheQueueOrComesInto, aSongAddedAfterAMoveJoinsTheOthers,
                               aListWhoseRestWasTakenOutEnds, aStopOnAFailureIsAnEndToo,
                               theSinkIsToldThatTheQueueIsOver};
    for (auto test : tests) test();
    return check_report("spirc", sizeof(tests) / sizeof(tests[0]));
}
