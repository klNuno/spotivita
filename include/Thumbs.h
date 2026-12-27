#pragma once

#include "Render.h"
#include <cstdint>
#include <map>
#include <string>

class NetWorker;

struct Thumb {
    vita2d_texture *tex = nullptr;
    int waitedMs = -1;   // -1: nothing to wait for
};

// Small covers and avatars for list rows and page headers. Each is fetched
// once on the image worker (disk cache first), decoded there, and kept as a
// texture until the cache grows past its limit, when the least recently drawn
// go first. GUI thread only, apart from the jobs it posts.
class ThumbCache {
 public:
    explicit ThumbCache(NetWorker *worker) : worker_(worker) {}
    ~ThumbCache();
    // The texture, or how long it has been awaited. The first call starts the
    // load; decoded no bigger than maxSide pixels. A load that failed starts
    // again later, for as long as the picture is drawn.
    Thumb get(const std::string &url, int maxSide);
    // The page colour that image gives (coverTint), 0 while it has none.
    ImU32 tint(const std::string &url, int maxSide);
    // Once per drawn frame, before the draws.
    void newFrame() { frame_++; }
    // Between frames: frees the textures past the limit.
    void trim();
    size_t size() const { return entries_.size(); }

 private:
    struct Entry {
        vita2d_texture *tex = nullptr;
        ImU32 tint = 0;
        uint32_t used = 0;
        bool loading = false;
        int failures = 0;
        uint64_t askedAtUs = 0, retryAtUs = 0;
    };
    Entry &load(const std::string &url, int maxSide);
    void fetch(const std::string &key, const std::string &url, int maxSide);

    NetWorker *worker_;
    std::map<std::string, Entry> entries_;
    uint32_t frame_ = 1;
};

// Drops the oldest files of the disk cache once it holds too many (image worker).
void prune_thumb_cache();
