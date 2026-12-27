#ifndef AUDIOCHUNK_H
#define AUDIOCHUNK_H
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include "platform/WrappedSemaphore.h"
#include "Crypto.h"
#include "Utils.h"

// One range of an encrypted audio file. AudioChunkManager's thread fills it,
// then the player thread decrypts and reads it. The flags and positions are
// atomic: upstream shared them between both threads as plain fields.
class AudioChunk
{
private:
    // IV of the AES block `n` blocks into the file.
    std::vector<uint8_t> getIVSum(uint32_t n);

    size_t decryptedCount = 0;
    size_t oldStartPos = 0;

public:
    std::unique_ptr<Crypto> crypto;
    std::vector<uint8_t> decryptedData;
    std::vector<uint8_t> audioKey;
    bool keepInMemory = false;
    std::atomic<uint32_t> startPosition;
    std::atomic<uint32_t> endPosition;
    uint16_t seqId;

    static constexpr size_t kSizeUnknown = static_cast<size_t>(-1);
    std::atomic<size_t> headerFileSize{kSizeUnknown};
    // Set before the matching semaphore is given.
    std::atomic<bool> isLoaded{false};
    std::atomic<bool> isFailed{false};
    // It failed with the link: nobody refused it.
    std::atomic<bool> linkLost{false};
    // When it was asked, then its last packet (MercuryManager::monotonicMs).
    std::atomic<uint64_t> heardMs{0};

    // Given once the chunk is complete, or failed.
    std::unique_ptr<WrappedSemaphore> isLoadedSemaphore;
    // Given once headerFileSize is known, or the chunk failed.
    std::unique_ptr<WrappedSemaphore> isHeaderFileSizeLoadedSemaphore;

    AudioChunk(uint16_t seqId, std::vector<uint8_t> &audioKey, uint32_t startPosition, uint32_t predictedEndPosition);
    ~AudioChunk();

    // Copies `nbytes` decrypted bytes at `offset`. Throws std::out_of_range
    // past the received data.
    void readData(uint8_t *target, size_t offset, size_t nbytes);

    // Appends encrypted bytes as they arrive (manager thread).
    void appendData(const uint8_t *data, size_t bytes);

    // Every byte arrived: fixes the start position and publishes the chunk.
    void finalize();

    // The request will not be answered, or was refused: releases both waits.
    void fail(bool withLink = false);
};

#endif
