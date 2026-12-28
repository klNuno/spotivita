#ifndef CSPOT_CHUNKEDBYTESTREAM_H
#define CSPOT_CHUNKEDBYTESTREAM_H

#include "ByteStream.h"
#include "BellLogger.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>
#include "MercuryManager.h"
#include "stdint.h"

// The encrypted audio file as a stream of bytes, downloaded in ranges.
//
// Threads: open() and poll() run on the cspot thread, everything else on the
// player thread, abort() anywhere. No wait is unbounded: a range that stays
// unanswered is asked again, and abort() ends every wait.
class ChunkedByteStream : public bell::ByteStream {
private:
    enum class State : uint8_t { Pending, Ready, Failed };

    // AES key used for data decryption
    std::vector<uint8_t> audioKey;

    // Spotify internal fileId
    std::vector<uint8_t> fileId;

    // Ranges loaded or asked for (readMutex)
    std::vector<std::shared_ptr<AudioChunk>> chunks;

    // The first range, until its answer brought the file size (readMutex)
    std::shared_ptr<AudioChunk> header;
    // Counts what went wrong with one range.
    struct Attempts {
        int failed = 0;
        int cut = 0;
        uint64_t retryAtMs = 0;
        // False when it is time to give up on it, else asked again at
        // retryAtMs: a server that refuses it gets some time.
        bool again(const AudioChunk &chunk);
        bool mustWait() const { return MercuryManager::monotonicMs() < retryAtMs; }
    };
    Attempts headerAttempts;
    bool headerLost = false;   // counted, and asked again after its pause
    Attempts aheadAttempts;    // of the ranges the reader has not reached

    // Current position of the read pointer
    size_t pos = 0;

    size_t fileSize = 0;
    bool readsEnd = true;
    uint32_t startMs = 0;
    uint32_t durationMs = 0;   // 0: not known

    // Last audio packet seen, for stalled() (readMutex)
    uint64_t quietSinceMs = 0;
    uint32_t packetsSeen = 0;

    std::mutex readMutex;

    std::atomic<State> state{State::Pending};
    std::atomic<bool> aborted = false;
    std::atomic<bool> lostChunk = false;
    std::atomic<bool> loadAheadEnabled = false;

    // Load-ahead tops up in bursts: see loadAhead(). Every range between the
    // read pointer and number `aheadFrom` is loaded (readMutex).
    bool filling = false;
    size_t aheadFrom = 0;

    std::shared_ptr<MercuryManager> mercuryManager;

    // Starts to wait for an answer, then tells when it will not come.
    void startWaiting();
    bool stalled();
    // Its answer is lost: a range asked after it is complete, and it is silent.
    bool overtaken(const std::shared_ptr<AudioChunk> &chunk);
    void askHeader();
    void askStart();
    void advanceOpen();
    // Waits until `chunk` loaded or failed. False on a timeout or an abort.
    bool waitForChunk(const std::shared_ptr<AudioChunk> &chunk);
    // Waits for the link to be back. False on an abort, or when it never will.
    bool waitForLink();
    // The chunk that holds `position`, or nullptr. Failed chunks hold nothing.
    std::shared_ptr<AudioChunk> getChunkForPosition(size_t position);
    // Asks for the AUDIO_CHUNK_SIZE range number `index`.
    std::shared_ptr<AudioChunk> requestChunk(size_t index);
    void drop(const std::shared_ptr<AudioChunk> &chunk);
    void dropFarChunks();
    // Asks for the next of the `count` ranges that follow the read pointer.
    void loadAhead(size_t count);

public:
    ChunkedByteStream(std::shared_ptr<MercuryManager> manager);
    ~ChunkedByteStream() {};

    void setFileId(const std::vector<uint8_t> &id) { fileId = id; }
    // The ranges come in encrypted: the key may follow them, before any read.
    void setKey(const std::vector<uint8_t> &key);

    // Whether the opening asks for the end of the file at once: true for a
    // reader that starts there. Before open().
    void setReadsEnd(bool needed) { readsEnd = needed; }
    // Where the reader jumps after the headers: the opening asks for the ranges
    // it guesses there before any other. Before open().
    void setStart(uint32_t positionMs, uint32_t ofMs) {
        startMs = positionMs;
        durationMs = ofMs;
    }
    // Asks for the first range and returns at once.
    void open();
    // Moves the opening on without waiting, then the first ranges of a file
    // that will be read later (`prefetch`). True once nothing is left to do.
    bool poll(bool prefetch = false);
    // Waits for the opening. False when the file is unreadable or on an abort.
    bool waitReady();

    // Player thread, once open and with the key: songLevel() of the file. The
    // reader goes back to the start of the music.
    int32_t level();

    // Ends pending and future reads: the track was cancelled.
    void abort();
    // A range kept failing: the bytes read so far are not the whole file.
    bool lost() const { return lostChunk; }
    // The opening gave up: there is nothing to read.
    bool failed() const { return state == State::Failed; }

    void setEnableLoadAhead(bool loadAhead);
    // Player thread. The `count` ranges after the one being read are here, or
    // all there is.
    bool hasAhead(size_t count);

    // ---- ByteStream methods ----
    // Bytes read, fewer than asked at the end of a chunk; 0 at the end of the
    // file, after abort() or once lost().
    size_t read(uint8_t *buf, size_t nbytes);
    void seek(size_t pos);
    size_t skip(size_t nbytes);
    size_t position();
    // Bytes in the file, 0 until it is open.
    size_t size();
    void close();
};

#endif //CSPOT_CHUNKEDBYTESTREAM_H
