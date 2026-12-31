#pragma once

#include "appmgr.h"

enum { SCE_AUDIO_OUT_PORT_TYPE_BGM, SCE_AUDIO_OUT_MODE_STEREO, SCE_AUDIO_VOLUME_0DB = 32768 };
enum SceAudioOutChannelFlag { SCE_AUDIO_VOLUME_FLAG_L_CH = 1, SCE_AUDIO_VOLUME_FLAG_R_CH = 2 };

inline int sceAudioOutOpenPort(int, int, int, int) {
    if (Port::refuses) return -2;
    if (Port::failing < 0) Port::failing = 0;
    Port::volume = SCE_AUDIO_VOLUME_0DB;
    return ++Port::opened;
}
inline int sceAudioOutReleasePort(int) {
    Port::released++;
    return 0;
}
inline int sceAudioOutSetVolume(int, SceAudioOutChannelFlag, int *levels) {
    Port::volume = levels[0];
    return 0;
}
// Fails at once, as the console's does, and waits for the speaker otherwise.
inline int sceAudioOutOutput(int, const void *block) {
    if (block == nullptr) return 0;
    Port::calls++;
    if (Port::failing != 0) {
        if (Port::failing > 0) Port::failing--;
        return -1;
    }
    {
        std::lock_guard<std::mutex> guard(Port::mutex);
        const auto *samples = static_cast<const int16_t *>(block);
        Port::heard.push_back(*samples);
        for (int i = 0; i < 2048; i += 2) Port::left.push_back(samples[i]);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(23));
    return 0;
}
