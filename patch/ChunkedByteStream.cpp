#include "ChunkedByteStream.h"
#include <unistd.h>
#include <algorithm>
#include "PlayerSupport.h"

// Requests per range before giving up on it, and link losses: a weak Wi-Fi that
// comes and goes must not end the song, an access point that hangs up on this
// range must not keep the console signing in.
#define CHUNK_RETRIES 4
#define CHUNK_LINK_LOSSES 8
// The music starts there, after a header of Spotify.
#define MUSIC_OFFSET 167
// Pause after a first refusal, twice as long after each next one.
#define CHUNK_PAUSE_MS 500
#define CHUNK_LONGEST_PAUSE_MS 2000
// A request can stay unanswered. MercuryManager notices a dead link and fails
// its chunks, so this only covers an answer lost on a live link: it
// counts from the last audio packet for any range, even of the song before. A
// slow link has those to send first.
#define CHUNK_TIMEOUT_MS 10000
// Answers come in the order of the requests. When a later range is complete, a
// silence this long on an earlier one is enough: it is asked again while the
// ranges before it still play.
#define CHUNK_OVERTAKEN_MS 3000
// Longest an abort waits; a chunk that arrives wakes the reader at once.
#define CHUNK_WAIT_SLICE_MS 50

// First range: 64 KB start the music sooner than a whole chunk. Last range:
// a Vorbis reader that does not know how long the song is looks for it there.
#define HEADER_BYTES 0x10000
#define TAIL_BYTES 0x4000
// How far a guess at the place of a time in the file is taken to miss.
#define START_MARGIN 0x8000

// Ranges kept ahead of the reader: 16 MB, nearly 7 minutes at 320 kb/s, so a
// song is whole in memory seconds after it starts. The console's Wi-Fi can take
// ten seconds to deliver a packet: the 16 s kept before ran dry on it, and the
// sound with them. Of a longer file, a new burst starts at half of that.
#define AHEAD_CHUNKS 128
#define AHEAD_REFILL (AHEAD_CHUNKS / 2)
// Two requests at once: more would share a slow link with the range needed next.
#define AHEAD_IN_FLIGHT 2
// What a song prepared in advance already holds when it starts: 1 MB, 26 s.
#define PREFETCH_CHUNKS 8

ChunkedByteStream::ChunkedByteStream(std::shared_ptr<MercuryManager> manager) {
    this->mercuryManager = manager;
    this->pos = MUSIC_OFFSET;
}

void ChunkedByteStream::setKey(const std::vector<uint8_t> &key) {
    std::scoped_lock lock(this->readMutex);
    audioKey = key;
    if (header != nullptr) header->audioKey = key;
    for (const auto &chunk : chunks) chunk->audioKey = key;
}

void ChunkedByteStream::setEnableLoadAhead(bool loadAhead) {
    this->loadAheadEnabled = loadAhead;
}

void ChunkedByteStream::abort() {
    this->aborted = true;
}

void ChunkedByteStream::startWaiting() {
    quietSinceMs = MercuryManager::monotonicMs();
    packetsSeen = mercuryManager->audioPackets();
}

bool ChunkedByteStream::stalled() {
    if (packetsSeen != mercuryManager->audioPackets()) startWaiting();
    return mercuryManager->unansweredMs(quietSinceMs) > CHUNK_TIMEOUT_MS;
}

bool ChunkedByteStream::overtaken(const std::shared_ptr<AudioChunk> &chunk) {
    // Read before the clock, which could otherwise be behind it.
    const uint64_t heard = chunk->heardMs;
    if (MercuryManager::monotonicMs() - heard <= CHUNK_OVERTAKEN_MS) return false;
    if (chunk->isLoaded || chunk->isFailed) return false;
    return std::any_of(chunks.begin(), chunks.end(), [&](const std::shared_ptr<AudioChunk> &other) {
        return other->isLoaded && static_cast<int16_t>(other->seqId - chunk->seqId) > 0;
    });
}

// ---- Opening ---------------------------------------------------------------

void ChunkedByteStream::askHeader() {
    header = mercuryManager->fetchAudioChunk(fileId, audioKey, 0, HEADER_BYTES / 4);
    startWaiting();
}

