#pragma once
#include <memory>

#include "protobuf/metadata.pb.h"

struct ConfigJSON {
    AudioFormat format = AudioFormat_OGG_VORBIS_320;
};
extern std::shared_ptr<ConfigJSON> configMan;
