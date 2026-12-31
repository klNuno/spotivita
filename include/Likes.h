#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "TrackLists.h"

// Which songs are in Liked Songs, and the presses on their hearts: shown at
// once, sent one after another, taken back when the request fails. GUI thread
// only.
class Likes {
 public:
    enum class Outcome { DONE, AGAIN, FAILED };

    // Until the list was read once, nobody knows what a heart should look like.
    bool known() const { return known_; }
    bool has(const std::string &uri) const { return std::binary_search(uris_.begin(), uris_.end(), uri); }

    static std::vector<std::string> sorted(const std::vector<TrackRow> &songs) {
        std::vector<std::string> out;
        out.reserve(songs.size());
        for (const auto &s : songs) out.push_back(s.uri);
        std::sort(out.begin(), out.end());
        return out;
    }
    // The list as Spotify or the memory card has it, sorted.
    void set(std::vector<std::string> uris) {
        uris_ = std::move(uris);
        known_ = true;
        for (const auto &p : presses_) show(p.song.uri, p.wanted);
    }

    // True if a request has to leave: none is on its way for this song.
    bool press(const TrackRow &song, bool on) {
        show(song.uri, on);
        auto p = find(song.uri);
        if (p == presses_.end()) {
            presses_.push_back({song, on, on, !on, true, 0});
            return true;
        }
        p->wanted = on;
        p->song = song;
        if (p->busy) return false;
        p->busy = true;
        p->sent = on;
        return true;
    }
    // The answer to it. AGAIN: the heart was pressed once more meanwhile, and
    // the opposite has to be asked for.
    Outcome answer(const std::string &uri, bool ok, uint64_t now) {
        auto p = find(uri);
        if (p == presses_.end()) return Outcome::DONE;
        p->busy = false;
        if (ok) {
            p->there = p->sent;
            p->at = now;
        }
        if (p->wanted == p->there) return Outcome::DONE;
        if (ok) {
            p->sent = p->wanted;
            p->busy = true;
            return Outcome::AGAIN;
        }
        p->wanted = p->there;
        show(uri, p->there);
        return Outcome::FAILED;
    }

    // A list asked for at `began` may lack what was accepted since, or just
    // before. True if it did.
    bool correct(std::vector<TrackRow> *songs, uint64_t began) {
        bool lacked = false;
        for (auto p = presses_.begin(); p != presses_.end();) {
            if (p->at != 0 && p->at + SETTLES_US >= began) {
                lacked |= change(songs, p->song, p->there);
            } else if (!p->busy) {
                p = presses_.erase(p);
                continue;
            }
            ++p;
        }
        return lacked;
    }

    // The last one added comes first. True if the list was another one.
    static bool change(std::vector<TrackRow> *songs, const TrackRow &song, bool on) {
        const auto same = [&song](const TrackRow &s) { return s.uri == song.uri; };
        const auto at = std::find_if(songs->begin(), songs->end(), same);
        if (on == (at != songs->end())) return false;
        if (on) songs->insert(songs->begin(), song);
        else songs->erase(std::remove_if(at, songs->end(), same), songs->end());
        uint32_t position = 0;
        for (auto &s : *songs) s.position = position++;
        return true;
    }

 private:
    static constexpr uint64_t SETTLES_US = 60000000;
    struct Press {
        TrackRow song;
        bool wanted, sent, there, busy;
        uint64_t at;
    };
    std::vector<std::string> uris_;
    std::vector<Press> presses_;
    bool known_ = false;

    std::vector<Press>::iterator find(const std::string &uri) {
        return std::find_if(presses_.begin(), presses_.end(), [&uri](const Press &p) { return p.song.uri == uri; });
    }
    void show(const std::string &uri, bool on) {
        const auto at = std::lower_bound(uris_.begin(), uris_.end(), uri);
        const bool here = at != uris_.end() && *at == uri;
        if (on && !here) uris_.insert(at, uri);
        if (!on && here) uris_.erase(at);
    }
};
