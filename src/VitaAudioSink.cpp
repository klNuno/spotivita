#include "VitaAudioSink.h"

#include <psp2/appmgr.h>
#include <psp2/audioout.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include <algorithm>
#include <cstring>

#include "Logger.h"
#include "Threads.h"
#include "Utils.h"

namespace {

constexpr int kSampleRate = 44100;
// One hardware buffer: 1024 stereo frames, 23 ms.
constexpr int kFramesPerBlock = 1024;
constexpr size_t kBlockBytes = kFramesPerBlock * 2 * sizeof(int16_t);
// 64 blocks, 256 KB, about 1.5 s. A ring of 93 ms underran on every network
// or CPU hiccup (audible stutter); this one also lets Wi-Fi idle between
// bursts.
constexpr size_t kRingBytes = kBlockBytes * 64;
constexpr int kFadeBlocks = 3;   // 70 ms
constexpr uint32_t kBytesPerSecond = kSampleRate * 2 * sizeof(int16_t);
constexpr SceUInt kBlockMicros = kFramesPerBlock * 1000000ULL / kSampleRate;
constexpr size_t kOutputStack = 0x4000;

uint64_t nowMs() { return sceKernelGetProcessTimeWide() / 1000; }

}  // namespace

VitaAudioSink::VitaAudioSink() : queue_(kRingBytes, kBlockBytes, kFadeBlocks), level_(SCE_AUDIO_VOLUME_0DB) {
    softwareVolumeControl = false;

    openPort();

#ifdef SPOTIVITA_DEVKIT
    // Silent measurements on someone's console.
    SceIoStat st;
    muted_ = sceIoGetstat("ux0:data/cspot/mute", &st) >= 0;
    if (muted_) CSPOT_LOG(info, "Muted: only silence goes out");
#endif

    // A pthread: the output thread waits on the queue's condition variable.
    threadRunning_ = true;
    if (!start_pthread(&VitaAudioSink::outputThread, this, kOutputStack)) {
        CSPOT_LOG(error, "Could not start the audio output thread");
        queue_.close();
        threadRunning_ = false;
    }
}

VitaAudioSink::~VitaAudioSink() {
    // The thread is detached: wait for it to leave before the port goes, or
    // it would output to a released port. popBlock returns on close and an
    // output call within one block.
    queue_.close();
    while (threadRunning_) {
        sceKernelDelayThread(5000);
    }
    if (port_ >= 0) {
        sceAudioOutReleasePort(port_);
    }
}

// Released first: a sink from before a logout may still hold it, or the port
// failed.
void VitaAudioSink::openPort() {
    if (port_ >= 0) sceAudioOutReleasePort(port_);
    // The BGM port keeps playing while the app is in the background.
    sceAppMgrReleaseBgmPort();
    acquireBackground();

    port_ = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, kFramesPerBlock, kSampleRate,
                                SCE_AUDIO_OUT_MODE_STEREO);
    if (port_ < 0) {
        CSPOT_LOG(error, "sceAudioOutOpenPort failed (0x%X)", port_.load());
        recovery_.refused(nowMs());
        return;
    }
    CSPOT_LOG(info, "Audio port open");
    applyVolume();   // a new port plays at full
}

void VitaAudioSink::acquireBackground() {
    const int bgm = sceAppMgrAcquireBgmPort();
    if (bgm >= 0) {
        background_.worked();
        return;
    }
    CSPOT_LOG(error, "sceAppMgrAcquireBgmPort failed (0x%X)", bgm);
    background_.refused(nowMs());
}

void *VitaAudioSink::outputThread(void *self) {
    static_cast<VitaAudioSink *>(self)->runOutput();
    return nullptr;
}

void VitaAudioSink::runOutput() {
    Threads::enter("audio");
    // The port may still read a block after sceAudioOutOutput returned: it only
    // waits until the block is accepted. Fill the other one meanwhile.
    alignas(64) static uint8_t blocks[2][kBlockBytes];
    int turn = 0;
    uint32_t cuts = 0;
    uint64_t askedAt = sceKernelGetProcessTimeWide();
    while (queue_.popBlock(blocks[turn])) {
        const uint32_t waitedMs = static_cast<uint32_t>((sceKernelGetProcessTimeWide() - askedAt) / 1000);
        if (queue_.cuts() != cuts) {
            cuts = queue_.cuts();
            // A shorter wait is covered by the block still playing.
            if (waitedMs >= kBlockMicros / 1000) {
                CSPOT_LOG(error, "The sound stopped for %u ms: nothing decoded in time", waitedMs);
            }
        } else if (waitedMs > 2 * kBlockMicros / 1000) {
            CSPOT_LOG(info, "Sound starts");
        }
        if (muted_) memset(blocks[turn], 0, kBlockBytes);
        play(blocks[turn]);
        turn ^= 1;
        askedAt = sceKernelGetProcessTimeWide();
    }
    if (port_ >= 0) {
        sceAudioOutOutput(port_, nullptr);   // waits for the last block to play
    }
    threadRunning_ = false;
}

// Hands a block to the port, or takes as long as the speaker would: without
// that a port that fails lets the song race by in silence, and the decoder
// neither spins nor blocks forever.
void VitaAudioSink::play(const uint8_t *block) {
    while (true) {
        if (port_ >= 0) {
            const int res = sceAudioOutOutput(port_, block);
            if (res >= 0) {
                recovery_.worked();
                if (background_.due(nowMs())) acquireBackground();
                return;
            }
            if (recovery_.mayPass()) CSPOT_LOG(error, "sceAudioOutOutput failed (0x%X)", res);
            recovery_.failed();
        }
        if (recovery_.due(nowMs())) {
            openPort();
            if (port_ >= 0) continue;   // it starts with the block that failed
        }
        sceKernelDelayThread(kBlockMicros);
        if (!recovery_.mayPass()) return;
    }
}

void VitaAudioSink::feedPCMFrames(const uint8_t *buffer, size_t bytes) {
    queue_.push(buffer, bytes);
}

void VitaAudioSink::setPaused(bool paused) {
    queue_.setPaused(paused);
}

void VitaAudioSink::finish() {
    queue_.finish();
}

void VitaAudioSink::flush() {
    queue_.flush();
}

uint32_t VitaAudioSink::bufferedMs() const {
    // The ring, plus the block the port is playing.
    uint64_t bytes = queue_.queuedBytes() + (port_ >= 0 ? kBlockBytes : 0);
    return static_cast<uint32_t>(bytes * 1000 / kBytesPerSecond);
}

void VitaAudioSink::volumeChanged(uint16_t volume) {
    // Spotify's 0..65535 onto the port's 0..SCE_AUDIO_VOLUME_0DB.
    level_ = std::min<int>(volume / 2, SCE_AUDIO_VOLUME_0DB);
    applyVolume();
}

void VitaAudioSink::applyVolume() {
    if (port_ < 0) return;
    const int level = level_;
    int vol[2] = {level, level};
    sceAudioOutSetVolume(port_, (SceAudioOutChannelFlag) (SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH),
                         vol);
}
