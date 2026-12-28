#include "ChunkedAudioStream.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include "Logger.h"

// Decode errors in a row before the stream counts as broken.
#define MAX_DECODE_ERRORS 50
// A shorter song is opened by its end.
#define KNOWN_DURATION_MS 1000

static size_t vorbisReadCb(void *ptr, size_t size, size_t nmemb, ChunkedAudioStream *self)
{
    size_t readSize = 0;
    while (readSize < nmemb * size && self->byteStream->position() < self->byteStream->size()) {
        size_t n = self->byteStream->read((uint8_t *) ptr + readSize, (size * nmemb) - readSize);
        if (n == 0) {
            errno = EIO;   // lost for good or skipped: the decoder would take a short read for the end of the file
            break;
        }
        readSize += n;
    }
    return readSize;
}
static int vorbisCloseCb(ChunkedAudioStream *self)
{
    return 0;
}

static int vorbisSeekCb(ChunkedAudioStream *self, int64_t offset, int whence)
{
    if (whence == 0)
    {
        offset += SPOTIFY_HEADER_SIZE;
    }

    static constexpr std::array<Whence, 3> seekDirections{
        Whence::START, Whence::CURRENT, Whence::END};

    self->seek(offset, seekDirections.at(static_cast<size_t>(whence)));
    return 0;
}

static long vorbisTellCb(ChunkedAudioStream *self)
{
    return static_cast<long>(self->byteStream->position());
}

ChunkedAudioStream::~ChunkedAudioStream()
{
}

ChunkedAudioStream::ChunkedAudioStream(const std::vector<uint8_t> &fileId, std::shared_ptr<MercuryManager> manager, uint32_t startPositionMs,
                                       uint32_t durationMs, bool isPaused)
    : durationMs(durationMs > KNOWN_DURATION_MS ? durationMs : 0)
{
    this->startPositionMs = startPositionMs;
    this->paused = isPaused;
    this->byteStream = std::make_shared<ChunkedByteStream>(manager);
    this->byteStream->setFileId(fileId);
    this->byteStream->setReadsEnd(this->durationMs == 0);
    this->byteStream->setStart(startPositionMs, this->durationMs);
    this->byteStream->open();
    vorbisFile = { };
    vorbisCallbacks =
        {
            (decltype(ov_callbacks::read_func)) & vorbisReadCb,
            (decltype(ov_callbacks::seek_func)) & vorbisSeekCb,
            (decltype(ov_callbacks::close_func)) & vorbisCloseCb,
            (decltype(ov_callbacks::tell_func)) & vorbisTellCb,
        };
}

void ChunkedAudioStream::setPaused(bool paused)
{
    this->paused = paused;
    wake.give();
}

// Upstream ran the seek here, on the caller's thread: the cspot thread then
// waited for the decoder and for the download, and every control with it.
void ChunkedAudioStream::seekMs(uint32_t positionMs)
{
    seekTargetMs = positionMs;
    wake.give();
}

void ChunkedAudioStream::cancel()
{
    cancelled = true;
    byteStream->abort();
    wake.give();
}

void ChunkedAudioStream::runSeek(int64_t positionMs)
{
    if (seekCallback != nullptr) seekCallback(static_cast<uint32_t>(positionMs));
    byteStream->setEnableLoadAhead(false);
    const int64_t length = ov_time_total(&vorbisFile, -1);   // none after a jump that failed: ov_time_seek finds it again
    int r = ov_time_seek(&vorbisFile, length > 0 ? std::min(positionMs, length) : positionMs);
    byteStream->setEnableLoadAhead(true);
    if (r != 0 && !cancelled) CSPOT_LOG(error, "Seek to %d ms failed (%d)", static_cast<int>(positionMs), r);
}

// The usual opening reads the end of the file to learn how long the song is:
// one more answer to wait for before the music. Spotify said it already.
int ChunkedAudioStream::openVorbis()
{
    if (durationMs == 0) return ov_open_callbacks(this, &vorbisFile, NULL, 0, vorbisCallbacks);
    const auto end = static_cast<int64_t>(byteStream->size()) - SPOTIFY_HEADER_SIZE;
    return ov_open_known(this, &vorbisFile, end, durationMs, vorbisCallbacks);
}

StreamEnd ChunkedAudioStream::startPlaybackLoop(uint8_t *pcmOut, size_t pcmOut_len)
{
    byteStream->setEnableLoadAhead(false);
    // A header chunk that kept failing leaves no file size: nothing to open.
    int r = OV_EREAD;
    if (byteStream->waitReady())
    {
        level = byteStream->level();
        r = openVorbis();
    }
    if (r != 0)
    {
        if (cancelled) return StreamEnd::None;
        // Unreadable stream: end it instead of looping on ov_read errors
        // forever. The player reports it; spirc skips it or stops.
        CSPOT_LOG(error, "Could not open the stream (%d)", r);
        return StreamEnd::OpenFailed;
    }
    if (this->startPositionMs != 0 && seekTargetMs < 0)
    {
        ov_time_seek(&vorbisFile, startPositionMs);
    }
    byteStream->setEnableLoadAhead(true);

    StreamEnd end = StreamEnd::None;
    int errors = 0;
    while (end == StreamEnd::None && !cancelled)
    {
        const int64_t target = seekTargetMs.exchange(-1);
        if (target >= 0)
        {
            runSeek(target);
            continue;
        }
        if (paused)
        {
            wake.twait(1000);
            continue;
        }

        long ret = ov_read(&vorbisFile, (char *)&pcmOut[0], pcmOut_len, &currentSection);
        // Asked meanwhile: this block belongs to what the user just left.
        if (cancelled || seekTargetMs >= 0) continue;
        if (byteStream->lost())
        {
            CSPOT_LOG(error, "The stream lost a part of the file");
            end = StreamEnd::DecodeFailed;
        }
        else if (ret == 0)
        {
            CSPOT_LOG(info, "EOL");
            end = StreamEnd::Finished;
        }
        else if (ret < 0)
        {
            // A hole after a lost chunk is recoverable; a stream that only
            // errors is not, so give up on it after a while.
            CSPOT_LOG(error, "An error has occured in the stream (%ld)", ret);
            if (++errors >= MAX_DECODE_ERRORS) end = StreamEnd::DecodeFailed;
        }
        else
        {
            errors = 0;
            pcmCallback(pcmOut, ret);
        }
    }
    ov_clear(&vorbisFile);
    CSPOT_LOG(debug, "Track finished");
    return end;
}

void ChunkedAudioStream::seek(int64_t offset, Whence whence)
{
    if (whence == Whence::CURRENT) offset += byteStream->position();
    if (whence == Whence::END) offset += byteStream->size();
    byteStream->seek(static_cast<size_t>(offset));
}
