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

    // The account has it, and no request about it is on its way.
    bool settled(const std::string &uri) const {
        return has(uri) && std::none_of(presses_.begin(), presses_.end(),
                                        [&uri](const Press &p) { return p.busy && p.song.uri == uri; });
    }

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
        std::vector<TrackRow> in, out;
        for (auto p = presses_.begin(); p != presses_.end();) {
            if (p->at != 0 && p->at + SETTLES_US >= began) {
                (p->there ? in : out).push_back(p->song);
            } else if (!p->busy) {
                p = presses_.erase(p);
                continue;
            }
            ++p;
        }
        std::stable_sort(in.begin(), in.end(),
                         [](const TrackRow &a, const TrackRow &b) { return a.addedMs > b.addedMs; });
        const bool added = change(songs, in, true), removed = change(songs, out, false);
        return added || removed;
    }

    // Puts `some` on top of the list, in their order, or takes them out. True
    // if the list was another one. One pass: it may hold thousands of songs.
    static bool change(std::vector<TrackRow> *songs, const std::vector<TrackRow> &some, bool on) {
        const size_t before = songs->size();
        const std::vector<std::string> theirs = sorted(some);
        const auto among = [](const std::vector<std::string> &uris, const TrackRow &s) {
            return std::binary_search(uris.begin(), uris.end(), s.uri);
        };
        if (on) {
            std::vector<TrackRow> here, lacking;
            for (const auto &s : *songs) {
                if (among(theirs, s)) here.push_back(s);
            }
            const std::vector<std::string> known = sorted(here);
            for (const auto &s : some) {
                if (!among(known, s)) lacking.push_back(s);
            }
            songs->insert(songs->begin(), lacking.begin(), lacking.end());
        } else {
            songs->erase(std::remove_if(songs->begin(), songs->end(),
                                        [&](const TrackRow &s) { return among(theirs, s); }), songs->end());
        }
        if (songs->size() == before) return false;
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
