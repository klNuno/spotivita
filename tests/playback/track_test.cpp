// The real Player and SpotifyTrack, between a link and a decoder held by the
// test: which song loads, which one is prepared, and what a refusal does.
#include <chrono>  // NOLINT
#include <functional>
#include <memory>
#include <thread>  // NOLINT
#include <vector>

#include "../check.h"
#include "ConfigJSON.h"
#include "Player.h"
#include "SongFiles.h"

std::shared_ptr<ConfigJSON> configMan = std::make_shared<ConfigJSON>();

namespace {

struct Silence : AudioSink {
    Silence() { softwareVolumeControl = false; }
    std::atomic<int> sample{0};   // the first one of the last block
    void feedPCMFrames(const uint8_t *pcm, size_t) override { sample = pcm[0] | pcm[1] << 8; }
};

// A song in the catalogue.
struct Song {
    pb_bytes_array_t gid = {1, {9}};
    pb_bytes_array_t fileId = {1, {32}};
    AudioFile file = {&fileId, AudioFormat_OGG_VORBIS_320};
    Track track = {};

    Song() {
        track.gid = &gid;
        track.duration = 200000;
        track.file_count = 1;
        track.file = &file;
        Wire::track = track;
    }
};

struct Vita {
    Song song;
    std::shared_ptr<MercuryManager> link = std::make_shared<MercuryManager>();
    std::shared_ptr<Silence> sink = std::make_shared<Silence>();
    Player player{link, sink};
    int started = 0, ended = 0, advanced = 0, unplayable = 0;
    std::vector<spotivita::TrackFailure> failures;

    Vita() {
        for (uint8_t i = 1; i < 10; i++) spotivita::songFiles().forget({i});   // of the test before
        ChunkedAudioStream::opened = 0;
        ChunkedAudioStream::last = nullptr;
        ChunkedAudioStream::decodeMs = 0;
        ChunkedAudioStream::ends = StreamEnd::None;
        player.endOfFileCallback = [this]() { ended++; };
        player.trackAdvanced = [this](const std::vector<uint8_t> &, const TrackInfo &, bool) { advanced++; };
        player.trackFailed = [this](const spotivita::TrackFailure &failure) { failures.push_back(failure); };
        player.preloadFailed = [this](const std::vector<uint8_t> &gid) { unplayable = gid.back(); };
        CHECK(until([this]() { return player.isRunning.load(); }));
    }
    ~Vita() { player.stop(); }

