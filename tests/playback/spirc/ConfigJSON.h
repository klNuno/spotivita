#pragma once
#include <cstdint>
#include <memory>
#include <string>

struct ConfigJSON {
    uint16_t volume = 0;
    std::string deviceName = "Vita";
    bool save() { return true; }
};
extern std::shared_ptr<ConfigJSON> configMan;