bool ChunkedByteStream::Attempts::again(const AudioChunk &chunk) {
    if (chunk.linkLost) return ++cut < CHUNK_LINK_LOSSES;
    failed++;
    // Not one whose answer was lost: nobody refused it, and time has passed.
    if (chunk.isFailed) {
        const uint32_t pause = failed > 2 ? CHUNK_LONGEST_PAUSE_MS : CHUNK_PAUSE_MS * failed;
        retryAtMs = MercuryManager::monotonicMs() + pause;
    }
    return failed < CHUNK_RETRIES;
}

// Upstream waited here, on the cspot thread, for the first answer: every
// player command queued behind it, for good when the answer was lost.
void ChunkedByteStream::advanceOpen() {
    // Without a link the answers are lost and nothing can be asked: the opening
    // goes on once it is back.
    if (state != State::Pending || aborted || !mercuryManager->isConnected()) return;
    if (header == nullptr) {
        askHeader();
        return;
    }
    const size_t announced = header->headerFileSize;
    if (!header->isFailed && announced != AudioChunk::kSizeUnknown) {
        if (announced == 0) {
            BELL_LOG(error, "cspot", "Empty audio file");
            state = State::Failed;
            return;
        }
        fileSize = announced;
        chunks.push_back(header);
        if (fileSize > HEADER_BYTES) {
            // On an AES block boundary, and kept for the whole track like the
            // first range.
            size_t tail = fileSize > TAIL_BYTES ? fileSize - TAIL_BYTES : 0;
            tail = std::max<size_t>(HEADER_BYTES, (tail + 15) / 16 * 16);
            if (readsEnd && tail < fileSize) {
                auto end = mercuryManager->fetchAudioChunk(fileId, audioKey, tail / 4, fileSize / 4);
                end->keepInMemory = true;
                chunks.push_back(end);
            }
            askStart();
        }
        header->keepInMemory = true;
        header = nullptr;
        state = State::Ready;
        return;
    }
    if (headerLost || header->isFailed || stalled()) {
        // A reconnect fails the header chunk too: ask again on the new link.
        if (!headerLost && !headerAttempts.again(*header)) {
            BELL_LOG(error, "cspot", "Header chunk kept failing, no file size");
            state = State::Failed;
            return;
        }
        headerLost = headerAttempts.mustWait();
        if (headerLost) return;
        BELL_LOG(error, "cspot", "Header chunk failed or timed out, retrying");
        askHeader();
    }
}

// The range the music starts in, and the one next to it when the guess is close.
void ChunkedByteStream::askStart() {
    const auto ask = [this](size_t index) {
        if (index > 0) requestChunk(index);
        // The rest of the first chunk; the first range already has its start.
        else chunks.push_back(mercuryManager->fetchAudioChunk(fileId, audioKey, HEADER_BYTES / 4, AUDIO_CHUNK_SIZE / 4));
    };
    uint64_t at = 0;
    if (durationMs > 0) at = std::min<uint64_t>(uint64_t{fileSize} * startMs / durationMs, fileSize - 1);
    const size_t index = at / AUDIO_CHUNK_SIZE;
    const size_t inside = at % AUDIO_CHUNK_SIZE;
    ask(index);
    if (index > 0 && inside < START_MARGIN) ask(index - 1);
    else if (inside >= AUDIO_CHUNK_SIZE - START_MARGIN && (index + 1) * AUDIO_CHUNK_SIZE < fileSize) ask(index + 1);
}

void ChunkedByteStream::open() {
    std::scoped_lock lock(this->readMutex);
    advanceOpen();
}

bool ChunkedByteStream::poll(bool prefetch) {
    // Never waits for the player thread, which keeps the lock while it waits
    // for a chunk: it moves the opening on by itself then.
    std::unique_lock<std::mutex> lock(this->readMutex, std::try_to_lock);
    if (lock.owns_lock()) advanceOpen();
    if (aborted || state == State::Failed) return true;
    if (state == State::Pending) return false;
    // The reader loads its own way once it runs.
    if (!prefetch || loadAheadEnabled) return true;
    if (!lock.owns_lock()) return false;
    loadAhead(PREFETCH_CHUNKS);
    return aheadFrom > std::min<size_t>((fileSize - 1) / AUDIO_CHUNK_SIZE, PREFETCH_CHUNKS);
}

