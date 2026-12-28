#include "SpotifyTrack.h"
#include "unistd.h"
#include <algorithm>
#include "MercuryManager.h"
#include <cassert>
#include "CspotAssert.h"
#include "Logger.h"
#include "ConfigJSON.h"

// Between two looks at the file header of a track that opens.
#define STREAM_POLL_MS 20
// The same while there is no link to move it on.
#define STREAM_AWAY_MS 250

// A metadata request with no answer on a link that talks is asked again, then
// given up. A refused one waits longer each time.
#define METADATA_POLL_MS 500
#define METADATA_TIMEOUT_MS 8000
// A slow link has the audio asked before it to send first, two ranges. That
// audio may be of a song that goes on loading: no longer than this.
#define METADATA_SLOW_MS 20000
#define METADATA_LOSSES 2
#define METADATA_PAUSE_MS 1000
#define METADATA_REFUSALS 3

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

SpotifyTrack::SpotifyTrack(std::shared_ptr<MercuryManager> manager, std::shared_ptr<TrackReference> trackReference, uint32_t position_ms, bool isPaused, bool holdKey)
    : isEpisode(trackReference->isEpisode), startPositionMs(position_ms), startPaused(isPaused), keyHeld(holdKey)
{
    this->manager = manager;
    this->fileId = std::vector<uint8_t>();
    this->gid = trackReference->gid;
    this->positionBaseMs = position_ms;
    episodeInfo = {};
    trackInfo = {};

    spotivita::SongFiles known;
    if (isEpisode || !spotivita::songFiles().find(this->gid, &known))
    {
        askMetadata();
        return;
    }
    // One round trip less before the music.
    CSPOT_LOG(info, "The file of this song is known");
    this->oldIds = true;
    this->fileId = known.file(configMan->format);
    this->durationMs = known.durationMs;
    publishInfo({
        .name = known.name,
        .album = known.album,
        .artist = known.artist,
        .imageUrl = known.imageUrl,
        .duration = known.durationMs,
        .gid = bytesToHexString(this->gid),
    });
    if (known.keyFile != this->fileId)
    {
        requestAudioKey(this->fileId, this->gid, position_ms, isPaused);
        return;
    }
    this->audioStream = std::make_unique<ChunkedAudioStream>(this->fileId, this->manager, position_ms, this->durationMs, isPaused);
    takeKey(known.key);
    openStream();
}

void SpotifyTrack::askMetadata()
{
    mercuryCallback answer = [this](std::unique_ptr<MercuryResponse> res) {
        this->metadataAskedMs = 0;
        const int status = res != nullptr ? res->mercuryHeader.status_code : 0;
        if (spotivita::statusMayPass(status))
        {
            CSPOT_LOG(error, "Metadata request: status %d", status);
            if (++this->metadataFailures >= METADATA_REFUSALS) failWithoutMetadata();
            else this->manager->runLater(METADATA_PAUSE_MS * this->metadataFailures, [this]() { this->askMetadata(); }, this);
            return;
        }
        if (this->isEpisode) this->episodeInformationCallback(std::move(res), this->startPositionMs, this->startPaused);
        else this->trackInformationCallback(std::move(res), this->startPositionMs, this->startPaused);
    };
    this->manager->unregisterMercuryCallback(this->reqSeqNum);
    this->metadataAskedMs = this->metadataQuietMs = MercuryManager::monotonicMs();
    this->metadataPackets = this->manager->audioPackets();
    this->reqSeqNum = this->manager->execute(MercuryType::GET, std::string("hm://metadata/3/") + (this->isEpisode ? "episode/" : "track/") + bytesToHexString(this->gid), answer);
    watchMetadata();
}

// Another answer on the same link hides the loss of this one from
// MercuryManager: the song then loaded for ever.
void SpotifyTrack::watchMetadata()
{
    this->manager->runLater(METADATA_POLL_MS, [this]() {
        if (this->metadataAskedMs == 0) return;
        const uint64_t now = MercuryManager::monotonicMs();
        const uint32_t packets = this->manager->audioPackets();
        if (packets != this->metadataPackets && now - this->metadataAskedMs <= METADATA_SLOW_MS)
        {
            this->metadataPackets = packets;
            this->metadataQuietMs = now;
        }
        // Counted from the question: from the look above, a link that says nothing
        // more would never be late.
        if (std::min<uint64_t>(this->manager->unansweredMs(this->metadataAskedMs), now - this->metadataQuietMs) < METADATA_TIMEOUT_MS)
        {
            watchMetadata();
            return;
        }
        CSPOT_LOG(error, "Metadata request got no answer");
        if (++this->metadataFailures < METADATA_LOSSES) askMetadata();
        else failWithoutMetadata();
    }, this);
}

