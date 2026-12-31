// The settings file that cspot and the app share.
#include <map>
#include <memory>
#include <string>
#include <type_traits>

#include "ConfigJSON.h"
#include "Equalizer.h"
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

// The engine does not see Equalizer.h: its settings file repeats the shape.
static_assert(std::is_same_v<decltype(ConfigJSON::equalizer), Equalizer::Levels> && Equalizer::kMost == 12);

int main() {
    auto disk = std::make_shared<Memory>();
    {
        // Saved by a version that did not know the loudness.
        disk->files["config"] = R"({"volume": 7, "deviceName": "Vita", "bitrate": 96})";
        ConfigJSON config("config", disk);
        CHECK(config.load());
        CHECK(!config.levelLoudness);
        CHECK(config.equalizer == Equalizer::Levels{});
        config.levelLoudness = true;
        config.equalizer = {6, -3, 0, 12, -12};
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
    CHECK((config.equalizer == Equalizer::Levels{6, -3, 0, 12, -12}));
    // Written by hand, cut short, or not text.
    disk->files["config"] = R"({"equalizer": "99,-99, 2,x"})";
    CHECK(config.load());
    CHECK((config.equalizer == Equalizer::Levels{12, -12, 2, 0, -12}));
    disk->files["config"] = R"({"equalizer": 7})";
    CHECK(config.load());
    CHECK((config.equalizer == Equalizer::Levels{12, -12, 2, 0, -12}));
    return check_report("config_test", 1);
}