bool ChunkedByteStream::waitReady() {
    while (!aborted) {
        std::shared_ptr<AudioChunk> waiting;
        {
            std::scoped_lock lock(this->readMutex);
            advanceOpen();
            if (state != State::Pending) return state == State::Ready;
            waiting = header;
        }
        if (mercuryManager->gaveUp()) {
            state = State::Failed;
            return false;
        }
        if (waiting == nullptr || waiting->isFailed) {
            usleep(CHUNK_WAIT_SLICE_MS * 1000);   // nothing asked yet: no link
        } else {
            waiting->isHeaderFileSizeLoadedSemaphore->twait(CHUNK_WAIT_SLICE_MS);
        }
    }
    return false;
}

// ---- Chunks ----------------------------------------------------------------

bool ChunkedByteStream::waitForChunk(const std::shared_ptr<AudioChunk> &chunk) {
    startWaiting();
    while (!chunk->isLoaded && !chunk->isFailed) {
        if (aborted || stalled() || overtaken(chunk)) return false;
        chunk->isLoadedSemaphore->twait(CHUNK_WAIT_SLICE_MS);
    }
    return true;
}

bool ChunkedByteStream::waitForLink() {
    while (!aborted && !mercuryManager->isConnected()) {
        if (mercuryManager->gaveUp()) return false;
        usleep(CHUNK_WAIT_SLICE_MS * 1000);
    }
    return !aborted;
}

std::shared_ptr<AudioChunk> ChunkedByteStream::getChunkForPosition(size_t position) {
    for (const auto &chunk : chunks) {
        if (!chunk->isFailed && chunk->startPosition <= position && chunk->endPosition > position) {
            return chunk;
        }
    }
    return nullptr;
}

std::shared_ptr<AudioChunk> ChunkedByteStream::requestChunk(size_t index) {
    auto chunk = this->mercuryManager->fetchAudioChunk(this->fileId, this->audioKey, static_cast<uint16_t>(index));
    chunks.push_back(chunk);
    return chunk;
}

void ChunkedByteStream::drop(const std::shared_ptr<AudioChunk> &chunk) {
    chunks.erase(std::remove(chunks.begin(), chunks.end(), chunk), chunks.end());
}

void ChunkedByteStream::dropFarChunks() {
    // Whole in memory: a jump back asks for nothing.
    const bool whole = fileSize <= AHEAD_CHUNKS * AUDIO_CHUNK_SIZE;
    const size_t farthest = pos + (AHEAD_CHUNKS + 1) * AUDIO_CHUNK_SIZE;
    chunks.erase(std::remove_if(chunks.begin(), chunks.end(),
                                [&](const std::shared_ptr<AudioChunk> &chunk) {
                                    return !whole && !chunk->keepInMemory &&
                                           (chunk->endPosition <= pos || chunk->startPosition > farthest);
                                }),
                 chunks.end());
}

void ChunkedByteStream::loadAhead(size_t count) {
    if (!mercuryManager->isConnected()) return;
    const auto isFailed = [](const std::shared_ptr<AudioChunk> &chunk) { return chunk->isFailed.load(); };
    const auto failed = std::find_if(chunks.begin(), chunks.end(), isFailed);
    if (failed != chunks.end()) {
        aheadAttempts.again(**failed);   // no limit here: the reader has its own
        chunks.erase(std::remove_if(failed, chunks.end(), isFailed), chunks.end());
    }
    if (aheadAttempts.mustWait()) return;
    const size_t current = pos / AUDIO_CHUNK_SIZE;
    const size_t last = std::min((fileSize - 1) / AUDIO_CHUNK_SIZE, current + count);
    int inFlight = 0;
    // Everything up to aheadFrom was loaded the last time.
    size_t next = aheadFrom = std::max(aheadFrom, current + 1);
    for (; next <= last; next++) {
        auto chunk = getChunkForPosition(next * AUDIO_CHUNK_SIZE);
        if (chunk == nullptr) break;
        if (overtaken(chunk)) {
            BELL_LOG(info, "cspot", "Range %d was overtaken, requesting it again", static_cast<int>(next));
            drop(chunk);
            chunk = requestChunk(next);
        }
        if (!chunk->isLoaded) inFlight++;
        else if (next == aheadFrom) {
            aheadFrom++;
            aheadAttempts.failed = aheadAttempts.cut = 0;
        }
    }
    if (next > last) {
        filling = false;
        return;
    }
    if (next - current <= AHEAD_REFILL) filling = true;
    if (filling && inFlight < AHEAD_IN_FLIGHT) requestChunk(next);
}

