#ifndef AUDIOCHUNKMANAGER_H
#define AUDIOCHUNKMANAGER_H

#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
#include "Utils.h"
#include "AudioChunk.h"
#include "Queue.h"
#include "Task.h"

#define DATA_SIZE_HEADER 24
#define DATA_SIZE_FOOTER 2

// Hands the audio packets of the access point to the chunk that asked for them.
class AudioChunkManager : public bell::Task {
    std::vector<std::shared_ptr<AudioChunk>> chunks;   // guarded by chunkMutex
    bell::Queue<std::pair<std::vector<uint8_t>, bool>> audioChunkDataQueue;
    WrappedSemaphore finished;   // given once runTask is over
    void runTask();
public:
    AudioChunkManager();
    std::atomic<bool> isRunning = true;
    std::mutex chunkMutex;
    // Packets that arrived so far, for any range: the link moves.
    std::atomic<uint32_t> packets{0};
    // Registers a request, before it is sent: the answer is matched by seqId.
    // Positions are in 4-byte words.
    std::shared_ptr<AudioChunk> registerNewChunk(uint16_t seqId, std::vector<uint8_t> &audioKey, uint32_t startPos, uint32_t endPos);

    // Queues a packet for the manager's thread (receive thread).
    void handleChunkData(std::vector<uint8_t> &&data, bool failed = false);

    // One packet, on the manager's thread. Public for tests/playback.
    void processPacket(const std::vector<uint8_t> &data, bool failed);

    // Last sign of a link that owes us audio: the newest request or packet of the
    // ranges somebody still waits for. 0 when nobody does.
    uint64_t silentSinceMs();

    // Fails every chunk still waiting for data: the link is gone.
    void failAllChunks();

    // Ends the thread and waits for it.
    void close();
};

#endif
