#pragma once

#include <atomic>
#include <cstdint>

#include "AudioOutputQueue.h"
#include "AudioSink.h"

// Plays 44.1 kHz stereo s16 PCM on the Vita's BGM audio port.
//
// The decoder (cspot's player thread) feeds a ring of about 1.5 s; an output
// thread moves it to the port one hardware buffer at a time. Every method may
// be called from any thread, the cspot thread included.
class VitaAudioSink : public AudioSink {
 public:
    VitaAudioSink();
    ~VitaAudioSink() override;
    VitaAudioSink(const VitaAudioSink &) = delete;
    VitaAudioSink &operator=(const VitaAudioSink &) = delete;

    // Waits for room in the ring; returns early, dropping the rest, when the
    // ring is flushed meanwhile.
    void feedPCMFrames(const uint8_t *buffer, size_t bytes) override;
    void volumeChanged(uint16_t volume) override;
    // Stops or resumes output at once; the queued audio waits.
    void setPaused(bool paused);
    // Drops the queued PCM (skip, seek, another device taking over).
    void flush();
    // Audio queued ahead of the speaker, in ms: how late a sample pushed now
    // is heard.
    uint32_t bufferedMs() const;

 private:
    static void *outputThread(void *self);
    void runOutput();

    AudioOutputQueue queue_;
    int port_ = -1;
    bool muted_ = false;
    std::atomic<bool> threadRunning_{false};
};
