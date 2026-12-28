// The settings file that cspot and the app share.
#include <map>
#include <memory>
#include <string>

#include "ConfigJSON.h"
#include "check.h"

namespace {

struct Memory : FileHelper {
    std::map<std::string, std::string> files;
    bool readFile(std::string name, std::string &content) override {
        content = files[name];
        return true;
    }
    bool writeFile(std::string name, std::string content) override {
        files[name] = content;
        return true;
    }
};

}  // namespace

int main() {
    auto disk = std::make_shared<Memory>();
    {
        // Saved by a version that did not know the loudness.
        disk->files["config"] = R"({"volume": 7, "deviceName": "Vita", "bitrate": 96})";
        ConfigJSON config("config", disk);
        CHECK(config.load());
        CHECK(!config.levelLoudness);
        config.levelLoudness = true;
        CHECK(config.save());
    }
    ConfigJSON config("config", disk);
    CHECK(config.load());
    CHECK(config.levelLoudness);
    CHECK(config.format == AudioFormat_OGG_VORBIS_96);
    CHECK_EQ(config.volume, 7);
    config.levelLoudness = false;
    CHECK(config.save() && config.load());
    CHECK(!config.levelLoudness);
    return check_report("config_test", 1);
}
