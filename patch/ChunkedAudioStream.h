#ifndef CHUNKEDAUDIOSTREAM_H
#define CHUNKEDAUDIOSTREAM_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>
#include "ivorbisfile.h"
#include "MercuryManager.h"
#include "platform/WrappedSemaphore.h"
#include "ChunkedByteStream.h"
#include "PlayerSupport.h"

#define SPOTIFY_HEADER_SIZE 167
typedef std::function<void(uint8_t *, size_t)> pcmDataCallback;

// Spotivita: why startPlaybackLoop returned. None: cancelled, the player moves
// to the track that replaced it.
enum class StreamEnd : uint8_t
{
    None,
    Finished,
    OpenFailed,
    DecodeFailed
};

enum class Whence
{
    START,
    CURRENT,
    END
};

// One Vorbis stream. Only the player thread touches the decoder: the other
// threads leave a request (pause, seek, cancel) and wake it.
class ChunkedAudioStream
{
private:
    // Vorbis related
    OggVorbis_File vorbisFile;
    ov_callbacks vorbisCallbacks;
    int currentSection = 0;

    uint32_t startPositionMs;
    const uint32_t durationMs;   // 0: not known
    std::atomic<bool> paused{false};
    std::atomic<bool> cancelled{false};
    std::atomic<int64_t> seekTargetMs{-1};
    WrappedSemaphore wake;

    int openVorbis();
    void runSeek(int64_t positionMs);

public:
    // Asks for the start of the file and returns: see ChunkedByteStream::open.
    // byteStream needs its key before startPlaybackLoop.
    ChunkedAudioStream(const std::vector<uint8_t> &fileId, std::shared_ptr<MercuryManager> manager, uint32_t startPositionMs,
                       uint32_t durationMs, bool isPaused);
    ~ChunkedAudioStream();
    std::shared_ptr<ChunkedByteStream> byteStream;

    // Player thread: see ChunkedByteStream::level().
    int32_t level = spotivita::kFullLevel;
    // Player thread: each decoded block, and right before a seek runs.
    pcmDataCallback pcmCallback;
    std::function<void(uint32_t)> seekCallback;

    // Any thread.
    void setPaused(bool paused);
    void seekMs(uint32_t positionMs);
    void cancel();

    void seek(int64_t offset, Whence whence);
    StreamEnd startPlaybackLoop(uint8_t *pcmOut, size_t pcmOut_len);
};

#endif
