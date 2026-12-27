#include "SpotifyTrack.h"
#include "unistd.h"
#include "MercuryManager.h"
#include <cassert>
#include "CspotAssert.h"
#include "Logger.h"
#include "ConfigJSON.h"

// Between two looks at the file header of a track that opens.
#define STREAM_POLL_MS 20
// The same while there is no link to move it on.
#define STREAM_AWAY_MS 250

// Metadata fields are optional: nanopb leaves a missing one NULL.
static std::vector<uint8_t> bytesOf(const pb_bytes_array_t *array)
{
    if (array == nullptr) return {};
    return std::vector<uint8_t>(array->bytes, array->bytes + array->size);
}

static std::string textOf(const char *text)
{
    return text != nullptr ? std::string(text) : std::string();
}

static std::string coverUrl(const ImageGroup *group)
{
    if (group == nullptr || group->image_count == 0 || group->image == nullptr) return "";
    auto imageId = bytesOf(group->image[0].file_id);
    if (imageId.empty()) return "";
    return "https://i.scdn.co/image/" + bytesToHexString(imageId);
}

SpotifyTrack::SpotifyTrack(std::shared_ptr<MercuryManager> manager, std::shared_ptr<TrackReference> trackReference, uint32_t position_ms, bool isPaused)
{
    this->manager = manager;
    this->fileId = std::vector<uint8_t>();
    this->gid = trackReference->gid;
    this->positionBaseMs = position_ms;
    episodeInfo = {};
    trackInfo = {};

    mercuryCallback trackResponseLambda = [=](std::unique_ptr<MercuryResponse> res) {
        this->trackInformationCallback(std::move(res), position_ms, isPaused);
    };

    mercuryCallback episodeResponseLambda = [=](std::unique_ptr<MercuryResponse> res) {
        this->episodeInformationCallback(std::move(res), position_ms, isPaused);
    };

    if (trackReference->isEpisode)
    {
        this->reqSeqNum = this->manager->execute(MercuryType::GET, "hm://metadata/3/episode/" + bytesToHexString(trackReference->gid), episodeResponseLambda);
    }
    else
    {
        this->reqSeqNum = this->manager->execute(MercuryType::GET, "hm://metadata/3/track/" + bytesToHexString(trackReference->gid), trackResponseLambda);
    }
}

SpotifyTrack::~SpotifyTrack()
{
    // Each waits for a callback of this track running on the cspot thread,
    // and only drops what this track registered: a pending key retry, the
    // metadata answer and the key answers.
    this->manager->cancelRunLater(this);
    this->manager->unregisterMercuryCallback(this->reqSeqNum);
    this->manager->freeAudioKeyCallback(this);
    pb_release(Track_fields, &this->trackInfo);
    pb_release(Episode_fields, &this->episodeInfo);
}

// Index of the file to stream: the configured bitrate first, then the other
// Vorbis files from the highest down. Some tracks carry only a subset, and an
// empty fileId used to stall playback with no error.
static int pickAudioFile(const AudioFile *files, pb_size_t count, AudioFormat want)
{
    if (files == nullptr) return -1;
    const AudioFormat order[] = {want, AudioFormat_OGG_VORBIS_320,
                                 AudioFormat_OGG_VORBIS_160, AudioFormat_OGG_VORBIS_96};
    for (AudioFormat f : order)
    {
        for (int x = 0; x < count; x++)
        {
            if (files[x].format == f && files[x].file_id != nullptr) return x;
        }
    }
    return -1;
}

bool SpotifyTrack::countryListContains(char *countryList, char *country)
{
    uint16_t countryList_length = strlen(countryList);
    for (int x = 0; x + 1 < countryList_length; x += 2)
    {
        if (countryList[x] == country[0] && countryList[x + 1] == country[1])
        {
            return true;
        }
    }
    return false;
}

bool SpotifyTrack::canPlayTrack(int altIndex)
{
    if(altIndex < 0)
    {
        for (int x = 0; x < trackInfo.restriction_count; x++)
        {
            if (trackInfo.restriction[x].countries_allowed != nullptr)
            {
                return countryListContains(trackInfo.restriction[x].countries_allowed, manager->countryCode);
            }

            if (trackInfo.restriction[x].countries_forbidden != nullptr)
            {
                return !countryListContains(trackInfo.restriction[x].countries_forbidden, manager->countryCode);
            }
        }
    }
    else
    {
        for (int x = 0; x < trackInfo.alternative[altIndex].restriction_count; x++)
        {
            if (trackInfo.alternative[altIndex].restriction[x].countries_allowed != nullptr)
            {
                return countryListContains(trackInfo.alternative[altIndex].restriction[x].countries_allowed, manager->countryCode);
            }

            if (trackInfo.alternative[altIndex].restriction[x].countries_forbidden != nullptr)
            {
                return !countryListContains(trackInfo.alternative[altIndex].restriction[x].countries_forbidden, manager->countryCode);
            }
        }
    }
    return true;
}

