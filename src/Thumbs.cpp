#include "Thumbs.h"
#include "CliFile.h"
#include "NetWorker.h"
#include "Utils.h"
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {

const char *THUMB_DIR = "ux0:data/cspot/thumbs";
// Textures kept: a 96 px thumbnail is 36 KB of GPU memory.
const size_t THUMB_KEEP = 96;
const size_t THUMB_DIR_MAX_FILES = 800;

// Covers from pickasso all end in "/en" or "/fr", so the file name is a hash
// of the whole URL, not its last segment.
std::string thumbPath(const std::string &url) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : url) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char name[24];
    snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(h));
    return std::string(THUMB_DIR) + "/" + name;
}

}  // namespace

ThumbCache::~ThumbCache() {
    for (auto &e : entries_) Render::free_texture(e.second.tex);
}

Thumb ThumbCache::get(const std::string &url, int maxSide) {
    if (url.empty()) return {};
    const Entry &e = load(url, maxSide);
    if (e.tex != nullptr) return {e.tex, -1};
    return {nullptr, static_cast<int>((sceKernelGetProcessTimeWide() - e.askedAtUs) / 1000)};
}

ImU32 ThumbCache::tint(const std::string &url, int maxSide) {
    return url.empty() ? 0 : load(url, maxSide).tint;
}

ThumbCache::Entry &ThumbCache::load(const std::string &url, int maxSide) {
    std::string key = std::to_string(maxSide) + ":" + url;
    const uint64_t now = sceKernelGetProcessTimeWide();
    Entry &e = entries_[key];
    e.used = frame_;
    if (e.askedAtUs == 0) e.askedAtUs = now;
    if (e.tex == nullptr && !e.loading && now >= e.retryAtUs) {
        e.loading = true;
        fetch(key, url, maxSide);
    }
    return e;
}

void ThumbCache::fetch(const std::string &key, const std::string &url, int maxSide) {
    NetWorker *w = worker_;
    worker_->post([this, w, key, url, maxSide] {
        std::string bytes;
        std::string path = thumbPath(url);
        bool cached = read_file(path, &bytes);
        if (!cached) {
            uint8_t *buf = nullptr;
            int len = image_get(url.c_str(), &buf);
            if (len > 0 && buf != nullptr) bytes.assign(reinterpret_cast<char*>(buf), len);
            free(buf);
        }
        Picture image = decode_image(bytes, maxSide);
        if (!image.empty() && !cached) {
            sceIoMkdir(THUMB_DIR, 0777);
            CliFile().writeFile(path, bytes);
        }
        const Color tint = coverTint(image);
        w->deliver([this, key, tint, image = std::move(image)] {
            auto found = entries_.find(key);
            if (found == entries_.end()) return;
            Entry &e = found->second;
            e.loading = false;
            e.tex = Render::texture_from_rgba(image.rgba.data(), image.w, image.h);
            if (e.tex != nullptr) {
                e.tint = IM_COL32(tint.r, tint.g, tint.b, 255);
                return;
            }
            // 1 s, then twice as long each time, up to about a minute.
            e.retryAtUs = sceKernelGetProcessTimeWide() + (1000000ULL << e.failures);
            if (e.failures < 6) e.failures++;
        });
    });
}

void ThumbCache::trim() {
    if (entries_.size() <= THUMB_KEEP) return;
    // Oldest first; never one still loading (its job delivers by key) or one
    // drawn in the last frame.
    std::vector<std::pair<uint32_t, std::string>> old;
    for (const auto &e : entries_) {
        if (!e.second.loading && e.second.used + 1 < frame_) old.push_back({e.second.used, e.first});
    }
    std::sort(old.begin(), old.end());
    size_t drop = entries_.size() - THUMB_KEEP * 3 / 4;
    for (size_t i = 0; i < old.size() && i < drop; i++) {
        auto it = entries_.find(old[i].second);
        Render::free_texture(it->second.tex);
        entries_.erase(it);
    }
}

void prune_thumb_cache() { prune_dir(THUMB_DIR, THUMB_DIR_MAX_FILES); }
