// The real SpircController and PlayerState, with a player and a link held by
// the test: what the buttons and the other devices of the account do.
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../check.h"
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

    explicit Vita(int songs = 0, int index = 0) {
        Wire::sent = {};
        spirc.setEventHandler([this](CSpotEvent &event) {
            if (event.eventType == CSpotEventType::PLAY_PAUSE) screenPaused = std::get<bool>(event.data);
            if (event.eventType == CSpotEventType::LOAD) screenLoads = true;
            if (event.eventType == CSpotEventType::PLAYBACK_START) screenLoads = false;
        });
        if (songs == 0) return;
        std::vector<std::string> uris;
        for (int i = 0; i < songs; i++) uris.push_back("spotify:track:000000000000000000000" + std::to_string(i));
        spirc.playTracks(uris, "", index);
        player->finishLoad();
        CHECK(plays(index));
    }
    ~Vita() { pb_release(Frame_fields, &Wire::incoming); }

    int song() const { return player->gid.empty() ? -1 : player->gid.back(); }
    // Song `index` is loaded and heard, and everyone was told so.
    bool plays(int index) const {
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
    CHECK_EQ(empty.player->loads, 0);
    CHECK(!Wire::sent.device_state.is_active);   // with nothing to play, the phone goes on

    // A list without a name is still a list.
    Vita vita(3);
    Vita::oneSongFromThePhone();
    vita.phone(MessageType_kMessageTypeLoad);
    vita.player->finishLoad();
    CHECK(vita.plays(7));
}

}  // namespace

int main() {
    void (*const tests[])() = {anotherDeviceTakesOverAndPlayGoesOn, theLastButtonPressedDuringALoadHolds,
                               nextOnTheLastSongStops, nextTwiceBeforeTheLastSongStopsToo,
                               theButtonsStartFromTheSongOnScreenOnceTheQueueIsOver,
                               aSongThatFailsDuringAPauseStaysQuiet, aSongThatEndsAsAButtonIsPressed,
                               aListSentBeforeAnySongPlays, bareFramesChangeNothing};
    for (auto test : tests) test();
    return check_report("spirc", 9);
}