void SpotifyTrack::fail(const spotivita::TrackFailure &failure)
{
    if (failure.kind != spotivita::TrackFailureKind::KeyRetrying)
    {
        this->lastFailure = failure;
        this->failed = true;
    }
    if (this->failureCallback != nullptr)
    {
        this->failureCallback(failure);
    }
}

void SpotifyTrack::publishInfo(const TrackInfo &simpleTrackInfo)
{
    this->info = simpleTrackInfo;
    this->hasInfo = true;
    if (trackInfoReceived != nullptr)
    {
        TrackInfo copy = simpleTrackInfo;
        trackInfoReceived(copy);
    }
}

void SpotifyTrack::trackInformationCallback(std::unique_ptr<MercuryResponse> response, uint32_t position_ms, bool isPaused)
{
    if (this->keyAttempts > 0 || this->failed)
        return;
    if (response == nullptr || response->parts.empty())
    {
        // An error status (unknown track, region lock on the metadata itself)
        // has no payload. Upstream asserted here and the app died.
        CSPOT_LOG(error, "Track metadata came back empty");
        spotivita::TrackFailure failure;
        failure.kind = spotivita::TrackFailureKind::Unavailable;
        fail(failure);
        return;
    }

    pb_release(Track_fields, &trackInfo);
    pbDecode(trackInfo, Track_fields, response->parts[0]);

    CSPOT_LOG(info, "Track name: %s", trackInfo.name != nullptr ? trackInfo.name : "?");
    CSPOT_LOG(info, "Track duration: %d", trackInfo.duration);
    CSPOT_LOG(debug, "trackInfo.restriction.size() = %d", trackInfo.restriction_count);

    auto gidBytes = bytesOf(trackInfo.gid);
    TrackInfo simpleTrackInfo = {
        .name = textOf(trackInfo.name),
        .album = textOf(trackInfo.album.name),
        .artist = trackInfo.artist_count > 0 && trackInfo.artist != nullptr ? textOf(trackInfo.artist[0].name) : "",
        .imageUrl = coverUrl(&trackInfo.album.cover_group),
        .duration = trackInfo.duration,
        .gid = bytesToHexString(gidBytes),
    };
    this->durationMs = trackInfo.duration > 0 ? static_cast<uint32_t>(trackInfo.duration) : 0;
    publishInfo(simpleTrackInfo);

    int altIndex = -1;
    bool playable = true;
    while (!canPlayTrack(altIndex))
    {
        altIndex++;
        CSPOT_LOG(info, "Trying alternative %d", altIndex);

        if (altIndex >= trackInfo.alternative_count) {
            // no alternatives for song
            CSPOT_LOG(error, "Track not playable in this country");
            playable = false;
            break;
        }
    }

    std::vector<uint8_t> trackId;
    this->fileId = std::vector<uint8_t>();

    if (!playable)
    {
    }
    else if (altIndex < 0)
    {
        trackId = bytesOf(trackInfo.gid);
        int x = pickAudioFile(trackInfo.file, trackInfo.file_count, configMan->format);
        if (x >= 0)
        {
            this->fileId = bytesOf(trackInfo.file[x].file_id);
        }
    }
    else
    {
        const Track &alt = trackInfo.alternative[altIndex];
        trackId = bytesOf(alt.gid);
        int x = pickAudioFile(alt.file, alt.file_count, configMan->format);
        if (x >= 0)
        {
            this->fileId = bytesOf(alt.file[x].file_id);
        }
    }

    if (this->fileId.empty() || trackId.empty())
    {
        // Used to ask a key for an empty file id and wait forever at 0:00.
        CSPOT_LOG(error, "No playable Vorbis file for this track");
        spotivita::TrackFailure failure;
        failure.kind = spotivita::TrackFailureKind::Unavailable;
        fail(failure);
        return;
    }

    this->requestAudioKey(this->fileId, trackId, position_ms, isPaused);
}

