#ifndef CONFIGJSON_H
#define CONFIGJSON_H

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include "FileHelper.h"
#include "protobuf/metadata.pb.h"

class ConfigJSON
{
private:
    std::shared_ptr<FileHelper> _file;
    std::string _jsonFileName;
public:
    ConfigJSON(std::string jsonFileName, std::shared_ptr<FileHelper> file);
    bool load();
    bool save();

    uint16_t volume;
    std::string deviceName;
    std::string apOverride;
    AudioFormat format;
    // Spotivita: one loudness for every song. The player thread reads it.
    std::atomic<bool> levelLoudness{false};
    // The Levels of Equalizer.h, 12 dB each way, saved as "6,3,0,0,0".
    std::array<int8_t, 5> equalizer{};
};

extern std::shared_ptr<ConfigJSON> configMan;

#endif
