#include "AudioChunk.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>

// Decrypted at least this much at a time: the Vorbis reader asks for 1 KB, and
// every pass expands the AES key and builds an IV again.
#define DECRYPT_STEP 8192

static const std::vector<uint8_t> audioAESIV({0x72, 0xe0, 0x67, 0xfb, 0xdd, 0xcb, 0xcf, 0x77, 0xeb, 0xe8, 0xbc, 0x64, 0x3f, 0x63, 0x0d, 0x93});

AudioChunk::AudioChunk(uint16_t seqId, std::vector<uint8_t> &audioKey, uint32_t startPosition, uint32_t predictedEndPosition)
{
    this->crypto = std::make_unique<Crypto>();
    this->seqId = seqId;
    this->audioKey = audioKey;
    this->startPosition = startPosition;
    this->endPosition = predictedEndPosition;
    this->isHeaderFileSizeLoadedSemaphore = std::make_unique<WrappedSemaphore>(5);
    this->isLoadedSemaphore = std::make_unique<WrappedSemaphore>(5);
}

AudioChunk::~AudioChunk()
{
}

void AudioChunk::appendData(const uint8_t *data, size_t bytes)
{
    if (this->decryptedData.empty())
    {
        // One allocation of the final size. Growing by doubling moved up to
        // 256 KB per chunk and left holes in the heap.
        this->decryptedData.reserve(this->endPosition - this->startPosition);
    }
    this->decryptedData.insert(this->decryptedData.end(), data, data + bytes);
}

void AudioChunk::readData(uint8_t *target, size_t offset, size_t nbytes)
{
    const size_t size = this->decryptedData.size();
    if (offset > size || nbytes > size - offset)
    {
        throw std::out_of_range("Audio chunk read outside received data");
    }
    if (nbytes == 0) return;

    if (offset + nbytes > decryptedCount)
    {
        size_t until = std::max(offset + nbytes, decryptedCount + DECRYPT_STEP);
        until = (until + 15) / 16 * 16;
        // The last chunk of a file can end inside an AES block. CTR takes that
        // length; upstream rounded up and wrote past the end of the buffer.
        until = std::min(until, size);
        auto iv = this->getIVSum((oldStartPos + decryptedCount) / 16);
        crypto->aesCTRXcrypt(this->audioKey, iv, decryptedData.data() + decryptedCount, until - decryptedCount);
        decryptedCount = until;
    }
    memcpy(target, this->decryptedData.data() + offset, nbytes);
}

void AudioChunk::finalize()
{
    this->oldStartPos = this->startPosition;
    this->startPosition = this->endPosition - this->decryptedData.size();
    this->isLoaded = true;
    this->isLoadedSemaphore->give();
}

void AudioChunk::fail(bool withLink)
{
    this->linkLost = withLink;
    this->isFailed = true;
    // Matches no position any more.
    this->startPosition = 0;
    this->endPosition = 0;
    this->isHeaderFileSizeLoadedSemaphore->give();
    this->isLoadedSemaphore->give();
}

// Basically just big num addition
std::vector<uint8_t> AudioChunk::getIVSum(uint32_t n)
{
    return bigNumAdd(audioAESIV, n);
}
