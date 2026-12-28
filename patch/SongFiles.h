// Spotivita: what it takes to start a song without asking Spotify first which
// file it is. It comes with the lists on screen and with the songs played.
// In memory only: the audio keys never reach the memory card.
// Plain C++ with no cspot types, so tests/playback can run it on a PC.
#ifndef SPOTIVITA_SONG_FILES_H
#define SPOTIVITA_SONG_FILES_H

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace spotivita {

using Bytes = std::vector<uint8_t>;

struct SongFiles {
    std::string name, album, artist, imageUrl;
    int durationMs = 0;
    std::array<Bytes, 3> files;   // ids at 96, 160 and 320 kb/s, numbered as AudioFormat; empty: none
    Bytes keyFile, key;           // the last key Spotify gave, and the file it opens

    // The quality asked for, else the best one there is.
    const Bytes &file(int format) const {
        if (!files[format].empty()) return files[format];
        for (int i = 2; i > 0; i--) {
            if (!files[i].empty()) return files[i];
        }
        return files[0];
    }
};

// By gid. Only songs without a country restriction or an alternative: for the
// others SpotifyTrack asks Spotify and chooses. Any thread.
class SongFilesStore {
 public:
    void remember(const Bytes &gid, SongFiles song) {
        std::lock_guard<std::mutex> guard(mutex_);
        auto known = songs_.find(gid);
        if (known != songs_.end()) {
            song.keyFile = std::move(known->second.keyFile);
            song.key = std::move(known->second.key);
            known->second = std::move(song);
            return;
        }
        songs_[gid] = std::move(song);
        order_.push_back(gid);
        if (order_.size() <= kSongs) return;
        songs_.erase(order_.front());
        order_.pop_front();
    }

    void rememberKey(const Bytes &gid, const Bytes &file, const Bytes &key) {
        std::lock_guard<std::mutex> guard(mutex_);
        auto known = songs_.find(gid);
        if (known == songs_.end()) return;
        known->second.keyFile = file;
        known->second.key = key;
    }

    bool find(const Bytes &gid, SongFiles *song) {
        std::lock_guard<std::mutex> guard(mutex_);
        auto known = songs_.find(gid);
        if (known == songs_.end()) return false;
        *song = known->second;
        return true;
    }

    // Its file did not open: the ids may be old.
    void forget(const Bytes &gid) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (songs_.erase(gid) == 0) return;
        for (auto it = order_.begin(); it != order_.end(); ++it) {
            if (*it != gid) continue;
            order_.erase(it);
            return;
        }
    }

 private:
    static constexpr size_t kSongs = 1000;   // about half a megabyte
    std::mutex mutex_;
    std::map<Bytes, SongFiles> songs_;
    std::deque<Bytes> order_;   // the oldest first
};

inline SongFilesStore &songFiles() {
    static SongFilesStore store;
    return store;
}

}  // namespace spotivita

#endif
