#pragma once
#include <memory>
#include <string>

struct ConfigJSON {
    std::string deviceName = "Vita";
};
extern std::shared_ptr<ConfigJSON> configMan;
