#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>  // NOLINT

#include "AudioOutputQueue.h"
#include "AudioSink.h"
#include "Equalizer.h"
#include "PortRecovery.h"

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
    // Stops or resumes output, with a short fade; the queued audio waits.
    void setPaused(bool paused);
    // The queue is over: plays the end, too short to start by itself.
    void finish();
    // Drops the queued PCM (skip, seek, another device taking over).
    void flush();
    // Heard from the next block on.
    void equalize(const Equalizer::Levels &levels);
    // Audio queued ahead of the speaker, in ms: how late a sample pushed now
    // is heard.
    uint32_t bufferedMs() const;

 private:
    static void *outputThread(void *self);
    void runOutput();
    void play(const uint8_t *block);
    void shape(uint8_t *block, bool starts);
    void openPort();
    void acquireBackground();
    void applyVolume();

    AudioOutputQueue queue_;
    // The output thread opens the port again when it fails; the others read it.
    std::atomic<int> port_{-1};
    std::atomic<int> level_;
    PortRecovery recovery_, background_;
    bool muted_ = false;
    // The curve asked for, until the output thread takes it; then the one it plays.
    std::mutex tuning_;
    bool retuned_ = false;
    Equalizer asked_, sound_;
    std::atomic<bool> threadRunning_{false};
};