    static std::shared_ptr<TrackReference> songNumber(uint8_t number) {
        auto reference = std::make_shared<TrackReference>();
        reference->gid = {number};
        return reference;
    }
    void load(uint8_t number, uint32_t positionMs = 0) {
        link->runLater(0, [this, number, positionMs]() {
            std::function<void()> loaded = [this]() { started++; };
            player.handleLoad(songNumber(number), loaded, positionMs, false);
        }, this);
        link->pass();
    }
    // On the cspot thread, like the load.
    void prepare(uint8_t number) {
        link->runLater(0, [this, number]() { player.preload(songNumber(number)); }, this);
        link->pass();
    }
    // Song `number` loads and decodes.
    void play(uint8_t number) {
        load(number);
        link->answerMetadata();
        link->giveKeys();
        CHECK(until([this]() { return !player.isIdle(); }));
    }
    // Whether Spotify's answer about the song leads to its file.
    bool playable() {
        Wire::track = song.track;
        load(2);
        link->answerMetadata();
        link->pass();
        return link->keyWanted() && failures.empty();
    }
    // The player thread works meanwhile.
    bool until(const std::function<bool()> &done) {
        for (int i = 0; i < 5000; i++) {
            link->pass();
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    void refuseEveryKey(uint16_t code) {
        for (int i = 0; i < 20 && link->keyWanted(); i++) {
            link->refuseKeys(code);
            link->pass(15000);
        }
        CHECK(!link->keyWanted());
    }
};

void aPreparationThatFailedIsForgotten() {
    Vita vita;
    vita.play(1);
    vita.prepare(2);
    vita.link->answerMetadata();
    vita.refuseEveryKey(2);

    // Keys come again by the time the song is due.
    vita.load(2);
    vita.link->answerMetadata();
    vita.link->giveKeys();
    vita.link->pass();
    CHECK(vita.failures.empty());
    CHECK_EQ(vita.started, 2);
}

void aPreparationWhoseFileDoesNotOpenIsNotPlayed() {
    Vita vita;
    vita.play(1);
    vita.prepare(2);
    vita.link->answerMetadata();
    vita.link->giveKeys();
    ChunkedAudioStream::last->byteStream->broken = true;

    ChunkedAudioStream::ends = StreamEnd::Finished;
    CHECK(vita.until([&]() { return vita.ended + vita.advanced > 0; }));
    CHECK_EQ(vita.ended, 1);
    vita.play(2);
    CHECK_EQ(ChunkedAudioStream::opened.load(), 3);
    CHECK(vita.failures.empty());
}

char france[] = "DEFR", germany[] = "DE", premium[] = "premium", freeAccounts[] = "free";
char *premiumOnly[] = {premium}, *freeOnly[] = {freeAccounts};

void aSongPlaysWhileTheCountryIsUnknown() {
    Restriction germanyOnly = {germany, nullptr, 0, nullptr};
    {
        Vita vita;
        vita.song.track.restriction_count = 1;
        vita.song.track.restriction = &germanyOnly;
        CHECK(!vita.playable());
    }
    Vita vita;
    vita.link->countryCode[0] = vita.link->countryCode[1] = 0;
    vita.song.track.restriction_count = 1;
    vita.song.track.restriction = &germanyOnly;
    CHECK(vita.playable());
}

void aSongWithoutAFileTriesItsAlternatives() {
    Vita vita;
    pb_bytes_array_t gid = {1, {5}}, fileId = {1, {51}};
    AudioFile file = {&fileId, AudioFormat_OGG_VORBIS_160};
    Track others[2] = {};   // the first one has no file either
    others[1].gid = &gid;
    others[1].file_count = 1;
    others[1].file = &file;
    vita.song.track.file_count = 0;
    vita.song.track.alternative_count = 2;
    vita.song.track.alternative = others;
    CHECK(vita.playable());
    CHECK(vita.link->keyTrack == std::vector<uint8_t>{5});
    CHECK(vita.link->keyFile == std::vector<uint8_t>{51});
}

void everyRestrictionOfTheAccountCounts() {
    Restriction rules[2] = {{france, nullptr, 1, premiumOnly}, {nullptr, france, 1, premiumOnly}};
    {
        Vita vita;
        vita.song.track.restriction_count = 2;
        vita.song.track.restriction = rules;
        CHECK(!vita.playable());
    }
    // One that is about the accounts that do not pay.
    rules[0] = {germany, nullptr, 1, freeOnly};
    rules[1] = {france, nullptr, 1, premiumOnly};
    Vita vita;
    vita.song.track.restriction_count = 2;
    vita.song.track.restriction = rules;
    CHECK(vita.playable());
}

// Code 1: asked again, Spotify says the same.
void aRefusedKeyIsAskedTwiceAndNoMore() {
    Vita vita;
    vita.load(1);
    vita.link->answerMetadata();
    vita.link->refuseKeys(1);
    vita.link->pass(999);
    CHECK_EQ(vita.link->keysAsked, 1);
    vita.link->pass(1);
    CHECK_EQ(vita.link->keysAsked, 2);
    vita.link->refuseKeys(1);
    vita.link->pass(60000);
    CHECK_EQ(vita.link->keysAsked, 2);
    CHECK(!vita.failures.empty() && vita.failures.back().kind == spotivita::TrackFailureKind::KeyDenied);

    // Code 2 is a queue to wait in: five retries, as before.
    Vita throttled;
    throttled.load(1);
    throttled.link->answerMetadata();
    throttled.refuseEveryKey(2);
    CHECK_EQ(throttled.link->keysAsked, 6);
    CHECK(throttled.failures.back().kind == spotivita::TrackFailureKind::KeyRefused);
}

// Too many requests, whichever song they were for: a skip does not start over.
void theNextSongWaitsForTheSameRest() {
    Vita vita;
    vita.load(1);
    vita.link->answerMetadata();
    vita.link->refuseKeys(2);
    vita.link->pass(1000);
    vita.link->refuseKeys(2);   // 3 s this time
    vita.link->pass();
    CHECK_EQ(vita.link->keysAsked, 2);

    vita.failures.clear();
    vita.load(2);
    vita.link->answerMetadata();
    vita.link->pass();
    vita.link->pass();   // told on the one after
    CHECK_EQ(vita.link->keysAsked, 2);
    CHECK_EQ(vita.failures.size(), 1u);
    CHECK(vita.failures[0].kind == spotivita::TrackFailureKind::KeyRetrying);
    CHECK_EQ(vita.failures[0].code, 2);
    CHECK(vita.failures[0].retryInMs > 2900);
    vita.link->pass(2999);
    CHECK_EQ(vita.link->keysAsked, 2);
    vita.link->pass(1);
    CHECK_EQ(vita.link->keysAsked, 3);
    vita.link->giveKeys();
    CHECK_EQ(vita.started, 1);

    // Given one, the next song asks at once.
    vita.load(3);
    vita.link->answerMetadata();
    CHECK_EQ(vita.link->keysAsked, 4);
}

// A song whose key was kept needs none: it plays while the others wait.
void aSongWithItsKeyPlaysDuringTheRest() {
    Vita vita;
    vita.play(1);
    vita.load(2);
    vita.link->answerMetadata();
    vita.link->refuseKeys(2);
    const int asked = vita.link->keysAsked, started = vita.started;
    vita.load(1);
    vita.link->pass();
    CHECK_EQ(vita.started, started + 1);
    CHECK_EQ(vita.link->keysAsked, asked);

    // One whose file alone is known waits, and says so.
    vita.failures.clear();
    vita.load(2);
    vita.link->pass();
    vita.link->pass();
    CHECK_EQ(vita.link->keysAsked, asked);
    CHECK(!vita.failures.empty() && vita.failures.back().kind == spotivita::TrackFailureKind::KeyRetrying);
}

void aKeyRefusedAheadIsNotAskedAgain() {
    Vita vita;
    vita.play(1);
    vita.prepare(2);
    vita.link->answerMetadata();
    vita.refuseEveryKey(1);
    CHECK_EQ(vita.link->keysAsked, 3);
    CHECK_EQ(vita.unplayable, 2);
    vita.prepare(3);   // the one after it, meanwhile
    vita.link->answerMetadata();
    const int asked = vita.link->keysAsked;

    vita.load(2);
    vita.link->answerMetadata();
    vita.link->pass();
    CHECK_EQ(vita.link->keysAsked, asked);
    CHECK_EQ(vita.failures.size(), 1u);

    vita.load(2);   // play, pressed on it
    vita.link->answerMetadata();
    CHECK_EQ(vita.link->keysAsked, asked + 1);

    // Another list, and later this song again: that refusal is an old story.
    Vita later;
    later.play(1);
    later.prepare(2);
    later.link->answerMetadata();
    later.refuseEveryKey(1);
    later.player.forgetRefusals();
    const int before = later.link->keysAsked;
    later.load(2);
    later.link->answerMetadata();
    CHECK_EQ(later.link->keysAsked, before + 1);
    CHECK(later.failures.empty());
}

void theNextSongIsPreparedEarlyWithoutItsKey() {
    Vita vita;
    uint8_t next = 2;
    vita.player.preloadCallback = [&]() { vita.player.preload(Vita::songNumber(next)); };
    vita.play(1);
    auto decode = [&](int ms) {
        ChunkedAudioStream::decodeMs = ms;
        CHECK(vita.until([]() { return ChunkedAudioStream::decodeMs == 0; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        vita.link->pass();
        vita.link->answerMetadata();
    };
    // The song that plays comes first.
    ChunkedByteStream::fed = false;
    decode(3000);
    CHECK_EQ(vita.link->metadataAsked, 1);
    ChunkedByteStream::fed = true;
    decode(100);
    CHECK_EQ(vita.link->metadataAsked, 2);
    CHECK_EQ(ChunkedAudioStream::opened.load(), 2);
    CHECK_EQ(vita.link->keysAsked, 1);
    decode(5000);
    CHECK_EQ(vita.link->keysAsked, 1);
    decode(2500);
    CHECK_EQ(vita.link->keysAsked, 2);
    CHECK_EQ(ChunkedAudioStream::opened.load(), 2);
    vita.link->giveKeys();
    ChunkedAudioStream::ends = StreamEnd::Finished;
    CHECK(vita.until([&]() { return vita.advanced == 1; }));

    // A skip before that asks the key at once, and only the key.
    next = 4;
    vita.play(3);
    decode(2500);
    const int keys = vita.link->keysAsked, asked = vita.link->metadataAsked;
    CHECK(!vita.link->keyWanted());
    vita.load(4);
    CHECK_EQ(vita.link->keysAsked, keys + 1);
    CHECK_EQ(vita.link->metadataAsked, asked);
    vita.link->giveKeys();
    CHECK_EQ(vita.started, 3);
}

void aLostAnswerAboutASongIsAskedForAgain() {
    Vita vita;
    auto wait = [&](int seconds) {
        for (int i = 0; i < seconds * 10; i++) vita.link->pass(100);
    };
    vita.load(1);
    vita.link->silent = true;   // the Wi-Fi, for everything
    wait(12);
    CHECK_EQ(vita.link->metadataAsked, 1);
    vita.link->silent = false;
    vita.load(1);
    wait(7);
    CHECK_EQ(vita.link->metadataAsked, 2);
    wait(2);
    CHECK_EQ(vita.link->metadataAsked, 3);
    vita.link->answerMetadata();
    vita.link->giveKeys();
    CHECK_EQ(vita.started, 1);
    wait(20);
    CHECK_EQ(vita.link->metadataAsked, 3);
    CHECK(vita.failures.empty());

    vita.load(2);
    wait(18);
    CHECK_EQ(vita.link->metadataAsked, 5);
    CHECK_EQ(vita.failures.size(), 1u);
    CHECK(vita.failures.back().kind == spotivita::TrackFailureKind::StreamFailed);
}

// The ranges asked before it come first: at 100 kb/s they take 20 s.
void aSlowLinkIsNotALostAnswer() {
    Vita vita;
    auto wait = [&](int seconds, bool audio) {
        for (int i = 0; i < seconds * 10; i++) {
            if (audio) vita.link->hearAudio();
            vita.link->pass(100);
        }
    };
    vita.load(1);
    wait(20, true);
    CHECK_EQ(vita.link->metadataAsked, 1);
    wait(6, false);
    CHECK_EQ(vita.link->metadataAsked, 1);
    vita.link->answerMetadata();
    vita.link->giveKeys();
    CHECK_EQ(vita.started, 1);
    CHECK(vita.failures.empty());

    // The song that plays loads for minutes: a lost answer shows all the same.
    vita.load(2);
    wait(45, true);
    CHECK_EQ(vita.link->metadataAsked, 3);

    // The end of the last song comes, then nothing at all.
    vita.load(3);
    vita.link->talks = false;
    wait(1, true);
    wait(7, false);
    CHECK_EQ(vita.link->metadataAsked, 4);
    wait(3, false);
    CHECK_EQ(vita.link->metadataAsked, 5);
}

void theStatusOfTheAnswerCounts() {
    Vita vita;
    vita.load(1);
    vita.link->answerMetadata(429);
    CHECK(vita.failures.empty());
    CHECK_EQ(vita.link->metadataAsked, 1);   // not at once
    vita.link->pass(1000);
    CHECK_EQ(vita.link->metadataAsked, 2);
    vita.link->answerMetadata(503);
    vita.link->pass(1000);
    CHECK_EQ(vita.link->metadataAsked, 2);
    vita.link->pass(2000);
    vita.link->answerMetadata();
    CHECK(vita.link->keyWanted());
    CHECK(vita.failures.empty());

    vita.load(2);
    for (int i = 0; i < 5; i++) {
        vita.link->answerMetadata(500);
        vita.link->pass(3000);
    }
    CHECK_EQ(vita.link->metadataAsked, 3 + 3);
    CHECK(vita.failures.size() == 1 && vita.failures.back().kind == spotivita::TrackFailureKind::StreamFailed);

    vita.load(3);
    vita.link->answerMetadata(404);
    vita.link->pass(9000);
    CHECK_EQ(vita.link->metadataAsked, 6 + 1);
    CHECK(vita.failures.size() == 2 && vita.failures.back().kind == spotivita::TrackFailureKind::Unavailable);
}

spotivita::SongFiles listed() {
    spotivita::SongFiles song;
    song.name = "From a list";
    song.durationMs = 180000;
    song.files = {{{96}, {160}, {}}};
    return song;
}

void aSongOfAListStartsWithoutAQuestion() {
    Vita vita;
    std::string title;
    vita.player.trackChanged = [&](TrackInfo &info) { title = info.name; };
    spotivita::songFiles().remember({2}, listed());
    vita.load(2);
    CHECK_EQ(vita.link->metadataAsked, 0);
    CHECK_EQ(vita.link->keysAsked, 1);
    CHECK(vita.link->keyTrack == std::vector<uint8_t>{2});
    CHECK(vita.link->keyFile == std::vector<uint8_t>{160});   // it has no 320
    CHECK_EQ(title, "From a list");
    vita.link->giveKeys();
    CHECK_EQ(vita.started, 1);

    // The same, prepared.
    spotivita::songFiles().remember({3}, listed());
    vita.prepare(3);
    vita.link->giveKeys();
    title.clear();
    vita.load(3);
    CHECK_EQ(title, "From a list");
    CHECK_EQ(vita.started, 2);
    CHECK_EQ(vita.link->metadataAsked, 0);
    CHECK_EQ(vita.link->keysAsked, 2);
}

void aSongPlayedAgainAsksNothing() {
    Vita vita;
    vita.play(9);
    CHECK_EQ(vita.link->metadataAsked + vita.link->keysAsked, 2);
    vita.load(9);
    CHECK_EQ(vita.started, 2);
    vita.prepare(9);   // repeat one
    ChunkedAudioStream::ends = StreamEnd::Finished;
    CHECK(vita.until([&]() { return vita.advanced == 1; }));
    CHECK_EQ(vita.link->metadataAsked + vita.link->keysAsked, 2);

    // At another quality it is another file, with another key.
    pb_bytes_array_t small = {1, {96}};
    AudioFile files[2] = {vita.song.file, {&small, AudioFormat_OGG_VORBIS_96}};
    Wire::track.file_count = 2;
    Wire::track.file = files;
    vita.play(8);
    configMan->format = AudioFormat_OGG_VORBIS_96;
    vita.load(8);
    configMan->format = AudioFormat_OGG_VORBIS_320;
    CHECK(vita.link->keyWanted() && vita.link->keyFile == std::vector<uint8_t>{96});

    // The country is looked at each time.
    Restriction here = {france, nullptr, 0, nullptr};
    Wire::track = vita.song.track;
    Wire::track.restriction_count = 1;
    Wire::track.restriction = &here;
    const int before = vita.link->metadataAsked;
    vita.play(7);
    vita.load(7);
    CHECK_EQ(vita.link->metadataAsked, before + 2);
}

// Its key is known: only its sound is left to load.
void aSongPreparedWithItsKeyIsFilled() {
    Vita vita;
    vita.play(9);
    vita.player.preloadCallback = [&]() { vita.player.preload(Vita::songNumber(9)); };
    ChunkedAudioStream::last = nullptr;
    ChunkedAudioStream::decodeMs = 3000;
    CHECK(vita.until([]() { return ChunkedAudioStream::last != nullptr; }));
    CHECK(ChunkedAudioStream::last->byteStream->filled);
}

void oldFileIdsAreAskedForAgain() {
    Vita vita;
    // No key opens that file.
    spotivita::songFiles().remember({2}, listed());
    vita.load(2);
    vita.link->refuseKeys(1);
    CHECK_EQ(vita.link->metadataAsked, 1);
    vita.link->answerMetadata();
    CHECK(vita.link->keyFile == std::vector<uint8_t>{32});
    vita.link->giveKeys();
    CHECK_EQ(vita.started, 1);
    CHECK(vita.failures.empty());

    // The file is gone.
    spotivita::songFiles().remember({3}, listed());
    vita.load(3);
    vita.link->giveKeys();
    ChunkedAudioStream::ends = StreamEnd::OpenFailed;
    CHECK(vita.until([&]() { return !vita.failures.empty(); }));
    CHECK(vita.failures.back().oldIds);
    vita.load(3);
    CHECK_EQ(vita.link->metadataAsked, 2);
    vita.link->answerMetadata();
    vita.link->giveKeys();
    ChunkedAudioStream::ends = StreamEnd::OpenFailed;
    CHECK(vita.until([&]() { return vita.failures.size() == 2; }));
    CHECK(!vita.failures.back().oldIds);   // it is no longer their fault

    // Gone while it was prepared.
    spotivita::songFiles().remember({4}, listed());
    vita.prepare(4);
    ChunkedAudioStream::last->byteStream->broken = true;
    vita.load(4);
    CHECK_EQ(vita.link->metadataAsked, 3);
}

void aLoudSongIsLoweredWhenAsked() {
    Vita vita;
    vita.play(1);
    ChunkedAudioStream::last->level = spotivita::kFullLevel / 2;
    auto heard = [&]() {
        ChunkedAudioStream::decodeMs = 1;
        CHECK(vita.until([]() { return ChunkedAudioStream::decodeMs == 0; }));
        return vita.sink->sample.load();
    };
    CHECK_EQ(heard(), 0x2020);
    configMan->levelLoudness = true;
    CHECK_EQ(heard(), 0x1010);
    configMan->levelLoudness = false;
}

}  // namespace

int main() {
    void (*const tests[])() = {
        aPreparationThatFailedIsForgotten,
        aPreparationWhoseFileDoesNotOpenIsNotPlayed,
        aSongPlaysWhileTheCountryIsUnknown,
        aSongWithoutAFileTriesItsAlternatives,
        everyRestrictionOfTheAccountCounts,
        aRefusedKeyIsAskedTwiceAndNoMore,
        theNextSongWaitsForTheSameRest,
        aSongWithItsKeyPlaysDuringTheRest,
        aKeyRefusedAheadIsNotAskedAgain,
        theNextSongIsPreparedEarlyWithoutItsKey,
        aLostAnswerAboutASongIsAskedForAgain,
        aSlowLinkIsNotALostAnswer,
        theStatusOfTheAnswerCounts,
        aSongOfAListStartsWithoutAQuestion,
        aSongPlayedAgainAsksNothing,
        aSongPreparedWithItsKeyIsFilled,
        oldFileIdsAreAskedForAgain,
        aLoudSongIsLoweredWhenAsked,
    };
    for (auto test : tests) test();
    return check_report("track_test", sizeof(tests) / sizeof(tests[0]));
}
