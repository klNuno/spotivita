#include "AudioChunkManager.h"
#include <algorithm>
#include <new>
#include "Logger.h"
#include "MercuryManager.h"

AudioChunkManager::AudioChunkManager()
    : bell::Task("AudioChunkManager", 4 * 1024, 0, 1) {
    startTask();
}

std::shared_ptr<AudioChunk>
AudioChunkManager::registerNewChunk(uint16_t seqId,
                                    std::vector<uint8_t> &audioKey,
                                    uint32_t startPos, uint32_t endPos) {
    auto chunk = std::make_shared<AudioChunk>(seqId, audioKey, startPos * 4, endPos * 4);
    chunk->heardMs = MercuryManager::monotonicMs();
    std::scoped_lock lock(chunkMutex);
    // Forget the chunks nobody reads any more.
    chunks.erase(std::remove_if(chunks.begin(), chunks.end(),
                                [](const std::shared_ptr<AudioChunk> &old) { return old.use_count() == 1; }),
                 chunks.end());
    chunks.push_back(chunk);
    return chunk;
}

void AudioChunkManager::handleChunkData(std::vector<uint8_t> &&data, bool failed) {
    packets++;
    audioChunkDataQueue.push(std::make_pair(std::move(data), failed));
}

uint64_t AudioChunkManager::silentSinceMs() {
    std::scoped_lock lock(chunkMutex);
    uint64_t since = 0;
    for (auto const &chunk : this->chunks) {
        if (chunk.use_count() == 1 || chunk->isLoaded || chunk->isFailed) continue;
        since = std::max<uint64_t>(since, chunk->heardMs);
    }
    return since;
}

void AudioChunkManager::failAllChunks() {
    std::scoped_lock lock(chunkMutex);
    for (auto const &chunk : this->chunks) {
        if (!chunk->isLoaded && !chunk->isFailed) chunk->fail(true);
    }
}

void AudioChunkManager::close() {
    // Upstream waited on a mutex the thread takes when it starts: closed before
    // that, it returned and the thread then ran on a deleted object.
    if (!this->isRunning.exchange(false)) return;
    this->failAllChunks();
    this->audioChunkDataQueue.clear();
    this->finished.wait();
}

// Packets of one channel: [seq id] then a 22-byte header with the file size, a
// run of data, and an empty packet at the end.
void AudioChunkManager::processPacket(const std::vector<uint8_t> &data, bool failed) {
    if (data.size() < 2) return;
    const uint16_t seqId = ntohs(extract<uint16_t>(data, 0));

    std::scoped_lock lock(this->chunkMutex);
    auto found = std::find_if(chunks.begin(), chunks.end(),
                              [seqId](const std::shared_ptr<AudioChunk> &c) { return c->seqId == seqId; });
    if (found == chunks.end()) return;
    AudioChunk &chunk = **found;
    if (chunk.isLoaded || chunk.isFailed) return;
    chunk.heardMs = MercuryManager::monotonicMs();

    if (failed) {
        chunk.fail();
    } else if (data.size() == DATA_SIZE_FOOTER) {
        // The header carries the real size: the last range of a file asks past it.
        if (chunk.headerFileSize != AudioChunk::kSizeUnknown && chunk.endPosition > chunk.headerFileSize) {
            chunk.endPosition = static_cast<uint32_t>(chunk.headerFileSize);
        }
        chunk.finalize();
    } else if (data.size() == DATA_SIZE_HEADER && chunk.headerFileSize == AudioChunk::kSizeUnknown) {
        // Only the first packet of that size: audio data can end with 22
        // bytes too, which upstream read as a second header.
        chunk.headerFileSize = ntohl(extract<uint32_t>(data, 5)) * 4;
        chunk.isHeaderFileSizeLoadedSemaphore->give();
    } else {
        try {
            chunk.appendData(data.data() + 2, data.size() - 2);
        } catch (const std::bad_alloc &) {
            // A range with a hole would decrypt to noise: ask for it again.
            CSPOT_LOG(error, "No memory for an audio range");
            chunk.fail();
        }
    }
}

void AudioChunkManager::runTask() {
    std::pair<std::vector<uint8_t>, bool> packet;
    while (isRunning) {
        if (!this->audioChunkDataQueue.wtpop(packet, 1000)) continue;
        try {
            processPacket(packet.first, packet.second);
        } catch (const std::exception &e) {
            CSPOT_LOG(error, "Audio packet dropped (%s)", e.what());
        }
    }
    this->finished.give();
}
