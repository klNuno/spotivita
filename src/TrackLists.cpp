// The songs of a list: what Spotify says of them, and the file that keeps their
// titles.
#include "TrackLists.h"

#include <psp2/io/stat.h>

#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "API.h"
#include "CliFile.h"
#include "Proto.h"
#include "Utils.h"

namespace {
bool isSong(const std::string &uri) { return uri.compare(0, strlen(SPOTIFY_TRACK_HEADER), SPOTIFY_TRACK_HEADER) == 0; }
}  // namespace

// Liked Songs page (collection PageResponse): items=1 { uri=1, added_at=2
// (seconds), is_removed=3 }, next_page_token=2. Appends the tracks, returns
// the next token ("" at the end).
std::string parseLikedPage(const std::string &body, std::vector<ListItem> *items) {
    const uint8_t *data = reinterpret_cast<const uint8_t*>(body.data());
    const uint8_t *end = data + body.size();
    for (auto &it : pbLenFields(data, end, 1)) {
        const uint8_t *ip = it.first, *ie = it.first + it.second;
        auto u = pbLenFields(ip, ie, 1);
        if (u.empty() || pbVarintField(ip, ie, 3) != 0) continue;
        std::string uri = pbString(u[0]);
        if (!isSong(uri)) continue;
        items->push_back({uri, static_cast<int64_t>(pbVarintField(ip, ie, 2)) * 1000});
    }
    auto next = pbLenFields(data, end, 2);
    return next.empty() ? std::string() : pbString(next[0]);
}

// Items of a SelectedListContent (rootlist or playlist), in order: contents=5
// { items=3 { uri=1, attributes=2 { timestamp=2 (ms) } } }. The whole list
// comes in one answer (a 3800-track playlist is about 330 KB).
std::vector<ListItem> parseListItems(const std::string &body, size_t limit) {
    std::vector<ListItem> out;
    const uint8_t *data = reinterpret_cast<const uint8_t*>(body.data());
    auto contents = pbLenFields(data, data + body.size(), 5);
    if (contents.empty()) return out;
    auto items = pbLenFields(contents[0].first, contents[0].first + contents[0].second, 3);
    for (auto &it : items) {
        if (out.size() >= limit) break;
        const uint8_t *ip = it.first, *ie = it.first + it.second;
        auto u = pbLenFields(ip, ie, 1);
        auto attrs = pbLenFields(ip, ie, 2);
        int64_t added = attrs.empty() ? 0 : static_cast<int64_t>(
            pbVarintField(attrs[0].first, attrs[0].first + attrs[0].second, 2));
        out.push_back({u.empty() ? std::string() : pbString(u[0]), added});
    }
    return out;
}

// Playable rows of a list (local files and episodes are left out), with the
// titles already known for their URIs.
std::vector<TrackRow> rowsFromItems(const std::vector<ListItem> &items,
                                    const std::vector<TrackRow> &known) {
    std::map<std::string, const TrackRow*> byUri;
    for (const auto &r : known) byUri[r.uri] = &r;
    std::vector<TrackRow> rows;
    rows.reserve(items.size());
    for (size_t k = 0; k < items.size(); k++) {
        if (!isSong(items[k].uri)) continue;
        TrackRow row;
        auto it = byUri.find(items[k].uri);
        if (it != byUri.end()) row = *it->second;
        row.uri = items[k].uri;
        row.position = static_cast<uint32_t>(k);
        row.addedMs = items[k].addedMs;
        rows.push_back(std::move(row));
    }
    return rows;
}

TrackRow *rowNear(std::vector<TrackRow> *rows, size_t at, const std::string &uri) {
    for (size_t away = 0; away <= rows->size() || away <= at; away++) {
        for (const size_t i : {at + away, at - away}) {   // below 0 is past the end
            if (i < rows->size() && (*rows)[i].uri == uri) return &(*rows)[i];
        }
    }
    return nullptr;
}