void SpotifyTrack::failWithoutMetadata()
{
    this->manager->unregisterMercuryCallback(this->reqSeqNum);
    this->metadataAskedMs = 0;
    spotivita::TrackFailure failure;
    failure.kind = spotivita::TrackFailureKind::StreamFailed;
    fail(failure);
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

static bool listContains(const char *countries, const char *country)
{
    for (; countries[0] != 0 && countries[1] != 0; countries += 2)
    {
        if (countries[0] == country[0] && countries[1] == country[1]) return true;
    }
    return false;
}

// Some restrictions are only about the accounts that do not pay.
static bool concernsPremium(const Restriction &restriction)
{
    for (int x = 0; x < restriction.catalogue_str_count; x++)
    {
        if (strcmp(restriction.catalogue_str[x], "premium") == 0) return true;
    }
    return restriction.catalogue_str_count == 0;
}

static bool allowedIn(const char *country, const Track &song)
{
    // Spotify says it a moment after the login: until then the song gets its chance.
    if (country[0] == 0) return true;
    for (int x = 0; x < song.restriction_count; x++)
    {
        const Restriction &restriction = song.restriction[x];
        if (!concernsPremium(restriction)) continue;
        if (restriction.countries_allowed != nullptr && !listContains(restriction.countries_allowed, country)) return false;
        if (restriction.countries_forbidden != nullptr && listContains(restriction.countries_forbidden, country)) return false;
    }
    return true;
}

void SpotifyTrack::fail(const spotivita::TrackFailure &failure)
{
    if (failure.kind != spotivita::TrackFailureKind::KeyRetrying) this->failed = true;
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

// Keeps the files of a song that anyone may play as it is, for the next time.
static void remember(const std::vector<uint8_t> &gid, const Track &song, const TrackInfo &info)
{
    if (song.restriction_count > 0 || song.alternative_count > 0 || song.duration <= 0) return;
    spotivita::SongFiles files{info.name, info.album, info.artist, info.imageUrl, info.duration, {}, {}, {}};
    for (int x = 0; x < song.file_count; x++)
    {
        const int format = song.file[x].format;
        if (format >= AudioFormat_OGG_VORBIS_96 && format <= AudioFormat_OGG_VORBIS_320) files.files[format] = bytesOf(song.file[x].file_id);
    }
    if (!files.file(AudioFormat_OGG_VORBIS_320).empty()) spotivita::songFiles().remember(gid, files);
}

void SpotifyTrack::trackInformationCallback(std::unique_ptr<MercuryResponse> response, uint32_t position_ms, bool isPaused)
{
    if (this->failed)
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
    remember(this->gid, trackInfo, simpleTrackInfo);

    // The song itself, then the recordings that Spotify offers in its place.
    std::vector<uint8_t> trackId;
    this->fileId.clear();
    for (int alternative = -1; this->fileId.empty() && alternative < static_cast<int>(trackInfo.alternative_count); alternative++)
    {
        const Track &song = alternative < 0 ? trackInfo : trackInfo.alternative[alternative];
        const int x = allowedIn(manager->countryCode, song) ? pickAudioFile(song.file, song.file_count, configMan->format) : -1;
        if (x < 0) continue;
        if (alternative >= 0) CSPOT_LOG(info, "Playing alternative %d", alternative);
        trackId = bytesOf(song.gid);
        this->fileId = bytesOf(song.file[x].file_id);
    }

    if (this->fileId.empty() || trackId.empty())
    {
        // Used to ask a key for an empty file id and wait forever at 0:00.
        CSPOT_LOG(error, "No Vorbis file to play in this country");
        spotivita::TrackFailure failure;
        failure.kind = spotivita::TrackFailureKind::Unavailable;
        fail(failure);
        return;
    }

    this->requestAudioKey(this->fileId, trackId, position_ms, isPaused);
}

void SpotifyTrack::episodeInformationCallback(std::unique_ptr<MercuryResponse> response, uint32_t position_ms, bool isPaused)
{
    if (this->failed)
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
    if (!this->keyHeld) sendKeyRequest();
    // The start of the file travels with the key instead of after it: a song
    // starts one round trip sooner.
    this->audioStream = std::make_unique<ChunkedAudioStream>(this->fileId, this->manager, position_ms, this->durationMs, isPaused);
    openStream();
}

void SpotifyTrack::askKey()
{
    if (!this->keyHeld) return;
    this->keyHeld = false;
    if (this->audioStream == nullptr || this->failed || this->keyReady) return;   // sent once the file is known
    this->manager->cancelRunLater(this);   // openStream goes further from here
    sendKeyRequest();
    openStream();
}

// Asks for the rest of the opening as the answers arrive, so a preloaded track
// is ready to decode when the playing one ends. The player thread does the
// same work, waiting, once it takes the track.
void SpotifyTrack::openStream()
{
    if (this->failed || this->audioStream->byteStream->poll(this->positionBaseMs == 0 && !this->keyHeld)) return;
    this->manager->runLater(this->manager->isConnected() ? STREAM_POLL_MS : STREAM_AWAY_MS, [this]() { this->openStream(); }, this);
}

void SpotifyTrack::takeKey(const std::vector<uint8_t> &key)
{
    this->audioStream->byteStream->setKey(key);
    this->keyHeld = false;   // openStream() goes on to the sound
    this->keyReady = true;
    if (loadedTrackCallback != nullptr) loadedTrackCallback();
}

void SpotifyTrack::sendKeyRequest()
{
    if (this->failed || this->keyReady) return;
    if (const uint32_t rest = this->manager->keyRestMs())
    {
        // On the next pass: a song whose file is known gets here before anybody
        // listens to it.
        this->manager->runLater(0, [this, rest]() { this->retryKey(spotivita::kKeyThrottledCode, rest); }, this);
        return;
    }
    this->keyAttempts++;
    this->audioKeyLambda = [this](bool success, std::vector<uint8_t> res) {
        this->onAudioKey(success, res);
    };
    this->manager->requestAudioKey(this->keyTrackId, this->fileId, this->audioKeyLambda, this);
}

void SpotifyTrack::retryKey(uint16_t code, uint32_t delayMs)
{
    // Scheduled before the report, which must not delete this track; the
    // destructor cancels the retry.
    this->manager->runLater(delayMs, [this]() { this->sendKeyRequest(); }, this);
    spotivita::TrackFailure failure;
    failure.kind = spotivita::TrackFailureKind::KeyRetrying;
    failure.code = code;
    failure.attempt = this->keyAttempts;
    failure.retryInMs = delayMs;
    fail(failure);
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
        spotivita::songFiles().rememberKey(this->gid, this->fileId, audioKey);
        takeKey(audioKey);
        return;
    }

    uint16_t code = spotivita::kKeyTimeoutCode;
    if (!success && res.size() >= 6)
    {
        code = ntohs(extract<uint16_t>(res, 4));
    }
    const bool refused = code == spotivita::kKeyRefusedCode;
    int &failures = refused ? this->keyRefusals : this->keyFailures;
    failures++;
    if (refused && this->oldIds)
    {
        // The file may have another id by now: that is the second request.
        CSPOT_LOG(info, "Key refused for a known file, asking which one it is");
        this->oldIds = false;
        spotivita::songFiles().forget(this->gid);
        this->manager->cancelRunLater(this);
        askMetadata();
        return;
    }
    uint32_t delay = refused && failures > 1 ? 0 : spotivita::keyRetryDelayMs(failures);
    if (delay > 0 && code == spotivita::kKeyThrottledCode) delay = this->manager->keyRestMs();
    CSPOT_LOG(error, "Audio key refused (code %d, attempt %d), %s", code, this->keyAttempts,
              delay > 0 ? "retrying" : "giving up");
    if (delay > 0)
    {
        retryKey(code, delay);
        return;
    }
    spotivita::TrackFailure failure;
    failure.kind = refused ? spotivita::TrackFailureKind::KeyDenied : spotivita::TrackFailureKind::KeyRefused;
    failure.code = code;
    failure.attempt = this->keyAttempts;
    fail(failure);
}
