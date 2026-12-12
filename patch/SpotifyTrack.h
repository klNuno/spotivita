#ifndef SPOTIFYTRACK_H
#define SPOTIFYTRACK_H

#include <memory>
#include <vector>
#include <iostream>
#include "MercuryManager.h"
#include "Utils.h"
#include "MercuryResponse.h"
#include <fstream>
#include "Crypto.h"
#include <functional>
#include "ChunkedAudioStream.h"
#include "TrackReference.h"
#include "NanoPBHelper.h"
#include "PlayerSupport.h"
#include "protobuf/metadata.pb.h"
#include <cassert>
#include <atomic>

struct TrackInfo {
    std::string name;
    std::string album;
    std::string artist;
    std::string imageUrl;
    int duration;
    // Hex gid of the track, "" for an episode: the app links it to its album
    // and artists.
    std::string gid;
};

typedef std::function<void(TrackInfo&)> trackChangedCallback;

// Spotivita: every callback of a track (metadata, audio key, key retry) runs on
// the cspot thread under MercuryManager's callback lock; the destructor drops
// them and waits for one that runs. A callback must never delete its own track:
// the player hands failures to spirc through MercuryManager::runLater.
class SpotifyTrack
{
private:
    std::shared_ptr<MercuryManager> manager;
    void trackInformationCallback(std::unique_ptr<MercuryResponse> response, uint32_t position_ms, bool isPaused);
    void episodeInformationCallback(std::unique_ptr<MercuryResponse> response, uint32_t position_ms, bool isPaused);
    void requestAudioKey(std::vector<uint8_t> fileId, std::vector<uint8_t> trackId, int32_t trackDuration, uint32_t position_ms, bool isPaused);
    void sendKeyRequest();
    void onAudioKey(bool success, const std::vector<uint8_t> &res);
    void fail(const spotivita::TrackFailure &failure);
    void publishInfo(const TrackInfo &simpleTrackInfo);
    bool countryListContains(char *countryList, char *country);
    bool canPlayTrack(int altIndex);
    Track trackInfo;
    Episode episodeInfo;

    std::vector<uint8_t> fileId;
    std::vector<uint8_t> currentChunkData;
    std::vector<uint8_t> currentChunkHeader;

    // Arguments of the key request, kept for its retries.
    std::vector<uint8_t> keyTrackId;
    int32_t keyTrackDuration = 0;
    uint32_t keyPositionMs = 0;
    bool keyPaused = false;
    int keyAttempts = 0;
    int keyFailures = 0;
public:
    SpotifyTrack(std::shared_ptr<MercuryManager> manager, std::shared_ptr<TrackReference> trackRef, uint32_t position_ms, bool isPaused);
    ~SpotifyTrack();
    uint64_t reqSeqNum = -1;
    // Set by the player once it may play the track.
    std::atomic<bool> loaded = false;
    std::function<void()> loadedTrackCallback;
    std::unique_ptr<ChunkedAudioStream> audioStream;
    trackChangedCallback trackInfoReceived;
    audioKeyCallback audioKeyLambda;
    mercuryCallback responseLambda;

    // Spotivita
    std::vector<uint8_t> gid;            // queue gid this track was loaded for
    std::atomic<uint32_t> loadId{0};     // set by the player's TrackSlots
    std::atomic<bool> keyReady{false};   // key arrived and audioStream exists
    std::atomic<bool> failed{false};     // gave up: see failureCallback
    // Kept for a preloaded track, which reports it only once it plays.
    TrackInfo info;
    std::atomic<bool> hasInfo{false};
    // Decoder progress, for the gapless preload (player thread).
    std::atomic<uint32_t> durationMs{0};
    std::atomic<uint32_t> positionBaseMs{0};
    std::atomic<uint64_t> pcmBytes{0};
    std::atomic<bool> nearEndSent{false};
    // Key retries and failures, on the cspot thread. Must not delete the track.
    std::function<void(const spotivita::TrackFailure &)> failureCallback;
    // The failure that made `failed` true (cspot thread).
    spotivita::TrackFailure lastFailure;
};


#endif
