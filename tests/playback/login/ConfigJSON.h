#pragma once
#include <memory>
#include <string>

struct ConfigJSON {
    std::string apOverride;
};
extern std::shared_ptr<ConfigJSON> configMan;