bool ChunkedByteStream::hasAhead(size_t count) {
    std::scoped_lock lock(this->readMutex);
    return state == State::Ready && aheadFrom > std::min((fileSize - 1) / AUDIO_CHUNK_SIZE, pos / AUDIO_CHUNK_SIZE + count);
}

// ---- Reading ---------------------------------------------------------------

size_t ChunkedByteStream::read(uint8_t *buf, size_t nbytes) {
    std::scoped_lock lock(this->readMutex);
    if (state != State::Ready || pos >= fileSize) return 0;

    // A reconnect marks every pending chunk failed. Upstream kept the failed
    // chunk and returned 0 on every read, and the Vorbis read callback spun on
    // it: silence, and the spinning thread starved the player controls. Drop
    // it and request it again (the request waits for the reconnect to finish).
    Attempts attempts;
    while (!aborted) {
        auto chunk = getChunkForPosition(pos);
        if (chunk == nullptr) {
            if (!waitForLink()) break;
            BELL_LOG(info, "cspot", "Chunk not found, requesting %d", static_cast<int>(pos / AUDIO_CHUNK_SIZE));
            chunk = this->requestChunk(pos / AUDIO_CHUNK_SIZE);
        }
        if (!waitForChunk(chunk) || chunk->isFailed || chunk->startPosition > pos || chunk->endPosition <= pos) {
            if (aborted) return 0;
            BELL_LOG(error, "cspot", "Chunk at %d failed or timed out, requesting it again", static_cast<int>(pos));
            drop(chunk);
            if (!attempts.again(*chunk)) break;
            while (!aborted && attempts.mustWait()) usleep(CHUNK_WAIT_SLICE_MS * 1000);
            continue;
        }

        const size_t offset = pos - chunk->startPosition;
        const size_t count = std::min(nbytes, chunk->decryptedData.size() - offset);
        chunk->readData(buf, offset, count);
        pos += count;

        if (loadAheadEnabled) {
            dropFarChunks();
            if (pos < fileSize) loadAhead(AHEAD_CHUNKS);
        }
        return count;
    }
    if (!aborted) {
        BELL_LOG(error, "cspot", "Chunk at %d kept failing, giving up", static_cast<int>(pos));
        lostChunk = true;
    }
    return 0;
}

int32_t ChunkedByteStream::level() {
    uint8_t bytes[spotivita::kLoudnessBytes];
    seek(spotivita::kLoudnessOffset);
    const size_t got = read(bytes, sizeof(bytes));   // both in the first range
    seek(MUSIC_OFFSET);
    return got == sizeof(bytes) ? spotivita::songLevel(bytes) : spotivita::kFullLevel;
}

void ChunkedByteStream::seek(size_t nbytes) {
    std::scoped_lock lock(this->readMutex);
    pos = nbytes;
    aheadFrom = 0;
    // The whole chunk around the position. Upstream asked for the 128 KB
    // before it: a range the next read did not need, and one that started
    // before the file when seeking into its first 128 KB.
    if (state == State::Ready && !aborted && pos < fileSize && getChunkForPosition(pos) == nullptr &&
        mercuryManager->isConnected()) {
        requestChunk(pos / AUDIO_CHUNK_SIZE);
    }
}

size_t ChunkedByteStream::skip(size_t nbytes) {
    std::scoped_lock lock(this->readMutex);
    pos += nbytes;
    return pos;
}

size_t ChunkedByteStream::position() {
    return pos;
}

size_t ChunkedByteStream::size() {
    return fileSize;
}

void ChunkedByteStream::close() {
}
