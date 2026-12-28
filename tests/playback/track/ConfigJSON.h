#pragma once
#include <atomic>
#include <memory>

#include "protobuf/metadata.pb.h"

struct ConfigJSON {
    AudioFormat format = AudioFormat_OGG_VORBIS_320;
    std::atomic<bool> levelLoudness{false};
};
extern std::shared_ptr<ConfigJSON> configMan;
