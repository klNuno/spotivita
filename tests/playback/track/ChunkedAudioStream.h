// The song as the player hears it: track_test.cpp says what it decodes and how
// it ends.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>  // NOLINT
#include <functional>
#include <memory>
#include <thread>  // NOLINT
#include <vector>

#include "MercuryManager.h"
#include "PlayerSupport.h"

enum class StreamEnd : uint8_t { None, Finished, OpenFailed, DecodeFailed };

struct ChunkedByteStream {
    static inline std::atomic<bool> fed{true};   // the link is ahead of the decoder
    std::atomic<bool> broken{false};
    std::atomic<bool> filled{false};   // what plays first was asked, not the opening only
    bool hasAhead(size_t) { return fed; }
    void setKey(const std::vector<uint8_t> &) {}
    bool poll(bool prefetch) {
        filled = filled || prefetch;
        return true;
    }
    bool failed() const { return broken; }
};

struct ChunkedAudioStream {
    static inline std::atomic<int> opened{0};
    static inline ChunkedAudioStream *last = nullptr;   // cspot thread
    static inline std::atomic<int> decodeMs{0};         // to come out of the song that plays
    static inline std::atomic<StreamEnd> ends{StreamEnd::None};

    const std::vector<uint8_t> file;
    std::shared_ptr<ChunkedByteStream> byteStream = std::make_shared<ChunkedByteStream>();
    std::atomic<int32_t> level{spotivita::kFullLevel};
    std::function<void(uint8_t *, size_t)> pcmCallback;
    std::function<void(uint32_t)> seekCallback;

    ChunkedAudioStream(const std::vector<uint8_t> &fileId, std::shared_ptr<MercuryManager>, uint32_t, uint32_t, bool)
        : file(fileId) {
        opened++;
        last = this;
    }
    void setPaused(bool) {}
    void seekMs(uint32_t) {}
    void cancel() { cancelled_ = true; }

    StreamEnd startPlaybackLoop(uint8_t *pcm, size_t length) {
        while (!cancelled_) {
            const int bytesPerMs = 176;
            if (decodeMs > 0) {
                const int ms = std::min<int>(decodeMs, static_cast<int>(length) / bytesPerMs);
                std::fill(pcm, pcm + length, 0x20);   // samples of 0x2020
                pcmCallback(pcm, ms * bytesPerMs);
                decodeMs -= ms;
                continue;
            }
            const StreamEnd end = ends.exchange(StreamEnd::None);
            if (end != StreamEnd::None) return end;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return StreamEnd::None;
    }

 private:
    std::atomic<bool> cancelled_{false};
};