bool sameRows(const std::vector<TrackRow> &a, const std::vector<TrackRow> &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
        if (a[i].uri != b[i].uri || a[i].addedMs != b[i].addedMs) return false;
    }
    return true;
}

// The picture its owner chose, from ListAttributes (picture_size=13 { size=1,
// url=2 }, or picture=3, a file id), shared by a playlist and its decorated
// rootlist entry.
std::string playlistPicture(const PbField &attributes) {
    for (const auto &pic : pbLenFields(attributes, 13)) {
        auto url = pbLenFields(pic, 2);
        if (!url.empty()) return pbString(url[0]);
    }
    auto id = pbLenFields(attributes, 3);
    if (id.empty() || id[0].second != 20) return {};
    return "https://i.scdn.co/image/" + bytes_to_hex(pbString(id[0]));
}

ListHeader parseListHeader(const std::string &body) {
    ListHeader h;
    const uint8_t *data = reinterpret_cast<const uint8_t*>(body.data());
    const uint8_t *end = data + body.size();
    auto attrs = pbLenFields(data, end, 3);
    if (!attrs.empty()) {
        auto names = pbLenFields(attrs[0], 1);
        if (!names.empty()) h.name = pbString(names[0]);
        h.picture = playlistPicture(attrs[0]);
    }
    auto owner = pbLenFields(data, end, 16);
    if (!owner.empty()) h.owner = pbString(owner[0]);
    return h;
}

// Track cache: a first line "spotivita-tracks 2", then one row per line,
// tab-separated: uri, title, artist, album, duration ms, added ms, position.
static std::string trackCachePath(const std::string &uri) {
    if (uri == SAVED_FILE) return SAVED_FILE;
    const std::string id = uri == LIKED_SONGS_URI ? "liked" : uri.substr(uri.rfind(':') + 1);
    return std::string(TRACK_CACHE_DIR) + "/" + id + ".tsv";
}

std::string plainField(const std::string &s) {
    std::string out = s;
    for (char &c : out) {
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    }
    return out;
}

std::string trackTable(const std::vector<TrackRow> &rows) {
    std::string out = "spotivita-tracks 2\n";
    for (const auto &r : rows) {
        out += r.uri + "\t" + plainField(r.name) + "\t" + plainField(r.artist) + "\t" +
               plainField(r.album) + "\t" + std::to_string(r.durationMs) + "\t" +
               std::to_string(r.addedMs) + "\t" + std::to_string(r.position) + "\n";
    }
    return out;
}

void saveTrackCache(const std::string &uri, const std::vector<TrackRow> &rows) {
    sceIoMkdir(TRACK_CACHE_DIR, 0777);
    CliFile().writeFile(trackCachePath(uri), trackTable(rows));
}

std::vector<TrackRow> loadTrackCache(const std::string &uri) {
    std::vector<TrackRow> rows;
    std::string buf;
    if (!read_file(trackCachePath(uri), &buf)) return rows;
    size_t nl = buf.find('\n');
    if (nl == std::string::npos || buf.compare(0, nl, "spotivita-tracks 2") != 0) return rows;
    size_t p = nl + 1;
    while (p < buf.size()) {
        size_t e = buf.find('\n', p);
        if (e == std::string::npos) e = buf.size();
        std::vector<std::string> f;
        size_t s = p;
        while (s <= e && f.size() < 7) {
            size_t t = buf.find('\t', s);
            if (t == std::string::npos || t > e) t = e;
            f.push_back(buf.substr(s, t - s));
            s = t + 1;
        }
        p = e + 1;
        if (f.size() < 7 || !isSong(f[0])) continue;
        TrackRow r;
        r.uri = f[0];
        r.name = f[1];
        r.artist = f[2];
        r.album = f[3];
        r.durationMs = atoi(f[4].c_str());
        r.addedMs = strtoll(f[5].c_str(), nullptr, 10);
        r.position = static_cast<uint32_t>(strtoul(f[6].c_str(), nullptr, 10));
        rows.push_back(std::move(r));
    }
    return rows;
}
