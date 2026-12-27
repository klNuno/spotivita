#include "SongCovers.h"
#include "API.h"
#include "Catalog.h"
#include "NetWorker.h"
#include <psp2/kernel/processmgr.h>
#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {
const size_t SONGS_KEPT = 1000;
const size_t SONGS_PER_REQUEST = 50;
}  // namespace

SongCovers::Answer SongCovers::of(const std::string &uri) {
    const uint64_t now = sceKernelGetProcessTimeWide();
    Song &song = songs_[uri];
    if (song.known) return {song.url, true, song.waitedMs};
    if (song.askedAtUs == 0) song.askedAtUs = now;
    if (!asking_ && wanted_.size() < SONGS_PER_REQUEST &&
        std::find(wanted_.begin(), wanted_.end(), uri) == wanted_.end()) {
        wanted_.push_back(uri);
    }
    return {"", false, static_cast<int>((now - song.askedAtUs) / 1000)};
}

void SongCovers::learn(const std::string &uri, const std::string &url) {
    Song &song = songs_[uri];
    if (!song.known && song.askedAtUs != 0) {
        song.waitedMs = static_cast<int>((sceKernelGetProcessTimeWide() - song.askedAtUs) / 1000);
    }
    song.url = url;
    song.known = true;
}

void SongCovers::tick() {
    if (asking_) return;
    std::vector<std::string> uris = std::exchange(wanted_, {});
    if (songs_.size() > SONGS_KEPT) songs_.clear();
    if (uris.empty() || !api_->has_token() || sceKernelGetProcessTimeWide() < retryAtUs_) return;
    asking_ = true;
    net_->post([this, uris = std::move(uris)] {
        const ApiResult answer = api_->get_tracks_metadata(uris);
        std::map<std::string, TrackMeta> songs;
        if (answer.ok()) parseExtendedMetadata(answer.body, &songs);
        net_->deliver([this, uris, songs = std::move(songs), ok = answer.ok()] {
            asking_ = false;
            if (!ok) {
                // 1 s, then twice as long each time, up to about a minute.
                retryAtUs_ = sceKernelGetProcessTimeWide() + (1000000ULL << failures_);
                if (failures_ < 6) failures_++;
                return;
            }
            failures_ = 0;
            for (const auto &uri : uris) {
                auto it = songs.find(uri);
                learn(uri, it == songs.end() ? "" : it->second.coverUrl);
            }
        });
    });
}
