#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

class API;
class NetWorker;

// Covers by song, for the lists that keep only names: the queue and the songs
// saved on the Vita. The songs drawn in a frame are asked for together, on the
// network worker. GUI thread only, apart from the job it posts.
class SongCovers {
 public:
    SongCovers(API *api, NetWorker *net) : api_(api), net_(net) {}
    struct Answer {
        std::string url;     // "" while unknown, or when the song has none
        bool known = false;
        int waitedMs = 0;    // until it was known, or since it was asked for
    };
    Answer of(const std::string &uri);
    void learn(const std::string &uri, const std::string &url);
    // Between frames: sends what the last one asked for.
    void tick();

 private:
    struct Song {
        std::string url;
        bool known = false;
        uint64_t askedAtUs = 0;
        int waitedMs = 0;
    };
    API *api_;
    NetWorker *net_;
    std::map<std::string, Song> songs_;
    std::vector<std::string> wanted_;
    bool asking_ = false;
    int failures_ = 0;
    uint64_t retryAtUs_ = 0;
};