void SpotifyTrack::episodeInformationCallback(std::unique_ptr<MercuryResponse> response, uint32_t position_ms, bool isPaused)
{
    if (this->keyAttempts > 0 || this->failed)
        return;
    CSPOT_LOG(debug, "Got to episode");
    if (response == nullptr || response->parts.empty())
    {
        CSPOT_LOG(error, "Episode metadata came back empty");
        spotivita::TrackFailure failure;
        failure.kind = spotivita::TrackFailureKind::Unavailable;
        fail(failure);
        return;
    }
    pb_release(Episode_fields, &episodeInfo);
    pbDecode(episodeInfo, Episode_fields, response->parts[0]);

    CSPOT_LOG(info, "--- Episode name: %s", episodeInfo.name != nullptr ? episodeInfo.name : "?");

    TrackInfo simpleTrackInfo = {
        .name = textOf(episodeInfo.name),
        .album = "",
        .artist = "",
        .imageUrl = coverUrl(episodeInfo.covers),
        .duration = episodeInfo.duration,
        .gid = "",
    };
    this->durationMs = episodeInfo.duration > 0 ? static_cast<uint32_t>(episodeInfo.duration) : 0;
    publishInfo(simpleTrackInfo);

    // Episodes stay on 96 kbit/s first, as before, then any other Vorbis file.
    this->fileId = std::vector<uint8_t>();
    int x = pickAudioFile(episodeInfo.audio, episodeInfo.audio_count, AudioFormat_OGG_VORBIS_96);
    if (x >= 0)
    {
        this->fileId = bytesOf(episodeInfo.audio[x].file_id);
    }
    auto episodeId = bytesOf(episodeInfo.gid);
    if (this->fileId.empty() || episodeId.empty())
    {
        CSPOT_LOG(error, "No playable Vorbis file for this episode");
        spotivita::TrackFailure failure;
        failure.kind = spotivita::TrackFailureKind::Unavailable;
        fail(failure);
        return;
    }

    this->requestAudioKey(this->fileId, episodeId, position_ms, isPaused);
}

void SpotifyTrack::requestAudioKey(std::vector<uint8_t> fileId, std::vector<uint8_t> trackId, uint32_t position_ms, bool isPaused)
{
    this->keyTrackId = trackId;
    this->keyFailures = 0;
    sendKeyRequest();
    // The start of the file travels with the key instead of after it: a song
    // starts one round trip sooner.
    this->audioStream = std::make_unique<ChunkedAudioStream>(this->fileId, this->manager, position_ms, this->durationMs, isPaused);
    openStream();
}

// Asks for the rest of the opening as the answers arrive, so a preloaded track
// is ready to decode when the playing one ends. The player thread does the
// same work, waiting, once it takes the track.
void SpotifyTrack::openStream()
{
    if (this->failed || this->audioStream->byteStream->poll(this->positionBaseMs == 0)) return;
    this->manager->runLater(this->manager->isConnected() ? STREAM_POLL_MS : STREAM_AWAY_MS, [this]() { this->openStream(); }, this);
}

void SpotifyTrack::sendKeyRequest()
{
    if (this->failed || this->keyReady) return;
    this->keyAttempts++;
    this->audioKeyLambda = [this](bool success, std::vector<uint8_t> res) {
        this->onAudioKey(success, res);
    };
    this->manager->requestAudioKey(this->keyTrackId, this->fileId, this->audioKeyLambda, this);
}

// Runs on the cspot thread, for an answer, an error or a request that timed
// out (MercuryManager then passes kKeyTimeoutCode as the error code).
void SpotifyTrack::onAudioKey(bool success, const std::vector<uint8_t> &res)
{
    // A late answer to an earlier request of this track: already settled.
    if (this->keyReady || this->failed) return;

    if (success && res.size() >= 4 + 16)
    {
        CSPOT_LOG(info, "Successfully got audio key!");
        auto audioKey = std::vector<uint8_t>(res.begin() + 4, res.begin() + 4 + 16);
        this->keyFailures = 0;
        this->audioStream->byteStream->setKey(audioKey);
        this->keyReady = true;
        if (loadedTrackCallback != nullptr)
        {
            loadedTrackCallback();
        }
        return;
    }

    uint16_t code = spotivita::kKeyTimeoutCode;
    if (!success && res.size() >= 6)
    {
        code = ntohs(extract<uint16_t>(res, 4));
    }
    this->keyFailures++;
    uint32_t delay = spotivita::keyRetryDelayMs(this->keyFailures);
    CSPOT_LOG(error, "Audio key refused (code %d, attempt %d), %s", code, this->keyAttempts,
              delay > 0 ? "retrying" : "giving up");

    spotivita::TrackFailure failure;
    failure.code = code;
    failure.attempt = this->keyAttempts;
    failure.retryInMs = delay;
    if (delay == 0)
    {
        failure.kind = spotivita::TrackFailureKind::KeyRefused;
        fail(failure);
        return;
    }

    failure.kind = spotivita::TrackFailureKind::KeyRetrying;
    // Scheduled before the report, which must not delete this track; the
    // destructor cancels the retry.
    this->manager->runLater(delay, [this]() { this->sendKeyRequest(); }, this);
    fail(failure);
}
