#ifndef SPOTIFYTRACK_H
#define SPOTIFYTRACK_H

#include <memory>
#include <vector>
#include "MercuryManager.h"
#include "Utils.h"
#include "MercuryResponse.h"
#include "Crypto.h"
#include <functional>
#include "ChunkedAudioStream.h"
#include "TrackReference.h"
#include "NanoPBHelper.h"
#include "PlayerSupport.h"
#include "SongFiles.h"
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
    void askMetadata();
    void watchMetadata();
    void failWithoutMetadata();
    uint64_t metadataAskedMs = 0;   // 0: nothing is awaited
    uint64_t metadataQuietMs = 0;   // then, or when audio came since
    uint32_t metadataPackets = 0;
    int metadataFailures = 0;       // requests lost or refused for now
    void requestAudioKey(std::vector<uint8_t> fileId, std::vector<uint8_t> trackId, uint32_t position_ms, bool isPaused);
    void takeKey(const std::vector<uint8_t> &key);
    void sendKeyRequest();
    void retryKey(uint16_t code, uint32_t delayMs);
    void openStream();
    void onAudioKey(bool success, const std::vector<uint8_t> &res);
    void fail(const spotivita::TrackFailure &failure);
    void publishInfo(const TrackInfo &simpleTrackInfo);
    Track trackInfo;
    Episode episodeInfo;

    std::vector<uint8_t> fileId;
    std::vector<uint8_t> currentChunkData;
    std::vector<uint8_t> currentChunkHeader;

    // Arguments of the load, for the metadata when it is asked for later.
    const bool isEpisode;
    const uint32_t startPositionMs;
    const bool startPaused;

    // Argument of the key request, kept for its retries.
    std::vector<uint8_t> keyTrackId;
    bool keyHeld;
    int keyAttempts = 0;
    int keyFailures = 0;
    int keyRefusals = 0;   // with kKeyRefusedCode
public:
    SpotifyTrack(std::shared_ptr<MercuryManager> manager, std::shared_ptr<TrackReference> trackRef, uint32_t position_ms, bool isPaused,
                 bool holdKey = false);
    ~SpotifyTrack();
    // Asks for the key that `holdKey` left out (cspot thread).
    void askKey();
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
    std::atomic<bool> keyReady{false};   // audioStream has its key
    std::atomic<bool> failed{false};     // gave up: see failureCallback
    // Kept for a preloaded track, which reports it only once it plays.
    TrackInfo info;
    std::atomic<bool> hasInfo{false};
    // Started on file ids known from before (songFiles()).
    std::atomic<bool> oldIds{false};
    // Decoder progress, for the gapless preload (player thread).
    std::atomic<uint32_t> durationMs{0};
    std::atomic<uint32_t> positionBaseMs{0};
    std::atomic<uint64_t> pcmBytes{0};
    std::atomic<int> preloadAsked{0};        // 1: the next song without its key, 2: with it
    std::atomic<uint64_t> preloadSince{0};   // pcmBytes when the queue changed
    // Key retries and failures, on the cspot thread. Must not delete the track.
    std::function<void(const spotivita::TrackFailure &)> failureCallback;
};


#endif
