#include "PlaybackScreen.h"
#include "Font.h"
#include "Frames.h"
#include "Gui.h"
#include "GuiUtils.h"
#include "Input.h"
#include "Keyboard.h"
#include "Utils.h"
#include "Config.h"
#include "CliFile.h"
#include "Catalog.h"
#include "Mosaic.h"
#include "PlayQueue.h"
#include "Proto.h"
#include "Release.h"
#include "ScreenUtil.h"
#include "Thumbs.h"
#include "Widgets.h"
#include "Theme.h"
#include "PlayerSupport.h"
#include <psp2/power.h>
#include <imgui_vita2d/imgui_internal.h>
#include <psp2/ctrl.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <cJSON.h>
#include <Logger.h>
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

const char *stateName(LoadState s) {
    switch (s) {
        case LoadState::NONE: return "none";
        case LoadState::LOADING: return "loading";
        case LoadState::LOADED: return "loaded";
        case LoadState::FAILED: return "failed";
    }
    return "?";
}

std::string describeStatus(long status) {
    switch (status) {
        case -1:  return "Spotify changed its API. Update Spotivita.";
        case 0:   return "No connection to Spotify. Check the Wi-Fi.";
        case 401: return "Spotify session expired. Restart the app.";
        case 403: return "Spotify refused this action (Premium required).";
        case 404: return "Spotify could not find this item.";
        case 429: return "Spotify is rate limiting this app. Try again in a minute.";
        default:  return "Spotify error " + std::to_string(status) + ".";
    }
}

bool startsWith(const std::string &s, const char *prefix) {
    return s.compare(0, strlen(prefix), prefix) == 0;
}

int findPlaylist(const std::vector<Playlist> &pls, const std::string &uri) {
    for (size_t i = 0; i < pls.size(); i++) {
        if (pls[i].uri == uri) return static_cast<int>(i);
    }
    return -1;
}

// The console exports it, no header has it.
extern "C" int sceAVConfigGetConnectedAudioDevice(int *flags);

namespace {

constexpr char SAVED_FILE[] = "ux0:data/cspot/saved.tsv";
const char *PLAYLIST_CACHE_PATH = "ux0:data/cspot/playlists.json";
const char *COVER_CACHE_DIR = "ux0:data/cspot/cache";
// One file per opened playlist: its rows with titles, so a reopen (even of a
// 4000-track list) shows at once and only new tracks need metadata.
const char *TRACK_CACHE_DIR = "ux0:data/cspot/tracks";
const char *SORT_PREFS_PATH = "ux0:data/cspot/sorts.json";
// Tracks per extended-metadata request (about 900 bytes of answer each).
const size_t META_BATCH = 100;
// Track rows have a fixed height so only the visible ones are laid out.
const float TRACK_ROW_H = 60.0f;
// Lists longer than this get the fast-scroll thumb.
const size_t FAST_SCROLL_MIN = 40;
const char *const kSortNames[SORT_COUNT] = {
    "Custom order", "Title", "Artist", "Album", "Recently added", "Duration",
};
const char *const kSortKeys[SORT_COUNT] = {
    "custom", "title", "artist", "album", "added", "duration",
};
// On the sort button, where the full name does not fit.
const char *const kSortShort[SORT_COUNT] = {
    "Custom", "Title", "Artist", "Album", "Added", "Duration",
};
// How often the headphones are looked at, and their bits in the answer.
const uint64_t HEADPHONES_US = 100000;
// A newer release is looked for this long after the start, as on the PSP.
const uint64_t RELEASE_AFTER_US = 60000000ULL;
const int AUDIO_JACK = 0x4, AUDIO_BLUETOOTH = 0x10;
// Into a song, after its own requests: the next one's cover.
const int NEXT_COVER_MS = 12000;
// Files of 640 px covers, about 90 KB each.
const size_t COVER_CACHE_MAX_FILES = 200;
// Behind a page whose picture does not exist: Spotify's #535353.
const ImU32 BLANK_TINT = IM_COL32(83, 83, 83, 255);
// Songs read to make the picture of a playlist without one, and the wait after
// a failure.
const size_t PICTURE_SONGS = 100;
const uint64_t PICTURE_RETRY_US = 10000000ULL;
// The same for the song of another device.
const uint64_t REMOTE_RETRY_US = 2000000ULL;
// Waits double after each failure, this many times.
const int RETRY_DOUBLINGS = 5;
// Consecutive spclient failures before a name/metadata burst gives up: past
// that the network is down and grinding on only starves Mercury.
const int MAX_FAIL_STREAK = 5;
// Tracks handed to cspot per play: the whole queue goes into every Connect
// state frame, so a 500-track playlist plays from a window around the pick.
const size_t QUEUE_MAX = 100;
const size_t QUEUE_BEFORE = 10;
// Previous restarts the track past this point, like Spotify.
const int PREV_RESTART_MS = 3000;
// This Vita started playing last, yet the other device still plays after this
// long: Spotify did not stop it, so the app asks it to pause.
const uint64_t TAKEOVER_GRACE_US = 4000000ULL;
// How long Spotify may take to learn that this Vita plays.
const uint64_t OWN_START_US = 6000000ULL;

const char *START_GROUP = "spotify:start-group:";
const char *END_GROUP = "spotify:end-group:";
const char *ALBUM_HEADER = "spotify:album:";

std::string idFromUri(const std::string &uri, const char *prefix) {
    size_t n = strlen(prefix);
    return uri.compare(0, n, prefix) == 0 ? uri.substr(n) : uri;
}

// Folder names in the rootlist are form-encoded: '+' for space, %XX bytes.
std::string formDecode(const std::string &s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '+') {
            out += ' ';
        } else if (s[i] == '%' && i + 2 < s.size()) {
            char hex[3] = {s[i + 1], s[i + 2], 0};
            char *end = nullptr;
            long v = strtol(hex, &end, 16);
            if (end == hex + 2) {
                out += static_cast<char>(v);
                i += 2;
            } else {
                out += '%';
            }
        } else {
            out += s[i];
        }
    }
    return out;
}

// Builds a library in rootlist order: folders open and close around their
// playlists.
struct LibraryBuild {
    std::vector<Folder> folders;
    std::vector<Playlist> playlists;
    std::vector<LibraryEntry> order;
    int current = -1;

    void startFolder(const std::string &id, const std::string &name, int parent) {
        Folder f;
        f.id = id;
        f.name = name;
        f.parent = parent;
        folders.push_back(f);
        order.push_back({true, static_cast<int>(folders.size()) - 1});
    }
    void addPlaylist(const std::string &uri, const std::string &name, int folder, int length = 0) {
        Playlist p;
        p.uri = uri;
        p.name = name;
        p.folder = folder;
        p.length = length;
        playlists.push_back(std::move(p));
        order.push_back({false, static_cast<int>(playlists.size()) - 1});
    }
};

// The library is cached so a relaunch shows it at once; it is refreshed in
// the background as soon as a token exists. Format 2, in rootlist order:
//   {"v":2,"entries":[{"folder":id,"name":n,"parent":p} | {"uri":u,"name":n,"parent":p}]}
// with p the index of an earlier folder, -1 at the root. Format 1 was a flat
// array of {name, uri}.
LibraryBuild loadPlaylistCache() {
    LibraryBuild out;
    std::string buf;
    if (!read_file(PLAYLIST_CACHE_PATH, &buf)) return out;
    cJSON* root = cJSON_Parse(buf.c_str());
    if (!root) return out;
    cJSON* entries = cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "entries");
    cJSON* it = nullptr;
    cJSON_ArrayForEach(it, entries) {
        cJSON* nm = cJSON_GetObjectItem(it, "name");
        if (!cJSON_IsString(nm) || !nm->valuestring) continue;
        cJSON* pa = cJSON_GetObjectItem(it, "parent");
        int parent = cJSON_IsNumber(pa) ? pa->valueint : -1;
        if (parent < -1 || parent >= static_cast<int>(out.folders.size())) parent = -1;
        cJSON* ur = cJSON_GetObjectItem(it, "uri");
        cJSON* fo = cJSON_GetObjectItem(it, "folder");
        cJSON* im = cJSON_GetObjectItem(it, "image");
        if (cJSON_IsString(ur) && ur->valuestring) {
            cJSON* len = cJSON_GetObjectItem(it, "n");
            out.addPlaylist(ur->valuestring, nm->valuestring, parent,
                            cJSON_IsNumber(len) ? len->valueint : 0);
            if (cJSON_IsString(im) && im->valuestring) {
                out.playlists.back().imageUrl = im->valuestring;
                out.playlists.back().picture.known = true;
            }
        } else if (cJSON_IsString(fo) && fo->valuestring) {
            out.startFolder(fo->valuestring, nm->valuestring, parent);
        }
    }
    cJSON_Delete(root);
    return out;
}

std::string playlistCache(const std::vector<Folder>& folders, const std::vector<Playlist>& pls,
                          const std::vector<LibraryEntry>& order) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "v", 2);
    cJSON* entries = cJSON_CreateArray();
    for (const auto& e : order) {
        cJSON* o = cJSON_CreateObject();
        if (e.isFolder) {
            const Folder &fo = folders[e.index];
            cJSON_AddStringToObject(o, "folder", fo.id.c_str());
            cJSON_AddStringToObject(o, "name", fo.name.c_str());
            cJSON_AddNumberToObject(o, "parent", fo.parent);
        } else {
            const Playlist &p = pls[e.index];
            if (p.uri == LIKED_SONGS_URI) {
                cJSON_Delete(o);
                continue;
            }
            cJSON_AddStringToObject(o, "uri", p.uri.c_str());
            cJSON_AddStringToObject(o, "name", p.name.c_str());
            cJSON_AddNumberToObject(o, "parent", p.folder);
            if (p.length > 0) cJSON_AddNumberToObject(o, "n", p.length);
            if (!p.imageUrl.empty()) cJSON_AddStringToObject(o, "image", p.imageUrl.c_str());
        }
        cJSON_AddItemToArray(entries, o);
    }
    cJSON_AddItemToObject(root, "entries", entries);
    char* txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = txt ? txt : "";
    free(txt);
    return out;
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

// Rootlist (SelectedListContent, decorated): contents=5 { items=3 { uri=1 },
// meta_items=4 { attributes=2 { name=1 }, length=3 } }. Playlist names and
// track counts come from the meta items; a name stays "" when Spotify sent none.
LibraryBuild parseRootlist(const std::string &body) {
    LibraryBuild b;
    const uint8_t *data = reinterpret_cast<const uint8_t*>(body.data());
    auto contents = pbLenFields(data, data + body.size(), 5);
    if (contents.empty()) return b;
    const uint8_t *cp = contents[0].first, *ce = cp + contents[0].second;
    auto items = pbLenFields(cp, ce, 3);
    auto metas = pbLenFields(cp, ce, 4);
    std::vector<std::string> uris;
    size_t playlistCount = 0;
    for (auto &it : items) {
        auto u = pbLenFields(it.first, it.first + it.second, 1);
        uris.push_back(u.empty() ? std::string() : pbString(u[0]));
        if (startsWith(uris.back(), SPOTIFY_PLAYLIST_HEADER)) playlistCount++;
    }
    // One meta item per item, or per playlist: accept either layout.
    bool perItem = metas.size() == items.size();
    bool perPlaylist = !perItem && metas.size() == playlistCount;
    CSPOT_LOG(info, "rootlist: %d items, %d playlists, %d meta items",
              static_cast<int>(items.size()), static_cast<int>(playlistCount),
              static_cast<int>(metas.size()));
    size_t seen = 0;
    for (size_t k = 0; k < uris.size() && k < SPOTIFY_ROOTLIST_LENGTH; k++) {
        const std::string &u = uris[k];
        if (startsWith(u, START_GROUP)) {
            std::string rest = u.substr(strlen(START_GROUP));
            size_t colon = rest.find(':');
            std::string id = rest.substr(0, colon);
            std::string name = colon == std::string::npos ? "" : formDecode(rest.substr(colon + 1));
            b.startFolder(id, name.empty() ? std::string("Folder") : name, b.current);
            b.current = static_cast<int>(b.folders.size()) - 1;
        } else if (startsWith(u, END_GROUP)) {
            if (b.current >= 0) b.current = b.folders[b.current].parent;
        } else if (startsWith(u, SPOTIFY_PLAYLIST_HEADER)) {
            std::string name, picture;
            int length = 0;
            const std::pair<const uint8_t*, size_t> *m =
                perItem ? &metas[k] : (perPlaylist ? &metas[seen] : nullptr);
            if (m != nullptr) {
                auto attrs = pbLenFields(m->first, m->first + m->second, 2);
                if (!attrs.empty()) {
                    auto nm = pbLenFields(attrs[0].first, attrs[0].first + attrs[0].second, 1);
                    if (!nm.empty()) name = pbString(nm[0]);
                    picture = playlistPicture(attrs[0]);
                }
                length = static_cast<int>(pbVarintField(m->first, m->first + m->second, 3));
            }
            seen++;
            b.addPlaylist(u, name, b.current, length);
            Playlist &added = b.playlists.back();
            added.imageUrl = picture;
            added.picture.known = added.picture.own = !picture.empty();
        }
    }
    return b;
}

// One entry of a track list, before its metadata.
struct ListItem {
    std::string uri;
    int64_t addedMs;
};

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
        if (!startsWith(uri, SPOTIFY_TRACK_HEADER)) continue;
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
        if (!startsWith(items[k].uri, SPOTIFY_TRACK_HEADER)) continue;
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

bool sameRows(const std::vector<TrackRow> &a, const std::vector<TrackRow> &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
        if (a[i].uri != b[i].uri || a[i].addedMs != b[i].addedMs) return false;
    }
    return true;
}

// Header of a playlist opened from the catalog: attributes=3 { name=1,
// picture=13 { size=1, url=2 } }, owner_username=16.
struct ListHeader {
    std::string name, picture, owner;
};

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
std::string trackCachePath(const std::string &uri) {
    if (uri == SAVED_FILE) return SAVED_FILE;
    std::string id = uri == LIKED_SONGS_URI ? std::string("liked")
                                            : idFromUri(uri, SPOTIFY_PLAYLIST_HEADER);
    return std::string(TRACK_CACHE_DIR) + "/" + id + ".tsv";
}

std::string cacheField(const std::string &s) {
    std::string out = s;
    for (char &c : out) {
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    }
    return out;
}

std::string trackTable(const std::vector<TrackRow> &rows) {
    std::string out = "spotivita-tracks 2\n";
    for (const auto &r : rows) {
        out += r.uri + "\t" + cacheField(r.name) + "\t" + cacheField(r.artist) + "\t" +
               cacheField(r.album) + "\t" + std::to_string(r.durationMs) + "\t" +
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
        if (f.size() < 7 || !startsWith(f[0], SPOTIFY_TRACK_HEADER)) continue;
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

// Sort choices: {"<playlist uri>": [mode, descending]}.
std::map<std::string, std::pair<int, bool>> loadSortPrefs() {
    std::map<std::string, std::pair<int, bool>> out;
    std::string buf;
    if (!read_file(SORT_PREFS_PATH, &buf)) return out;
    cJSON *root = cJSON_Parse(buf.c_str());
    for (cJSON *it = root ? root->child : nullptr; it != nullptr; it = it->next) {
        if (!cJSON_IsArray(it) || cJSON_GetArraySize(it) < 2 || it->string == nullptr) continue;
        int mode = cJSON_GetArrayItem(it, 0)->valueint;
        if (mode < 0 || mode >= SORT_COUNT) continue;
        out[it->string] = {mode, cJSON_IsTrue(cJSON_GetArrayItem(it, 1))};
    }
    cJSON_Delete(root);
    return out;
}

std::string sortPrefsJson(const std::map<std::string, std::pair<int, bool>> &prefs) {
    cJSON *root = cJSON_CreateObject();
    for (const auto &p : prefs) {
        cJSON *a = cJSON_CreateArray();
        cJSON_AddItemToArray(a, cJSON_CreateNumber(p.second.first));
        cJSON_AddItemToArray(a, cJSON_CreateBool(p.second.second));
        cJSON_AddItemToObject(root, p.first.c_str(), a);
    }
    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = txt ? txt : "";
    free(txt);
    return out;
}

// ASCII case-insensitive; other bytes compare as they are.
int compareNoCase(const std::string &a, const std::string &b) {
    size_t n = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0; i < n; i++) {
        int ca = tolower(static_cast<unsigned char>(a[i]));
        int cb = tolower(static_cast<unsigned char>(b[i]));
        if (ca != cb) return ca - cb;
    }
    return static_cast<int>(a.size()) - static_cast<int>(b.size());
}

std::string lowerAscii(const std::string &s) {
    std::string out = s;
    for (char &c : out) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return out;
}

// First character of s, upper-cased when ASCII ("#" for digits and signs).
std::string initial(const std::string &s) {
    if (s.empty()) return "?";
    unsigned char c = static_cast<unsigned char>(s[0]);
    if (c < 0x80) {
        return isalpha(c) ? std::string(1, static_cast<char>(toupper(c))) : std::string("#");
    }
    size_t n = 1;
    while (n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n++;
    return s.substr(0, n);
}

// Bubble next to the fast-scroll thumb: where in the sort order the thumb is.
std::string scrollLabel(const TrackRow &row, int sort, size_t viewRow) {
    switch (sort) {
        case SORT_TITLE: return initial(row.name);
        case SORT_ARTIST: return initial(row.artist);
        case SORT_ALBUM: return initial(row.album);
        case SORT_ADDED: {
            if (row.addedMs <= 0) return "?";
            time_t t = static_cast<time_t>(row.addedMs / 1000);
            struct tm tmv;
            gmtime_r(&t, &tmv);
            char b[16];
            snprintf(b, sizeof(b), "%04d-%02d", tmv.tm_year + 1900, tmv.tm_mon + 1);
            return b;
        }
        case SORT_DURATION: {
            int s = row.durationMs / 1000;
            char b[16];
            snprintf(b, sizeof(b), "%d:%02d", s / 60, s % 60);
            return b;
        }
        default: return "#" + std::to_string(viewRow + 1);
    }
}

// "3797 songs, 11 h 20 min"
std::string listSummary(size_t count, int64_t totalMs) {
    std::string out = std::to_string(count) + (count == 1 ? " song" : " songs");
    int64_t min = totalMs / 60000;
    if (min >= 60) {
        out += ", " + std::to_string(min / 60) + " h " + std::to_string(min % 60) + " min";
    } else if (min > 0) {
        out += ", " + std::to_string(min) + " min";
    }
    return out;
}

}  // namespace

PlaybackScreen::PlaybackScreen(GUI *gui)
    : Screen(gui), songCovers(&gui->api, &gui->net), lastTint(BLANK_TINT), thumbs(&gui->images) {
    // Cached library: it shows at once, and tick() refreshes it once the token
    // exists (a playlist made on the phone since the last run shows up then).
    saved = loadTrackCache(SAVED_FILE);
    sortPrefs = loadSortPrefs();
    shuffleSeed = static_cast<unsigned>(sceKernelGetProcessTimeWide());
    LibraryBuild cached = loadPlaylistCache();
    bool haveCache = !cached.order.empty();
    setLibrary(std::move(cached.folders), std::move(cached.playlists), std::move(cached.order));
    if (haveCache) {
        libraryState = LoadState::LOADED;
    }
    gui->net.post([] { prune_dir(COVER_CACHE_DIR, COVER_CACHE_MAX_FILES); });
    gui->images.post([] { prune_thumb_cache(); });
}

PlaybackScreen::~PlaybackScreen() {
    release(&cover);
    release(&oldCover);
}

void PlaybackScreen::tick() {
    gui->player.refresh(&local);
    const bool remoteNow = remoteShown(local);
    // Album and artists of the track shown, for the cover and its buttons.
    const std::string &nowUri = remoteNow ? remote.trackUri : local.uri;
    if (startsWith(nowUri, SPOTIFY_TRACK_HEADER) && nowUri != nowLinks.uri) {
        const std::string uri = nowUri;
        nowLinks = TrackLinks();
        nowLinks.uri = uri;
        nowLinks.state = LoadState::LOADING;
        nowPending = 0;
        fetchLinks(uri);
    }
    thumbs.trim();
    songCovers.tick();
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (nowUri != coverOf) {
        coverOf = nowUri;
        if (!coverLoaded) coverAskedAtUs = now;
    }
    const std::string imageUrl = remoteNow ? remoteSnapshot().imageUrl : local.imageUrl;
    if (imageUrl != coverUrl) {
        if (coverLoaded) {
            coverAskedAtUs = now;
            release(&oldCover);
            oldCover = cover;
            cover = Cover();
            coverLoaded = false;
        }
        if (imageUrl.empty()) release(&oldCover);
        coverUrl = imageUrl;
        coverRetryAtUs = 0;
        coverFailures = 0;
        if (!imageUrl.empty()) {
            // In a run of skips, only the picture of the song it stops on.
            const bool skipping = now < coverChangedAtUs + 1000000;
            coverChangedAtUs = now;
            if (skipping) {
                coverRetryAtUs = now + 400000;
                Frames::within(400);
            } else {
                fetchCover(imageUrl);
            }
        }
    } else if (coverRetryAtUs != 0 && now >= coverRetryAtUs) {
        coverRetryAtUs = 0;
        if (oldCover.large != nullptr) coverAskedAtUs = now;   // it stays while this one loads
        fetchCover(coverUrl);
    } else if (!remoteNow) {
        prepareNextCover();
    }
    if (oldCover.large != nullptr && (coverLoaded ? coverIn.at() >= 1 : now >= coverAskedAtUs + COVER_HOLD_MS * 1000)) {
        release(&oldCover);
    }
    if (libraryUnsaved && !gui->net.busy()) {
        libraryUnsaved = false;
        save(PLAYLIST_CACHE_PATH, playlistCache(folders, playlists, order));
    }
    signInWebApi();
    // Once per run, as soon as a token exists: fetch the library, or refresh
    // the cached one.
    if (!libraryRefreshed && gui->api.has_token()) {
        libraryRefreshed = true;
        loadLibrary();
    }
    watchReleases();
    tickPlayback();
}

// The memory card takes tens of milliseconds, several frames: never on the GUI
// thread. One worker thread, so the last save is the one that stays.
void PlaybackScreen::save(const char *path, std::string data) {
    if (data.empty()) return;
    gui->net.post([path, data = std::move(data)] { CliFile().writeFile(path, data); }, true);
}

// One try used to be all there was: the library then said "Signing in" until
// the app was closed.
void PlaybackScreen::signInWebApi() {
    if (!gui->cspot_started || gui->api.has_token() || webApi == WebApi::ASKING || webApi == WebApi::REFUSED) return;
    if (sceKernelGetProcessTimeWide() < webApiRetryAtUs) return;
    webApi = WebApi::ASKING;
    GUI *g = gui;
    gui->net.post([this, g] {
        const API::SignIn result = g->api.sign_in();
        g->net.deliver([this, result] {
            if (result == API::SignIn::DONE) {
                webApi = WebApi::WAITING;
                webApiFailures = 0;
                return;
            }
            webApi = result == API::SignIn::REFUSED ? WebApi::REFUSED : WebApi::FAILED;
            // 2 s, then twice as long each time, up to about a minute.
            webApiRetryAtUs = sceKernelGetProcessTimeWide() + (2000000ULL << webApiFailures);
            if (webApiFailures < 5) webApiFailures++;
        });
    }, true);
}

void PlaybackScreen::tickPlayback() {
    if (gui->externalQueue.exchange(false)) {
        queueUris.clear();
        queueNames.clear();
        originalOrder.clear();
        queueNext = 0;
        queueSent++;
        shuffleOn = false;
        Frames::within(0);
    }
    if (gui->queueEnded.exchange(false)) {
        continueQueue();
    }
    gui->player.refresh(&local);
    const PlayerModel::Snapshot &snap = local;
    if (snap.starts != queueHeard) {
        queueHeard = snap.starts;
        // The player knows, unless this list replaced its own meanwhile.
        const size_t told = queueFrom + std::max(0, snap.queueIndex);
        const size_t at = closest(queueUris, snap.uri, snap.queueIndex < 0 ? queueAt : told);
        if (at < queueUris.size()) queueAt = at;
    }
    tickConnect(snap);
    lookAtHeadphones();
    // Only a phone moves this one: without a word, the Vita just seems quiet.
    if (snap.volume != volumeTold) {
        const int percent = (snap.volume * 100 + 32767) / 65535;
        if (volumeTold >= 0) gui->toast("Volume " + std::to_string(percent) + "%, set in Spotify.");
        volumeTold = snap.volume;
    }
    if (sleepAtUs == 0 && !sleepEndOfTrack) return;
    bool due = sleepAtUs != 0 && sceKernelGetProcessTimeWide() >= sleepAtUs;
    // End of track: just before it ends, or once another one took its place
    // (a skip, or a tick that came too late).
    if (sleepEndOfTrack) {
        due |= snap.name != sleepTrack;
        due |= snap.durationMs > 0 && !snap.paused && snap.positionMs >= snap.durationMs - 400;
    }
    if (!due) return;
    sleepAtUs = 0;
    sleepEndOfTrack = false;
    gui->pauseCallback();
    gui->toast("Sleep timer: paused.");
}

void PlaybackScreen::setLibrary(std::vector<Folder> f, std::vector<Playlist> p,
                                std::vector<LibraryEntry> o) {
    // Liked Songs leads the library, like in Spotify.
    Playlist liked;
    liked.name = "Liked Songs";
    liked.uri = LIKED_SONGS_URI;
    p.insert(p.begin(), std::move(liked));
    for (auto &e : o) {
        if (!e.isFolder) e.index++;
    }
    o.insert(o.begin(), LibraryEntry{false, 0});

    // Keep the tracks already loaded (a running job finds its playlist by URI)
    // and the view the user is in.
    std::string openUri = openIndex >= 0 && openIndex < static_cast<int>(playlists.size())
                              ? playlists[openIndex].uri : "";
    std::string folderId = openFolder >= 0 && openFolder < static_cast<int>(folders.size())
                               ? folders[openFolder].id : "";
    for (auto &np : p) {
        int i = findPlaylist(playlists, np.uri);
        if (i >= 0) {
            np.tracks = std::move(playlists[i].tracks);
            np.tracksState = playlists[i].tracksState;
            np.fresh = playlists[i].fresh;
            np.filter = playlists[i].filter;
            if (np.imageUrl.empty()) {
                np.imageUrl = playlists[i].imageUrl;
                np.picture = playlists[i].picture;
            }
        }
        auto pref = sortPrefs.find(np.uri);
        if (pref != sortPrefs.end()) {
            np.sort = pref->second.first;
            np.sortDesc = pref->second.second;
        }
    }
    // Albums and playlists opened from the catalog stay after the library.
    for (auto &old : playlists) {
        if (old.external && findPlaylist(p, old.uri) < 0) p.push_back(std::move(old));
    }
    viewDirty = true;
    folders = std::move(f);
    playlists = std::move(p);
    order = std::move(o);
    openIndex = openUri.empty() ? -1 : findPlaylist(playlists, openUri);
    openFolder = -1;
    for (size_t k = 0; k < folders.size() && !folderId.empty(); k++) {
        if (folders[k].id == folderId) openFolder = static_cast<int>(k);
    }
}

// ---------------------------------------------------------------- network

PlaybackScreen::CoverImages PlaybackScreen::coverImages(const std::string &file) {
    CoverImages out;
    out.large = decode_image(file, COVER_LARGE);
    out.pane = shrink(out.large, COVER_PANE);
    out.mini = shrink(out.pane, COVER_MINI);
    out.tint = coverTint(out.mini);
    return out;
}

PlaybackScreen::Cover PlaybackScreen::upload(const CoverImages &images) {
    auto texture = [](const Picture &i) { return Render::texture_from_rgba(i.rgba.data(), i.w, i.h); };
    Cover out;
    out.large = texture(images.large);
    out.pane = texture(images.pane);
    out.mini = texture(images.mini);
    out.tint = IM_COL32(images.tint.r, images.tint.g, images.tint.b, 255);
    return out;
}

void PlaybackScreen::release(Cover *old) {
    for (auto **texture : {&old->large, &old->pane, &old->mini}) {
        Render::free_texture(*texture);
        *texture = nullptr;
    }
}

bool PlaybackScreen::coverUnknown() const {
    return remoteMode && !remote.trackUri.empty() &&
           (remoteTrack.uri != remote.trackUri || !remoteTrack.settled);
}

Art PlaybackScreen::coverArt(const PlayerModel::Snapshot &snap, vita2d_texture *Cover::*size) const {
    Art art;
    if (coverLoaded && !snap.imageUrl.empty()) {
        art.image = Render::tex_id(cover.*size);
        art.shade = fade(COL_WHITE, coverIn.at());
        art.under = Render::tex_id(oldCover.*size);
    } else if (oldCover.large != nullptr && !snap.imageUrl.empty()) {
        // The next one is a few frames away: a blank between the two flashed.
        art.image = Render::tex_id(oldCover.*size);
        Frames::within(COVER_HOLD_MS);
    } else if (!snap.imageUrl.empty() || coverUnknown()) {
        art.waitedMs = static_cast<int>((sceKernelGetProcessTimeWide() - coverAskedAtUs) / 1000);
    }
    return art;
}

ImU32 PlaybackScreen::pageTint(const PlayerModel::Snapshot &snap) const {
    return snap.imageUrl.empty() && !coverUnknown() ? BLANK_TINT : lastTint;
}

Art PlaybackScreen::pictureArt(const std::string &url, int side, Blank blank, int waitedMs) {
    Art art;
    art.blank = blank;
    const Thumb thumb = thumbs.get(url, side);
    art.image = Render::tex_id(thumb.tex);
    if (thumb.waitedMs >= 0) art.waitedMs = waitedMs + thumb.waitedMs;
    return art;
}

Art PlaybackScreen::songArt(const std::string &uri, const std::string &url) {
    if (!url.empty()) return pictureArt(url, 96, Blank::SONG);
    const SongCovers::Answer cover = songCovers.of(uri);
    Art art = pictureArt(cover.url, 96, Blank::SONG, cover.waitedMs);
    if (!cover.known) art.waitedMs = cover.waitedMs;
    return art;
}

Art PlaybackScreen::listArt(Playlist *list, int side) {
    if (list->uri == LIKED_SONGS_URI) return iconArt(ICON_FA_HEART, COL_LIKED, COL_WHITE);
    const bool album = startsWith(list->uri, ALBUM_HEADER);
    if (!list->picture.known) askPicture(list);
    Art art = pictureArt(list->imageUrl, side, album ? Blank::ALBUM : Blank::SONG, list->picture.waitedMs);
    if (list->imageUrl.empty() && !list->picture.known) {
        art.waitedMs = static_cast<int>((sceKernelGetProcessTimeWide() - list->picture.askedAtUs) / 1000);
    }
    return art;
}

// A playlist whose owner chose no picture: Spotify's applications show the
// covers of its first four albums.
void PlaybackScreen::askPicture(Playlist *list) {
    auto &picture = list->picture;
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (picture.askedAtUs == 0) picture.askedAtUs = now;
    if (startsWith(list->uri, ALBUM_HEADER)) {
        // Comes with the track list (ensureTracks).
        picture.known = !list->imageUrl.empty() || list->tracksState == LoadState::LOADED ||
                        list->tracksState == LoadState::FAILED;
        return;
    }
    if (picture.asking || now < picture.retryAtUs || !gui->api.has_token()) return;
    picture.asking = true;
    std::vector<std::string> songs;
    for (size_t i = 0; i < list->tracks.size() && i < PICTURE_SONGS; i++) songs.push_back(list->tracks[i].uri);
    GUI *g = gui;
    gui->net.post([this, g, uri = list->uri, songs] {
        std::vector<std::string> uris = songs, covers;
        std::string url;
        bool ok = true, own = false;
        long status = 0;
        if (uris.empty()) {
            const ApiResult answer = g->api.get_playlist(idFromUri(uri, SPOTIFY_PLAYLIST_HEADER), PICTURE_SONGS);
            ok = answer.ok();
            status = answer.status;
            if (ok) {
                url = parseListHeader(answer.body).picture;
                own = !url.empty();
                for (const auto &item : parseListItems(answer.body, PICTURE_SONGS)) {
                    if (startsWith(item.uri, SPOTIFY_TRACK_HEADER)) uris.push_back(item.uri);
                }
            }
        }
        // The first dozen songs nearly always hold four albums.
        size_t count = 12;
        for (size_t at = 0; ok && !own && at < uris.size() && covers.size() < MOSAIC_COVERS; at += count, count = 50) {
            const std::vector<std::string> batch(uris.begin() + at, uris.begin() + std::min(uris.size(), at + count));
            const ApiResult answer = g->api.get_tracks_metadata(batch);
            ok = answer.ok();
            status = answer.status;
            if (!ok) break;
            std::map<std::string, TrackMeta> metas;
            parseExtendedMetadata(answer.body, &metas);
            for (const auto &song : batch) addCover(&covers, metas[song].coverUrl);
        }
        if (ok && !own) url = playlistMosaic(covers);
        // Private, deleted: Spotify will not say more later.
        const bool refused = status >= 400 && status < 500 && status != 401 && status != 408 && status != 429;
        g->net.deliver([this, uri, url, ok, own, refused] {
            const int i = findPlaylist(playlists, uri);
            if (i < 0) return;
            auto &found = playlists[i].picture;
            const uint64_t now = sceKernelGetProcessTimeWide();
            found.asking = false;
            if (refused) {
                found.known = true;
                return;
            }
            if (!ok) {
                found.retryAtUs = now + (PICTURE_RETRY_US << found.failures);
                if (found.failures < RETRY_DOUBLINGS) found.failures++;
                return;
            }
            found.known = true;
            found.own = own;
            if (playlists[i].imageUrl.empty()) found.waitedMs = static_cast<int>((now - found.askedAtUs) / 1000);
            if (playlists[i].imageUrl == url) return;
            playlists[i].imageUrl = url;
            libraryUnsaved |= !playlists[i].external;
        });
    });
}

// Album covers have one identifier per size, which differ by a prefix. The
// expanded player needs more pixels than the 300 cspot and the catalog name.
std::string largeCoverUrl(const std::string &url) {
    static const std::string normal = "ab67616d00001e02", large = "ab67616d0000b273";
    size_t at = url.find(normal);
    return at == std::string::npos ? std::string() : std::string(url).replace(at, normal.size(), large);
}

// Images worker. The file of a cover, from the card or from Spotify; empty when
// neither has it.
std::string coverFile(const std::string &url, bool *cached) {
    std::string bytes;
    *cached = read_file(cover_art_path(url), &bytes);
    if (*cached) return bytes;
    uint8_t *buf = NULL;
    int len = image_get(url.c_str(), &buf);
    if (len > 0 && buf != NULL) bytes.assign(reinterpret_cast<char*>(buf), len);
    free(buf);
    return bytes;
}

// The cover of the song that comes next goes to the card while this one plays,
// so that it shows with the first sound.
void PlaybackScreen::prepareNextCover() {
    if (local.uri.empty() || local.uri == nextCoverAfter || !coverLoaded) return;
    if (local.positionMs < NEXT_COVER_MS || gui->images.busy()) return;
    if (!inQueue() || queueAt + 1 == queueUris.size()) return;
    const SongCovers::Answer cover = songCovers.of(queueUris[queueAt + 1]);
    if (!cover.known) return;
    nextCoverAfter = local.uri;
    if (cover.url.empty()) return;
    const std::string large = largeCoverUrl(cover.url);
    gui->images.post([url = large.empty() ? cover.url : large] {
        bool cached = false;
        const std::string bytes = coverFile(url, &cached);
        if (!cached && !bytes.empty()) CliFile().writeFile(cover_art_path(url), bytes);
    });
}

void PlaybackScreen::fetchCover(const std::string &url) {
    GUI *g = gui;
    gui->images.post([this, g, url] {
        CoverImages images;
        std::string bytes, file;
        for (const std::string &from : {largeCoverUrl(url), url}) {
            if (from.empty()) continue;
            bool cached = false;
            bytes = coverFile(from, &cached);
            images = coverImages(bytes);
            if (images.large.empty()) continue;
            if (!cached) file = cover_art_path(from);
            break;
        }
        g->images.deliver([this, url, images = std::move(images)] {
            if (url != coverUrl) return;
            if (images.large.empty()) {
                // 1 s, then twice as long each time, up to about a minute.
                coverRetryAtUs = sceKernelGetProcessTimeWide() + (1000000ULL << coverFailures);
                if (coverFailures < 6) coverFailures++;
                return;
            }
            release(&cover);
            cover = upload(images);
            coverLoaded = true;
            lastTint = cover.tint;
            coverIn.start();
        });
        // On screen first.
        if (!file.empty()) CliFile().writeFile(file, bytes);
    }, true);   // before the thumbnails
}

void PlaybackScreen::loadLibrary() {
    if (!gui->api.has_token()) {
        gui->toast("Not connected to Spotify yet.");
        return;
    }
    bool cached = libraryState == LoadState::LOADED;
    if (!cached) libraryState = LoadState::LOADING;
    libraryError.clear();
    int gen = ++libraryGen;
    namesLeft = 0;
    std::map<std::string, std::string> known;
    for (const auto &p : playlists) known[p.uri] = p.name;

    GUI *g = gui;
    gui->net.post([this, g, gen, known, cached] {
        ApiResult r = g->api.get_rootlist();
        if (gen != libraryGen) return;
        if (!r.ok()) {
            long status = r.status;
            g->net.deliver([this, gen, status, cached] {
                if (gen != libraryGen) return;
                libraryError = describeStatus(status);
                libraryState = cached ? LoadState::LOADED : LoadState::FAILED;
                if (cached) gui->toast("Could not refresh the library. " + libraryError);
            });
            return;
        }
        // Names the rootlist did not carry: one request per playlist below,
        // showing the cached name meanwhile.
        LibraryBuild b = parseRootlist(r.body);
        std::vector<std::string> uris;
        for (auto &p : b.playlists) {
            if (!p.name.empty()) continue;
            auto it = known.find(p.uri);
            p.name = it != known.end() ? it->second : std::string("Playlist");
            uris.push_back(p.uri);
        }
        auto shared = std::make_shared<LibraryBuild>(std::move(b));
        int missing = static_cast<int>(uris.size());
        g->net.deliver([this, gen, shared, missing] {
            if (gen != libraryGen) return;
            setLibrary(std::move(shared->folders), std::move(shared->playlists),
                       std::move(shared->order));
            libraryState = LoadState::LOADED;
            namesLeft = missing;
            if (missing == 0) save(PLAYLIST_CACHE_PATH, playlistCache(folders, playlists, order));
        });
        if (missing == 0) return;

        // Names (and the first track URIs, which come in the same response),
        // one playlist at a time, streamed into the list as they resolve.
        int failStreak = 0;
        for (const auto &uri : uris) {
            if (gen != libraryGen) return;
            ApiResult d = g->api.get_playlist(idFromUri(uri, SPOTIFY_PLAYLIST_HEADER));
            ListHeader header;
            std::vector<TrackRow> rows;
            if (d.ok()) {
                failStreak = 0;
                header = parseListHeader(d.body);
                rows = rowsFromItems(parseListItems(d.body, SPOTIFY_PLAYLIST_TRACK_LIMIT), {});
            } else if (++failStreak >= MAX_FAIL_STREAK) {
                CSPOT_LOG(error, "playlist names: %d failures in a row, stopping", failStreak);
                break;
            }
            g->net.deliver([this, gen, uri, header, rows] {
                if (gen != libraryGen) return;
                if (namesLeft > 0) namesLeft--;
                int i = findPlaylist(playlists, uri);
                if (i < 0) return;
                if (!header.name.empty()) playlists[i].name = header.name;
                if (!header.picture.empty()) {
                    playlists[i].imageUrl = header.picture;
                    playlists[i].picture.known = playlists[i].picture.own = true;
                }
                if (playlists[i].tracks.empty() && !rows.empty()) {
                    playlists[i].tracks = rows;
                    playlists[i].fresh = true;
                    if (i == openIndex) viewDirty = true;
                }
            });
        }
        g->net.deliver([this, gen] {
            if (gen != libraryGen) return;
            namesLeft = 0;
            save(PLAYLIST_CACHE_PATH, playlistCache(folders, playlists, order));
        });
    });
}

// Only one playlist streams its titles at a time. Bumping the generation stops
// the running job; its playlist goes back to NONE so reopening resumes it.
void PlaybackScreen::cancelTrackLoads() {
    tracksGen++;
    for (auto &p : playlists) {
        if (p.tracksState == LoadState::LOADING) p.tracksState = LoadState::NONE;
    }
}

void PlaybackScreen::openPlaylist(int index) {
    if (index < 0 || index >= static_cast<int>(playlists.size())) return;
    openList(playlists[index].uri);
}

// A playlist opens from its cache file at once. Then, once per run, the whole
// track list is fetched (one request, or Liked Songs page by page) and merged
// with the titles already known, and the missing titles come in batches of
// META_BATCH through extended-metadata. An album's track list comes from its
// metadata. Lists from the catalog keep no cache file.
void PlaybackScreen::ensureTracks(int index) {
    if (index < 0 || index >= static_cast<int>(playlists.size())) return;
    Playlist &pl = playlists[index];
    if (pl.tracksState == LoadState::LOADED || pl.tracksState == LoadState::LOADING) return;
    cancelTrackLoads();
    pl.tracksState = LoadState::LOADING;
    int gen = tracksGen;
    std::string uri = pl.uri;
    std::vector<TrackRow> known = pl.tracks;
    bool fresh = pl.fresh;
    bool external = pl.external;

    GUI *g = gui;
    gui->net.post([this, g, gen, uri, known, fresh, external] {
        // Replaces the GUI copy when it still holds the same list, or when
        // rows is the fresh list from Spotify.
        auto deliverRows = [this, g, uri](const std::vector<TrackRow> &rows, bool isFresh) {
            g->net.deliver([this, uri, rows, isFresh] {
                int i = findPlaylist(playlists, uri);
                if (i < 0) return;
                Playlist &p = playlists[i];
                if (isFresh || p.tracks.empty() || sameRows(p.tracks, rows)) {
                    p.tracks = rows;
                    if (isFresh) {
                        p.fresh = true;
                        // Its first songs may have changed.
                        if (!p.picture.own) p.picture.known = false;
                    }
                    if (i == openIndex) viewDirty = true;
                }
            });
        };
        std::vector<TrackRow> rows = known;
        bool dirty = false;

        // Titles saved by an earlier run.
        bool missing = rows.empty();
        for (const auto &r : rows) missing |= r.name.empty();
        if (missing && !external) {
            std::vector<TrackRow> cached = loadTrackCache(uri);
            if (rows.empty()) {
                rows = std::move(cached);
            } else if (!cached.empty()) {
                std::map<std::string, const TrackRow*> byUri;
                for (const auto &c : cached) byUri[c.uri] = &c;
                for (auto &r : rows) {
                    auto it = byUri.find(r.uri);
                    if (!r.name.empty() || it == byUri.end()) continue;
                    r.name = it->second->name;
                    r.artist = it->second->artist;
                    r.album = it->second->album;
                    r.durationMs = it->second->durationMs;
                }
            }
            if (!rows.empty()) deliverRows(rows, false);
        }

        if (!fresh) {
            std::vector<ListItem> items;
            long failed = 0;
            if (uri == LIKED_SONGS_URI) {
                std::string token;
                do {
                    ApiResult d = g->api.get_liked_page(token, SPOTIFY_LIKED_PAGE);
                    if (!d.ok()) {
                        failed = d.status != 0 ? d.status : -2;
                        break;
                    }
                    token = parseLikedPage(d.body, &items);
                } while (!token.empty() && items.size() < SPOTIFY_LIKED_LIMIT && gen == tracksGen);
            } else if (startsWith(uri, ALBUM_HEADER)) {
                ApiResult d = g->api.get_extended({uri}, EXT_ALBUM_V4);
                AlbumMeta album;
                bool ok = false;
                if (d.ok()) {
                    auto entities = parseExtendedEntities(d.body);
                    auto it = entities.find(uri);
                    ok = it != entities.end() && parseAlbumMeta(it->second, &album);
                }
                if (ok) {
                    for (const auto &t : album.trackUris) items.push_back({t, 0});
                    std::string sub = album.type + (album.year > 0 ? ", " + std::to_string(album.year) : "");
                    g->net.deliver([this, uri, album, sub] {
                        int i = findPlaylist(playlists, uri);
                        if (i < 0) return;
                        Playlist &p = playlists[i];
                        if (!album.name.empty()) p.name = album.name;
                        p.subtitle = sub;
                        if (!album.coverUrl.empty()) p.imageUrl = album.coverUrl;
                        p.picture.known = p.picture.own = true;
                        if (!album.artists.empty()) p.artists = album.artists;
                    });
                } else {
                    failed = d.ok() ? 404 : (d.status != 0 ? d.status : -2);
                }
            } else {
                ApiResult d = g->api.get_playlist(idFromUri(uri, SPOTIFY_PLAYLIST_HEADER));
                if (d.ok()) {
                    items = parseListItems(d.body, SPOTIFY_PLAYLIST_TRACK_LIMIT);
                    ListHeader h = parseListHeader(d.body);
                    g->net.deliver([this, uri, h] {
                        int i = findPlaylist(playlists, uri);
                        if (i < 0) return;
                        Playlist &p = playlists[i];
                        if (!h.name.empty()) p.name = h.name;
                        if (!h.picture.empty()) {
                            p.imageUrl = h.picture;
                            p.picture.known = p.picture.own = true;
                        }
                        if (p.external && p.subtitle.empty() && !h.owner.empty()) p.subtitle = "By " + h.owner;
                    });
                } else {
                    failed = d.status != 0 ? d.status : -2;
                }
            }
            if (gen != tracksGen) return;
            if (failed != 0) {
                long status = failed == -2 ? 0 : failed;
                bool haveRows = !rows.empty();
                g->net.deliver([this, uri, status, haveRows] {
                    int i = findPlaylist(playlists, uri);
                    if (i < 0) return;
                    if (!haveRows) playlists[i].tracksState = LoadState::FAILED;
                    gui->toast((haveRows ? "Showing the saved list. " : "") + describeStatus(status));
                });
                if (!haveRows) return;
            } else {
                std::vector<TrackRow> merged = rowsFromItems(items, rows);
                dirty = !sameRows(merged, rows);
                rows = std::move(merged);
                deliverRows(rows, true);
            }
        }

        std::vector<size_t> todo;
        for (size_t k = 0; k < rows.size(); k++) {
            if (rows[k].name.empty()) todo.push_back(k);
        }
        int failStreak = 0;
        for (size_t b = 0; b < todo.size(); b += META_BATCH) {
            if (gen != tracksGen) {
                if (dirty && !external) saveTrackCache(uri, rows);
                return;
            }
            size_t e = std::min(todo.size(), b + META_BATCH);
            std::vector<std::string> uris;
            for (size_t j = b; j < e; j++) uris.push_back(rows[todo[j]].uri);
            ApiResult m = g->api.get_tracks_metadata(uris);
            if (!m.ok()) {
                CSPOT_LOG(error, "extended-metadata -> %ld", m.status);
                if (++failStreak >= MAX_FAIL_STREAK) {
                    long status = m.status;
                    g->net.deliver([this, status] { gui->toast(describeStatus(status)); });
                    break;
                }
                b -= META_BATCH;   // same batch again
                continue;
            }
            failStreak = 0;
            std::map<std::string, TrackMeta> metas;
            parseExtendedMetadata(m.body, &metas);
            std::vector<std::pair<size_t, TrackRow>> done;
            for (size_t j = b; j < e; j++) {
                TrackRow &r = rows[todo[j]];
                auto it = metas.find(r.uri);
                if (it != metas.end() && !it->second.name.empty()) {
                    r.name = it->second.name;
                    r.artist = it->second.artist;
                    r.album = it->second.album;
                    r.durationMs = it->second.durationMs;
                } else {
                    r.name = "Unavailable";   // removed from Spotify, or not in this country
                }
                done.push_back({todo[j], r});
            }
            dirty = true;
            g->net.deliver([this, uri, done] {
                int i = findPlaylist(playlists, uri);
                if (i < 0) return;
                auto &tracks = playlists[i].tracks;
                for (const auto &d : done) {
                    if (d.first < tracks.size() && tracks[d.first].uri == d.second.uri) {
                        tracks[d.first] = d.second;
                    }
                }
                if (i == openIndex) viewDirty = true;
            });
        }
        if (dirty && !external) saveTrackCache(uri, rows);
        g->net.deliver([this, uri, gen] {
            int i = findPlaylist(playlists, uri);
            if (i >= 0 && gen == tracksGen) playlists[i].tracksState = LoadState::LOADED;
        });
    });
}

void PlaybackScreen::reportPlayerError(long status) {
    if (status >= 200 && status < 300) return;
    gui->toast(describeStatus(status));
}

// ---------------------------------------------------------------- open list

void PlaybackScreen::buildView() {
    viewOf = openIndex;
    viewDirty = false;
    view.clear();
    viewMissing = 0;
    viewTotalMs = 0;
    if (openIndex < 0 || openIndex >= static_cast<int>(playlists.size())) return;
    const Playlist &pl = playlists[openIndex];
    const std::vector<TrackRow> &t = pl.tracks;
    std::string needle = lowerAscii(pl.filter);
    view.reserve(t.size());
    for (size_t i = 0; i < t.size(); i++) {
        const TrackRow &r = t[i];
        if (r.name.empty()) viewMissing++;
        if (!needle.empty() && (r.name.empty() ||
                                (lowerAscii(r.name).find(needle) == std::string::npos &&
                                 lowerAscii(r.artist).find(needle) == std::string::npos &&
                                 lowerAscii(r.album).find(needle) == std::string::npos))) {
            continue;
        }
        view.push_back(static_cast<uint32_t>(i));
        viewTotalMs += r.durationMs;
    }
    const int mode = pl.sort;
    const bool desc = pl.sortDesc;
    auto primary = [mode](const TrackRow &a, const TrackRow &b) -> int {
        switch (mode) {
            case SORT_TITLE: return compareNoCase(a.name, b.name);
            case SORT_ARTIST: {
                int c = compareNoCase(a.artist, b.artist);
                return c != 0 ? c : compareNoCase(a.album, b.album);
            }
            case SORT_ALBUM: return compareNoCase(a.album, b.album);
            case SORT_ADDED: return a.addedMs < b.addedMs ? -1 : (a.addedMs > b.addedMs ? 1 : 0);
            case SORT_DURATION: return a.durationMs - b.durationMs;
            default: return 0;
        }
    };
    std::stable_sort(view.begin(), view.end(), [&](uint32_t x, uint32_t y) {
        const TrackRow &a = t[x], &b = t[y];
        // Rows without metadata (not loaded yet, or unavailable) stay at the
        // end of a sorted list.
        bool ma = a.durationMs == 0, mb = b.durationMs == 0;
        if (mode != SORT_CUSTOM && mode != SORT_ADDED && ma != mb) return mb;
        int c = primary(a, b);
        if (c == 0) c = a.position < b.position ? -1 : (a.position > b.position ? 1 : 0);
        return desc ? c > 0 : c < 0;
    });
}

// The same order again flips its direction, like Spotify.
void PlaybackScreen::setSort(int mode) {
    if (openIndex < 0 || openIndex >= static_cast<int>(playlists.size())) return;
    if (mode < 0 || mode >= SORT_COUNT) return;
    Playlist &pl = playlists[openIndex];
    if (pl.sort == mode) {
        pl.sortDesc = !pl.sortDesc;
    } else {
        pl.sort = mode;
        pl.sortDesc = mode == SORT_ADDED;   // newest first
    }
    if (pl.sort == SORT_CUSTOM && !pl.sortDesc) {
        sortPrefs.erase(pl.uri);
    } else {
        sortPrefs[pl.uri] = {pl.sort, pl.sortDesc};
    }
    // At once: a few hundred bytes, for a choice somebody just made.
    CliFile().writeFile(SORT_PREFS_PATH, sortPrefsJson(sortPrefs));
    viewDirty = true;
    scrollToRow = 0;
}

// Playback runs locally through cspot: the Web API player endpoints answer 429
// to tokens minted for this client, whatever the request rate. The app keeps
// the whole list (queueUris, in play order, already shuffled when shuffling)
// and hands cspot a window of it at a time.
void PlaybackScreen::playView(size_t row, bool shuffle) {
    if (openIndex < 0 || openIndex >= static_cast<int>(playlists.size())) return;
    if (viewDirty || viewOf != openIndex) buildView();
    const Playlist &pl = playlists[openIndex];
    if (view.empty()) {
        gui->toast(pl.tracks.empty() ? "Tracks are still loading." : "No song matches this filter.");
        return;
    }
    std::vector<std::string> uris;
    uris.reserve(view.size());
    queueNames.clear();
    for (uint32_t i : view) {
        const auto &row = pl.tracks[i];
        queueNames[row.uri] = {row.name, row.artist, row.durationMs, ""};
        uris.push_back(row.uri);
    }
    playUris(std::move(uris), row, shuffle,
             pl.uri == LIKED_SONGS_URI ? "spotify:user:" + gui->api.user() + ":collection" : pl.uri);
}

void PlaybackScreen::playUris(std::vector<std::string> uris, size_t row, bool shuffle,
                              const std::string &context) {
    if (uris.empty()) return;
    size_t start = row < uris.size() ? row : 0;
    originalOrder.clear();
    if (shuffle) originalOrder = uris;
    if (shuffle) {
        size_t first = row < uris.size() ? row : static_cast<size_t>(rand_r(&shuffleSeed)) % uris.size();
        std::swap(uris[0], uris[first]);
        for (size_t k = uris.size() - 1; k > 1; k--) {
            size_t j = 1 + static_cast<size_t>(rand_r(&shuffleSeed)) % k;
            std::swap(uris[k], uris[j]);
        }
        start = 0;
    }
    queueContext = context;
    queueUris = std::move(uris);
    shuffleOn = shuffle;
    sendWindow(start);
}

void PlaybackScreen::sendWindow(size_t start, bool reorder) {
    if (start >= queueUris.size()) return;
    size_t from = start > QUEUE_BEFORE ? start - QUEUE_BEFORE : 0;
    if (queueUris.size() > QUEUE_MAX && from + QUEUE_MAX > queueUris.size()) {
        from = queueUris.size() - QUEUE_MAX;
    }
    size_t to = std::min(queueUris.size(), from + QUEUE_MAX);
    std::vector<std::string> window(queueUris.begin() + from, queueUris.begin() + to);
    queueNext = to;
    queueFrom = from;
    queueAt = start;
    queueSent++;
    auto part = to < queueUris.size() ? spotivita::QueueWindow::More :
                from > 0 ? spotivita::QueueWindow::Last : spotivita::QueueWindow::Whole;
    gui->playTracksCallback(window, queueContext, static_cast<uint32_t>(start - from), part, shuffleOn, reorder);
}

// cspot reached the end of its window (or next was pressed on its last track).
void PlaybackScreen::continueQueue() {
    if (queueNext < queueUris.size()) {
        sendWindow(queueNext);
    } else if (repeatMode == 1 && !queueUris.empty()) {
        sendWindow(0);
    }
}

void PlaybackScreen::locateCurrent(const PlayerModel::Snapshot& snap) {
    if (openIndex < 0 || openIndex >= static_cast<int>(playlists.size())) return;
    if (viewDirty || viewOf != openIndex) buildView();
    const Playlist &pl = playlists[openIndex];
    for (size_t r = 0; r < view.size() && !snap.name.empty(); r++) {
        const TrackRow &t = pl.tracks[view[r]];
        if (snap.uri.empty() ? t.name == snap.name : t.uri == snap.uri) {
            scrollToRow = static_cast<int>(r);
            return;
        }
    }
    gui->toast(snap.name.empty() ? "Nothing is playing." : "The song playing is not in this list.");
}

void PlaybackScreen::sendSeek(int ms) {
    gui->seekCallback(ms);
}

void PlaybackScreen::playFrom(int ms, const PlayerModel::Snapshot &snap) {
    if (remoteMode) {
        remoteCommand("seek_to", ms);
        if (snap.paused) remoteCommand("resume");
    } else {
        gui->player.setPosition(ms);
        gui->playFromCallback(ms);
    }
}

void PlaybackScreen::lookAtHeadphones() {
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (now - headphonesAtUs < HEADPHONES_US) return;
    headphonesAtUs = now;
    int devices = 0;
    if (sceAVConfigGetConnectedAudioDevice(&devices) < 0) return;
    if (devices != audioDevices) CSPOT_LOG(info, "Sound goes to 0x%x", static_cast<unsigned>(devices));
    audioDevices = devices;
    if (!headphones.left((devices & (AUDIO_JACK | AUDIO_BLUETOOTH)) != 0) || local.paused) return;
    gui->pauseCallback();
    gui->toast("Paused: the headphones came out.");
}

void PlaybackScreen::toggleShuffle(const std::string &uri) {
    const size_t current = closest(queueUris, uri, queueAt);
    if (queueUris.empty()) {
        shuffleOn = !shuffleOn;
        gui->shuffleCallback(shuffleOn);
        return;
    }
    if (current == queueUris.size() || (shuffleOn && originalOrder.empty())) return;
    if (!shuffleOn) {
        originalOrder = queueUris;
        std::swap(queueUris[0], queueUris[current]);
        for (size_t last = queueUris.size() - 1; last > 1; --last) {
            size_t pick = 1 + static_cast<size_t>(rand_r(&shuffleSeed)) % last;
            std::swap(queueUris[last], queueUris[pick]);
        }
        shuffleOn = true;
        sendWindow(0, true);
    } else {
        queueUris = std::move(originalOrder);
        shuffleOn = false;
        sendWindow(closest(queueUris, uri, 0), true);
    }
}

void PlaybackScreen::sendRepeat(int mode) {
    gui->repeatCallback(mode);
}

// ---------------------------------------------------------------- connect

bool PlaybackScreen::otherActive() const {
    return remote.valid && !remote.activeId.empty() && remote.activeId != DEVICE_ID;
}

bool PlaybackScreen::remoteShown(const PlayerModel::Snapshot& local) const {
    // A song just started here and paused: Spotify still names the device
    // that played before.
    const uint64_t now = sceKernelGetProcessTimeWide();
    const bool ownStart = localStartUs > remoteStartUs && now - localStartUs < OWN_START_US;
    return otherActive() && local.paused && !local.loading && !ownStart;
}

void PlaybackScreen::tickConnect(const PlayerModel::Snapshot& local) {
    uint64_t now = sceKernelGetProcessTimeWide();
    bool localPlaying = !local.paused && !local.loading && local.durationMs > 0;
    if (localPlaying && !localWasPlaying) localStartUs = now;
    localWasPlaying = localPlaying;

    if (gui->connect.version() != connectVersion) {
        const ConnectState s = gui->connect.snapshot();
        connectVersion = s.version;
        remote = s;
        // A device starts playing when a cluster first names it active and
        // playing; later clusters about the same playback change nothing.
        std::string playing = s.playing && otherActive() ? s.activeId : "";
        if (!playing.empty() && playing != otherPlayingId) remoteStartUs = now;
        // Not when the news stopped: the first cluster after that would pass
        // for a start and pause this Vita.
        if (s.valid) otherPlayingId = playing;
        if (otherActive() && startsWith(s.trackUri, "spotify:track:") && s.trackUri != remoteTrack.uri) {
            fetchRemoteTrack(s.trackUri);
        }
    }
    if (remoteTrack.retryAtUs != 0 && now >= remoteTrack.retryAtUs && remoteTrack.uri == remote.trackUri &&
        otherActive()) {
        fetchRemoteTrack(remote.trackUri);
    }
    if (!localPlaying || !otherActive() || !remote.playing) return;
    if (remoteStartUs > localStartUs) {
        // The other device started last: this one steps aside, like Spotify.
        if (handledRemoteStart == remoteStartUs) return;
        handledRemoteStart = remoteStartUs;
        CSPOT_LOG(info, "connect: %s started, pausing here", remote.deviceName.c_str());
        gui->yieldCallback();
        gui->toast("Playing on " + remote.deviceName + ", paused here.");
    } else if (now - localStartUs > TAKEOVER_GRACE_US && handledLocalStart != localStartUs) {
        handledLocalStart = localStartUs;
        CSPOT_LOG(info, "connect: %s still plays, pausing it", remote.deviceName.c_str());
        remoteCommand("pause");
        gui->toast("Paused " + remote.deviceName + ".");
    }
}

// The pane for the other device: the cluster's metadata when it has some,
// else what fetchRemoteTrack found for its URI.
PlayerModel::Snapshot PlaybackScreen::remoteSnapshot() const {
    PlayerModel::Snapshot s;
    s.uri = remote.trackUri;
    bool meta = remoteTrack.uri == remote.trackUri;
    s.name = !remote.title.empty() ? remote.title : (meta ? remoteTrack.name : "");
    s.artist = !remote.artist.empty() ? remote.artist : (meta ? remoteTrack.artist : "");
    s.album = meta ? remoteTrack.album : "";
    s.imageUrl = !remote.imageUrl.empty() ? remote.imageUrl : (meta ? remoteTrack.imageUrl : "");
    s.durationMs = remote.durationMs > 0 ? remote.durationMs : (meta ? remoteTrack.durationMs : 0);
    int64_t pos = remote.positionMs;
    if (remote.playing) pos += static_cast<int64_t>((sceKernelGetProcessTimeWide() - remote.receivedAtUs) / 1000);
    if (s.durationMs > 0 && pos > s.durationMs) pos = s.durationMs;
    s.positionMs = pos < 0 ? 0 : static_cast<int>(pos);
    s.paused = !remote.playing;
    s.volume = remote.volume >= 0 ? remote.volume : local.volume;
    return s;
}

void PlaybackScreen::fetchRemoteTrack(const std::string &uri) {
    const int failures = remoteTrack.uri == uri ? remoteTrack.failures : 0;
    remoteTrack = RemoteTrack();
    remoteTrack.uri = uri;
    remoteTrack.failures = failures;
    GUI *g = gui;
    gui->net.post([this, g, uri] {
        ApiResult m = g->api.get_tracks_metadata({uri});
        std::map<std::string, TrackMeta> metas;
        if (m.ok()) parseExtendedMetadata(m.body, &metas);
        const TrackMeta t = metas[uri];
        g->net.deliver([this, uri, t, ok = m.ok()] {
            if (remoteTrack.uri != uri) return;
            if (!ok) {
                remoteTrack.retryAtUs = sceKernelGetProcessTimeWide() + (REMOTE_RETRY_US << remoteTrack.failures);
                if (remoteTrack.failures < RETRY_DOUBLINGS) remoteTrack.failures++;
                return;
            }
            remoteTrack.settled = true;
            remoteTrack.name = t.name;
            remoteTrack.artist = t.artist;
            remoteTrack.album = t.album;
            remoteTrack.imageUrl = t.coverUrl;
            remoteTrack.durationMs = t.durationMs;
        });
    }, true);
}

// Sent to the device the pane shows. The local copy of the cluster moves at
// once, so the button and the clock answer before Spotify does.
void PlaybackScreen::remoteCommand(const std::string &endpoint, int64_t valueMs) {
    if (!otherActive()) return;
    uint64_t now = sceKernelGetProcessTimeWide();
    if (endpoint == "pause" || endpoint == "resume" || endpoint == "seek_to") {
        int64_t pos = remote.positionMs;
        if (remote.playing) pos += static_cast<int64_t>((now - remote.receivedAtUs) / 1000);
        remote.positionMs = endpoint == "seek_to" ? valueMs : pos;
        remote.receivedAtUs = now;
        if (endpoint != "seek_to") remote.playing = endpoint == "resume";
        if (endpoint == "resume") remoteStartUs = now;
    }
    if (!presses.press({remote.activeId, remote.deviceName, endpoint, valueMs, now})) return;
    GUI *g = gui;
    gui->net.post([this, g] {
        RemotePresses::Press press;
        while (presses.next(&press, sceKernelGetProcessTimeWide())) {
            if (g->connect.command(press.device, press.endpoint, press.valueMs)) continue;
            g->net.deliver([g, name = press.name] { g->toast("Could not reach " + name + "."); });
        }
    }, true);
}

// Moves the other device's playback to this Vita (Spotify sends cspot a load
// frame with its queue and position).
void PlaybackScreen::playHere() {
    if (!otherActive()) return;
    std::string name = remote.deviceName;
    GUI *g = gui;
    gui->net.post([g, name] {
        if (g->connect.transfer(DEVICE_ID)) return;
        g->net.deliver([g, name] { g->toast("Could not take playback from " + name + "."); });
    }, true);
    gui->toast("Moving playback here.");
}

// ---------------------------------------------------------------- drawing

void PlaybackScreen::previous(const PlayerModel::Snapshot& snap) {
    bool restart = snap.positionMs > PREV_RESTART_MS && snap.durationMs > 0;
    if (remoteMode) {
        if (restart) {
            remoteCommand("seek_to", 0);
        } else {
            remoteCommand("skip_prev");
        }
    } else if (restart) {
        gui->player.setPosition(0);
        sendSeek(0);
    } else {
        gui->prevCallback();
    }
}

void PlaybackScreen::togglePlay(const PlayerModel::Snapshot& snap) {
    if (remoteMode) {
        remoteCommand(snap.paused ? "resume" : "pause");
    } else {
        gui->playToggleCallback();
    }
}

void PlaybackScreen::skipNext() {
    if (remoteMode) {
        remoteCommand("skip_next");
    } else {
        gui->nextCallback();
    }
}

bool PlaybackScreen::goBack() {
    if (tab == Tab::QUEUE || tab == Tab::LYRICS || tab == Tab::SAVED) {
        tab = returnTab;
        syncOpen();
        return true;
    }
    if (tab == Tab::LOG) {
        tab = Tab::SETTINGS;
        return true;
    }
    std::vector<Page> *stack = pageStack();
    if (stack != nullptr && !stack->empty()) {
        Page popped = stack->back();
        stack->pop_back();
        const Page *top = topPage();
        // Stop streaming titles for a list nobody looks at.
        if (popped.kind == Page::LIST && (top == nullptr || top->kind != Page::LIST || top->uri != popped.uri)) {
            cancelTrackLoads();
        }
        syncOpen();
        return true;
    }
    if (tab != Tab::LIBRARY) return false;
    if (openFolder >= 0 && openFolder < static_cast<int>(folders.size())) {
        openFolder = folders[openFolder].parent;
        return true;
    }
    return false;
}

// Back arrow and a title on one line, for playlists, folders and the log.
bool PlaybackScreen::drawBackHeader(const std::string &title, float avail) {
    const bool back = backButton(gui->small_icon_font);
    ImGui::SameLine();
    ImGui::PushFont(gui->font_bold);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (Theme::aero() ? 1.0f : 8.0f));
    ImGui::TextUnformatted(fitText(gui->font_bold, title, avail - 72.0f).c_str());
    ImGui::PopFont();
    return back;
}

void PlaybackScreen::drawLibrary(const PlayerModel::Snapshot&, float avail) {
    bool inFolder = openFolder >= 0 && openFolder < static_cast<int>(folders.size());
    const bool tiles = homeTiles && !Theme::aero() && !inFolder;
    if (inFolder) {
        if (drawBackHeader(folders[openFolder].name, avail)) {
            goBack();
            return;
        }
    } else {
        ImGui::PushFont(gui->font_bold);
        ImGui::TextUnformatted(tiles ? "Home" : "Your Library");
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0.0f, 4.0f));

    if (namesLeft > 0) {
        Spinner("Updating playlists...");
    }
    int shown = 0;
    int pick = -1;
    auto row = [&](const char *id, const std::string &name, const std::string &sub,
                   Art art, Playlist *list = nullptr) {
        float width = avail;
        if (tiles) {
            width = (avail - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (shown % 2) ImGui::SameLine();
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + width, p.y + LIST_ROW_H},
                                                       COL_TILE, 6);
        }
        // Only rows on screen fetch their picture.
        if (list != nullptr && ImGui::IsRectVisible({width, LIST_ROW_H})) art = listArt(list, 96);
        return listRow(id, name, tiles ? "" : sub, width, COL_TEXT, gui->log_font, &art, gui->small_icon_font);
    };
    for (size_t k = 0; k < order.size(); k++) {
        const LibraryEntry &e = order[k];
        std::string id = "##e" + std::to_string(k);
        if (e.isFolder) {
            const Folder &f = folders[e.index];
            if (f.parent != openFolder) continue;
            int count = 0;
            for (const auto &p : playlists) count += p.folder == e.index ? 1 : 0;
            for (const auto &c : folders) count += c.parent == e.index ? 1 : 0;
            std::string sub = std::to_string(count) + (count == 1 ? " item" : " items");
            if (row(id.c_str(), f.name, sub, iconArt(ICON_FA_FOLDER, COL_CARD, COL_GREY))) pick = k;
        } else {
            Playlist &p = playlists[e.index];
            if (p.folder != openFolder) continue;
            size_t count = p.tracks.empty() ? static_cast<size_t>(p.length) : p.tracks.size();
            std::string sub = count > 0 ? "Playlist, " + std::to_string(count) +
                                              (count == 1 ? " song" : " songs")
                                        : std::string("Playlist");
            if (row(id.c_str(), p.name, sub, Art(), &p)) pick = k;
        }
        shown++;
    }
    if (pick >= 0) {
        const LibraryEntry &e = order[pick];
        if (e.isFolder) openFolder = e.index;
        else openPlaylist(e.index);
    }
    if (inFolder && shown == 0) {
        greyText("This folder is empty.");
    }
    if (inFolder) return;
    if (row("##saved", "Saved on this Vita", std::to_string(saved.size()) + " saved",
            iconArt(ICON_FA_HEART, COL_CARD, COL_GREENV))) {
        showExtra(Tab::SAVED);
    }
    if (libraryState == LoadState::LOADING) {
        Spinner("Loading your playlists...");
    } else if (!gui->api.has_token() && libraryState != LoadState::LOADED) {
        if (webApi == WebApi::REFUSED) {
            greyText("Spotify refused to open your library. Music sent from your phone still plays. "
                     "To get the library: Settings, Unlink this Spotify account, then sign in with a code.");
        } else if (webApi == WebApi::FAILED) {
            greyText("Spotify did not open your library. Trying again...");
        } else {
            greyText(gui->cspot_started ? "Signing in to Spotify..." : "Connecting to Spotify...");
        }
    } else if (libraryState == LoadState::FAILED) {
        greyText(libraryError.empty() ? "Could not load your playlists." : libraryError);
        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        if (retryButton("Try again")) {
            loadLibrary();
        }
    } else if (libraryState == LoadState::LOADED && order.size() <= 1) {
        greyText("No playlists yet.");
    }
}

// Play, shuffle play, sort menu, filter, and a button that scrolls to the song
// playing.
void PlaybackScreen::drawPlaylistActions(Playlist &pl, const PlayerModel::Snapshot& snap, float) {
    const float h = 44.0f;
    if (pillButton("Play##playall", ImVec2(96.0f, h), COL_GREENV, COL_ON)) {
        playView(SIZE_MAX, false);
    }
    ImGui::SameLine();
    ImGui::PushFont(gui->small_icon_font);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, h * 0.5f);
    bool shuffle = iconButton(ICON_FA_RANDOM "##shuffleplay", ImVec2(48.0f, h), COL_TEXT, COL_CARD);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    if (shuffle) playView(SIZE_MAX, true);
    ImGui::SameLine();

    // Sort button: the order's short name, and an arrow for its direction.
    ImFont *font = ImGui::GetFont();
    const char *shortName = kSortShort[pl.sort];
    float textW = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, shortName).x;
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(16.0f, 4.0f));
    bool openSort = pillButton((std::string(shortName) + "##sortbtn").c_str(),
                               ImVec2(textW + 56.0f, h), COL_CARD, COL_TEXT);
    ImGui::PopStyleVar(2);
    ImVec2 sortMin = ImGui::GetItemRectMin(), sortMax = ImGui::GetItemRectMax();
    ImFont *icon = gui->small_icon_font;
    ImGui::GetWindowDrawList()->AddText(
        icon, icon->FontSize, ImVec2(sortMax.x - 34.0f, sortMin.y + (h - icon->FontSize) * 0.5f),
        pl.sort == SORT_CUSTOM ? COL_GREY : COL_GREENV,
        pl.sortDesc ? ICON_FA_SORT_AMOUNT_DOWN : ICON_FA_SORT_AMOUNT_UP);
    if (openSort) ImGui::OpenPopup("##sort");
    ImGui::SameLine();

    ImGui::PushFont(gui->small_icon_font);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, h * 0.5f);
    bool find = iconButton(ICON_FA_SEARCH "##filter", ImVec2(48.0f, h),
                           pl.filter.empty() ? COL_TEXT : COL_GREENV, COL_CARD);
    ImGui::SameLine();
    bool locate = iconButton(ICON_FA_CROSSHAIRS "##locate", ImVec2(48.0f, h), COL_TEXT, COL_CARD);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    if (find) {
        std::string uri = pl.uri;
        Keyboard::Open("Filter this list", pl.filter, [this, uri](const std::string &q) {
            int i = findPlaylist(playlists, uri);
            if (i < 0) return;
            playlists[i].filter = q;
            viewDirty = true;
            scrollToRow = 0;
        });
    }
    if (locate) locateCurrent(snap);

    ImGui::SetNextWindowPos(ImVec2(sortMin.x, sortMax.y + 4.0f), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
    if (ImGui::BeginPopup("##sort")) {
        popupOpen = true;
        for (int m = 0; m < SORT_COUNT; m++) {
            bool on = pl.sort == m;
            ImGui::PushStyleColor(ImGuiCol_Text, on ? COL_GREENV : COL_TEXT);
            bool pick = ImGui::Selectable((std::string(kSortNames[m]) + "##s" + std::to_string(m)).c_str(),
                                          false, 0, ImVec2(250.0f, 40.0f));
            ImGui::PopStyleColor();
            if (on) {
                ImVec2 r = ImGui::GetItemRectMax();
                ImGui::GetWindowDrawList()->AddText(
                    icon, icon->FontSize, ImVec2(r.x - 28.0f, r.y - 40.0f + (40.0f - icon->FontSize) * 0.5f),
                    COL_GREENV, pl.sortDesc ? ICON_FA_ARROW_DOWN : ICON_FA_ARROW_UP);
            }
            if (pick) {
                setSort(m);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

// Thumb on the right edge of a long list: drag it (or tap the rail) to jump
// anywhere; a bubble shows where in the sort order it is.
void PlaybackScreen::drawFastScroll(const Playlist &pl, float y0, float step) {
    float maxY = ImGui::GetScrollMaxY();
    if (maxY <= 0.0f || view.empty()) return;
    ImGuiIO &io = ImGui::GetIO();
    ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    const float railW = 30.0f, thumbH = 56.0f, pad = 4.0f;
    float top = wp.y + pad, travel = ws.y - pad * 2.0f - thumbH;
    float frac = ImGui::GetScrollY() / maxY;
    float thumbY = top + frac * travel;

    ImGui::SetCursorScreenPos(ImVec2(wp.x + ws.x - railW, wp.y));
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    ImGui::InvisibleButton("##fastscroll", ImVec2(railW, ws.y));
    ImGui::PopItemFlag();
    bool held = ImGui::IsItemActive();
    if (ImGui::IsItemActivated()) {
        bool onThumb = io.MousePos.y >= thumbY && io.MousePos.y <= thumbY + thumbH;
        thumbGrab = onThumb ? io.MousePos.y - thumbY : thumbH * 0.5f;
    }
    if (held) {
        Input::cancel_scroll();   // the finger drives the thumb, not the list
        frac = (io.MousePos.y - thumbGrab - top) / travel;
        frac = frac < 0.0f ? 0.0f : (frac > 1.0f ? 1.0f : frac);
        ImGui::SetScrollY(frac * maxY);
        thumbY = top + frac * travel;
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    float x1 = wp.x + ws.x - 8.0f;
    dl->AddRectFilled(ImVec2(x1 - 8.0f, thumbY), ImVec2(x1, thumbY + thumbH),
                      held ? COL_GREENV : COL_TRACK, 4.0f);
    if (!held) return;

    // The row at the middle of the screen once the scroll lands there.
    float midY = frac * maxY + ws.y * 0.5f;
    size_t row = static_cast<size_t>(std::max(0.0f, (midY - y0) / step));
    if (row >= view.size()) row = view.size() - 1;
    std::string label = scrollLabel(pl.tracks[view[row]], pl.sort, row);
    ImFont *font = gui->font_bold;
    ImVec2 ts = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, label.c_str());
    float bw = std::max(ts.x + 28.0f, 56.0f), bh = ts.y + 16.0f;
    ImVec2 b0(x1 - 8.0f - 14.0f - bw, thumbY + thumbH * 0.5f - bh * 0.5f);
    dl->AddRectFilled(b0, ImVec2(b0.x + bw, b0.y + bh), COL_GREENV, bh * 0.5f);
    dl->AddText(font, font->FontSize, ImVec2(b0.x + (bw - ts.x) * 0.5f, b0.y + 8.0f), COL_ON,
                label.c_str());
}

void PlaybackScreen::drawPlaylist(const PlayerModel::Snapshot& snap, float avail) {
    Playlist& pl = playlists[openIndex];
    if (drawBackHeader(pl.name, avail)) {
        goBack();
        return;
    }
    if (pl.external) {
        int shown = openIndex;
        drawListHeader(&pl, snap, avail);
        if (openIndex != shown) return;   // an artist button opened a page
    }
    if (viewDirty || viewOf != openIndex) buildView();
    const std::string &filter = pl.filter;

    // "3797 songs, 11 h 20 min", or the matches of the filter.
    std::string summary;
    if (!pl.tracks.empty()) {
        summary = listSummary(filter.empty() ? view.size() : pl.tracks.size(), viewTotalMs);
        if (!filter.empty()) summary = std::to_string(view.size()) + " of " + summary;
        if (viewMissing > 0 && pl.tracksState == LoadState::LOADING) {
            summary += ", " + std::to_string(viewMissing) + " titles to load";
        }
    }
    ImGui::PushFont(gui->log_font);
    greyText(summary);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    drawPlaylistActions(pl, snap, avail);
    if (!filter.empty()) {
        std::string chip = "Clear filter \"" + fitText(ImGui::GetFont(), filter, avail - 240.0f) + "\"";
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        if (pillButton((chip + "##clearfilter").c_str(), ImVec2(0.0f, 40.0f), COL_GREENV, COL_ON)) {
            pl.filter.clear();
            viewDirty = true;
        }
    }
    ImGui::Dummy(ImVec2(0.0f, 2.0f));

    fastScroll = false;
    if (pl.tracks.empty()) {
        if (pl.tracksState == LoadState::LOADING) {
            Spinner("Loading tracks...");
        } else if (pl.tracksState == LoadState::FAILED) {
            greyText("Could not load this list.");
            if (retryButton("Try again")) {
                pl.tracksState = LoadState::NONE;
                ensureTracks(openIndex);
            }
        } else {
            greyText("No playable tracks here.");
        }
        return;
    }
    if (view.empty()) {
        greyText("No song matches this filter.");
        return;
    }

    // Only the rows on screen (and a few around them, so the D-pad can move
    // onto the next one) are laid out: a 4000-row list costs the same as a
    // short one.
    fastScroll = view.size() > FAST_SCROLL_MIN;
    float rowW = (fastScroll ? avail - 34.0f : avail) - 48.0f;   // room for the menu button
    float step = TRACK_ROW_H + ImGui::GetStyle().ItemSpacing.y;
    float y0 = ImGui::GetCursorPosY();
    float winH = ImGui::GetWindowHeight();
    float scrollY = ImGui::GetScrollY();
    lastScrollY = scrollY;
    if (scrollToRow >= 0) {
        float target = scrollToRow == 0 ? 0.0f : y0 + scrollToRow * step - (winH - step) * 0.5f;
        float maxY = y0 + view.size() * step - winH;
        target = std::max(0.0f, std::min(target, std::max(0.0f, maxY)));
        ImGui::SetScrollY(target);
        scrollY = target;
        scrollToRow = -1;
    }
    int n = static_cast<int>(view.size());
    int first = std::max(0, static_cast<int>((scrollY - y0) / step) - 2);
    int last = std::min(n, static_cast<int>((scrollY + winH - y0) / step) + 3);
    for (int r = first; r < last; r++) {
        ImGui::SetCursorPosY(y0 + r * step);
        const TrackRow &row = pl.tracks[view[r]];
        std::string id = "##t" + std::to_string(view[r]);
        bool current = snap.uri.empty() ? !row.name.empty() && row.name == snap.name : row.uri == snap.uri;
        ImU32 fg = row.durationMs == 0 ? COL_DIM : (current ? COL_GREENV : COL_TEXT);
        std::string right = row.durationMs > 0 ? fmtTime(row.durationMs) : std::string();
        bool tapped = listRow(id.c_str(), row.name.empty() ? std::string("...") : row.name,
                              row.artist.empty() ? std::string(" ") : row.artist, rowW, fg, gui->log_font,
                              nullptr, nullptr, right);
        bool focused = ImGui::IsItemFocused();
        ImGui::SameLine(0.0f, 8.0f);
        bool more = moreButton(id);
        if (focused || more) {
            std::string uri = row.uri, name = row.name, artist = row.artist;
            const int ms = row.durationMs;
            auto open = [this, uri, name, artist, ms] { openTrackMenu(uri, name, artist, ms, Link(), {}); };
            if (more) open();
            if (focused) focusedMenu = open;
        }
        if (tapped) playView(static_cast<size_t>(r), false);
    }
    ImGui::SetCursorPosY(y0 + n * step);
    if (pl.tracksState == LoadState::LOADING) {
        Spinner("");
    }
    if (fastScroll) drawFastScroll(pl, y0, step);
}

void PlaybackScreen::drawLog(float avail) {
    if (drawBackHeader("Log", avail)) {
        goBack();
        return;
    }
    Frames::within(250);
    bool grew = log_snapshot(&logCopy, &logVersion);
    ImGui::PushFont(gui->log_font);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(logCopy.c_str(), logCopy.c_str() + logCopy.size());
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    // Follow the tail unless the user scrolled up to read.
    if (grew && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 40.0f) {
        ImGui::SetScrollHereY(1.0f);
    }
}

void PlaybackScreen::drawSettings(float avail) {
    const ImVec2 top = ImGui::GetCursorPos();
    ImGui::PushFont(gui->font_bold);
    ImGui::TextUnformatted("Settings");
    ImGui::PopFont();
    if (ImGui::IsWindowAppearing() && newestState != LoadState::LOADED) findNewest();
    ImGui::PushFont(gui->log_font);
    ImGui::PushStyleColor(ImGuiCol_Text, newerOut ? COL_GREENV : COL_GREY);
    ImGui::TextUnformatted((newerOut ? "Version " + newest + " is out, at " + Release::PAGE :
                            "Spotivita " + Release::named(SPOTIVITA_VERSION)).c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 4.0f));

    // One button of a row of `count`, lit when it is the choice made. True when
    // another one is tapped.
    auto choice = [avail](const char *label, int i, int count, bool chosen) {
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        if (i > 0) ImGui::SameLine();
        return pillButton(label, {(avail - gap * (count - 1)) / count, 44}, chosen ? COL_GREENV : COL_CARD,
                          chosen ? COL_ON : COL_TEXT) && !chosen;
    };
    auto explain = [this](const std::string &text) {
        ImGui::PushFont(gui->log_font);
        greyText(text);
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 8.0f));
    };
    ImGui::TextUnformatted("Theme");
    for (int i = 0; i < Theme::LOOKS; i++) {
        const auto look = static_cast<Theme::Look>(i);
        if (choice(Theme::name(look), i, Theme::LOOKS, Theme::look() == look)) Theme::select(look);
    }
    // Audio quality, Spotify's names for the three Ogg Vorbis bitrates.
    ImGui::TextUnformatted("Audio quality");
    static const struct { const char *label; int kbps; } kQuality[] = {
        {"Low##q96", 96}, {"Normal##q160", 160}, {"Very high##q320", 320},
    };
    int current = gui->quality_kbps;
    for (int i = 0; i < 3; i++) {
        if (choice(kQuality[i].label, i, 3, current == kQuality[i].kbps)) {
            gui->qualityCallback(kQuality[i].kbps);
            gui->toast("Quality changes from the next track.");
        }
    }
    explain(std::to_string(current) + " kb/s. Higher quality uses more data and battery.");

    ImGui::TextUnformatted("Same loudness for every song");
    const bool level = gui->level_loudness;
    if (choice("Off##level", 0, 2, !level)) gui->loudnessCallback(false);
    if (choice("On##level", 1, 2, level)) gui->loudnessCallback(true);
    explain(level ? "Loud songs are turned down to the level of the others." : "Each song plays as it was recorded.");

    if (Input::hasRear()) {
        ImGui::TextUnformatted("Rear touch pad");
        const RearMode mode = Input::rearTouch();
        if (choice("Off##rear", 0, 3, mode == RearMode::Off)) Input::setRearTouch(RearMode::Off);
        if (choice("Scroll", 1, 3, mode == RearMode::Scroll)) Input::setRearTouch(RearMode::Scroll);
        if (choice("Gestures", 2, 3, mode == RearMode::Gestures)) Input::setRearTouch(RearMode::Gestures);
        explain(mode == RearMode::Off ? "The fingers that hold the console do nothing." :
                mode == RearMode::Scroll ? "Slide a finger in the middle of the back to scroll." :
                "Slide to scroll, swipe sideways to change song, tap twice to pause, tap with two fingers "
                "for the large player.");
    }

    drawSleepTimer(avail);
    ImGui::Dummy(ImVec2(0.0f, 8.0f));

    if (wideButton("Refresh library", avail)) {
        // Playlists fetch their track lists again when next opened.
        for (auto &p : playlists) p.fresh = false;
        loadLibrary();
    }
    if (wideButton("Show log", avail)) {
        tab = Tab::LOG;
    }
    if (wideButton("Unlink this Spotify account", avail)) {
        for (const std::string path : {CREDENTIALS_FILE_NAME, SAVED_FILE, PLAYLIST_CACHE_PATH, SORT_PREFS_PATH}) {
            const size_t slash = path.rfind('/');
            remove_files(path.substr(0, slash), path.substr(slash + 1));
        }
        remove_files(TRACK_CACHE_DIR);
        gui->isRunning = false;
    }
    if (wideButton("Exit", avail)) {
        gui->isRunning = false;
    }
    ImGui::Dummy(ImVec2(0.0f, 8.0f));
    ImGui::PushFont(gui->log_font);
    greyText("START play/pause, L previous, R next, SELECT next tab, circle back. "
             "Square expands the player. Square + SELECT turns off the display. The right stick scrolls.");
    ImGui::PopFont();
    // Last, so that the D-pad enters the page on the theme.
    const ImVec2 end = ImGui::GetCursorPos();
    drawReleaseButton({top.x + avail, top.y});
    ImGui::SetCursorPos(end);
}

// Says what is known, in the words of spotiPSP, and asks again.
void PlaybackScreen::drawReleaseButton(ImVec2 topRight) {
    const char *label = newestState == LoadState::NONE ? "Check" : newestState == LoadState::LOADING ? "Checking" :
                        newestState == LoadState::FAILED ? "No answer" : newerOut ? "New" : "Up to date";
    constexpr float WIDTH = 124, HEIGHT = 36;
    ImGui::SetCursorPos({topRight.x - WIDTH, topRight.y});
    ImGui::PushFont(gui->log_font);
    if (pillButton((std::string(label) + "###release").c_str(), {WIDTH, HEIGHT}, newerOut ? COL_GREENV : COL_CARD,
                   newerOut ? COL_ON : COL_TEXT)) findNewest();
    // For the D-pad it fills the row: up from any theme gets there.
    const ImVec2 end = ImGui::GetItemRectMax();
    ImGui::ItemAdd({ImGui::GetWindowPos().x, end.y - HEIGHT, end.x, end.y}, ImGui::GetItemID());
    ImGui::PopFont();
}

void PlaybackScreen::learnNewest(const std::string &version) {
    newestState = version.empty() ? LoadState::FAILED : LoadState::LOADED;
    if (version.empty()) return;   // what was found before is still out
    newest = version;
    newerOut = Release::newer(newest, Release::named(SPOTIVITA_VERSION));
}

// Asks once, when the start is long over and nothing else needs the network,
// and tells it to someone who looks.
void PlaybackScreen::watchReleases() {
    if (!releaseAsked && gui->cspot_started && sceKernelGetProcessTimeWide() > RELEASE_AFTER_US &&
        !gui->net.busy() && !gui->images.busy() && network_up()) {
        releaseAsked = true;
        if (newestState != LoadState::LOADED) findNewest();
    }
    if (!newerOut || newerTold || gui->screenOff) return;
    newerTold = true;
    if (tab != Tab::SETTINGS) gui->toast("Version " + newest + " is out. See Settings.");
}

void PlaybackScreen::findNewest() {
    if (newestState == LoadState::LOADING) return;
    newestState = LoadState::LOADING;
    // Not on the thread of the buttons: this address may take 20 s to fail.
    gui->images.post([this] {
        const std::string page = loopback_mode() ? "" : redirect_of(Release::LATEST);
        gui->net.deliver([this, page] {
            learnNewest(Release::versionOf(page));
            CSPOT_LOG(info, "Latest release: %s", newestState == LoadState::FAILED ? "no answer" : newest.c_str());
        });
    });
}

// Pauses after a set time, or at the end of the song playing.
void PlaybackScreen::drawSleepTimer(float avail) {
    ImGui::TextUnformatted("Sleep timer");
    static const struct { const char *label; int min; } kTimes[] = {
        {"Off##sl0", 0}, {"15 min##sl15", 15}, {"30 min##sl30", 30}, {"1 hour##sl60", 60},
    };
    float spacing = ImGui::GetStyle().ItemSpacing.x;
    float pillW = (avail - spacing * 3.0f) / 4.0f;
    uint64_t now = sceKernelGetProcessTimeWide();
    bool armed = sleepAtUs != 0 || sleepEndOfTrack;
    for (int i = 0; i < 4; i++) {
        if (i > 0) ImGui::SameLine();
        bool on = kTimes[i].min == 0 && !armed;
        if (pillButton(kTimes[i].label, ImVec2(pillW, 44.0f), on ? COL_GREENV : COL_CARD,
                       on ? COL_ON : COL_TEXT)) {
            sleepEndOfTrack = false;
            sleepAtUs = kTimes[i].min == 0 ? 0
                        : now + static_cast<uint64_t>(kTimes[i].min) * 60000000ULL;
        }
    }
    PlayerModel::Snapshot snap = gui->player.snapshot();
    if (pillButton("At the end of this song##slend", ImVec2(avail, 44.0f),
                   sleepEndOfTrack ? COL_GREENV : COL_CARD, sleepEndOfTrack ? COL_ON : COL_TEXT)) {
        if (snap.name.empty()) {
            gui->toast("Nothing is playing.");
        } else {
            sleepAtUs = 0;
            sleepEndOfTrack = true;
            sleepTrack = snap.name;
        }
    }
    std::string status = "Off.";
    if (sleepEndOfTrack) {
        status = "Pauses at the end of " + sleepTrack + ".";
    } else if (sleepAtUs != 0) {
        uint64_t min = sleepAtUs > now ? (sleepAtUs - now + 59999999ULL) / 60000000ULL : 0;
        status = "Pauses in " + std::to_string(min) + " min.";
    }
    ImGui::PushFont(gui->log_font);
    greyText(fitText(gui->log_font, status, avail));
    ImGui::PopFont();
}

void PlaybackScreen::showExtra(Tab next) {
    if (tab == Tab::LIBRARY || tab == Tab::SEARCH || tab == Tab::SETTINGS) returnTab = tab;
    tab = next;
    syncOpen();
}

bool PlaybackScreen::isSaved(const std::string &uri) const {
    return std::any_of(saved.begin(), saved.end(), [&](const TrackRow &r) { return r.uri == uri; });
}

void PlaybackScreen::toggleSaved(const TrackRow &row) {
    if (!startsWith(row.uri, SPOTIFY_TRACK_HEADER)) return;
    auto next = saved;
    auto it = std::find_if(next.begin(), next.end(), [&](const TrackRow &r) { return r.uri == row.uri; });
    bool add = it == next.end();
    if (add) next.insert(next.begin(), row);
    else next.erase(it);
    if (!CliFile().writeFile(SAVED_FILE, trackTable(next))) {
        gui->toast("Could not save this list. Check the memory card.");
        return;
    }
    saved.swap(next);
    gui->toast(add ? "Saved on this Vita." : "Removed from this Vita.");
}

void PlaybackScreen::loadLyrics(const std::string &uri) {
    lyricsUri = uri;
    lyrics = {};
    lyricY.clear();
    lyricsState = LoadState::LOADING;
    gui->net.post([this, uri] {
        ApiResult result = gui->api.lyrics(uri);
        Lyrics parsed = Lyrics::parse(result.body);
        gui->net.deliver([this, uri, status = result.status, parsed = std::move(parsed)]() mutable {
            if (uri != lyricsUri) return;
            lyricsStatus = status;
            lyrics = std::move(parsed);
            lyricsState = lyrics.lines.empty() ? LoadState::FAILED : LoadState::LOADED;
        });
    });
}

void PlaybackScreen::drawExtras(const PlayerModel::Snapshot &snap, float width) {
    const char *title = tab == Tab::LYRICS ? "Lyrics" : tab == Tab::QUEUE ? "Queue" : "Saved on this Vita";
    bool karaoke = tab == Tab::LYRICS && lyricsUri == snap.uri && lyrics.timed &&
                   lyricsState == LoadState::LOADED && Theme::aero();
    if (!karaoke && drawBackHeader(title, width)) {
        goBack();
        return;
    }
    if (tab == Tab::LYRICS) {
        if (!startsWith(snap.uri, SPOTIFY_TRACK_HEADER)) {
            greyText("Play a song to see its lyrics.");
            return;
        }
        if (lyricsUri != snap.uri) loadLyrics(snap.uri);
        if (lyricsState == LoadState::LOADING) {
            Spinner("Looking for lyrics...");
        } else if (lyricsState == LoadState::FAILED) {
            greyText(lyricsStatus == 404 || lyricsStatus == 200 ? "No lyrics for this song." :
                     lyricsStatus == 403 ? "Spotify did not make these lyrics available." :
                     describeStatus(lyricsStatus));
            if (retryButton("Try again")) loadLyrics(snap.uri);
        } else {
            ImGui::PushFont(gui->font_bold);
            if (lyrics.timed) {
                drawTimedLyrics(snap, width);
            } else {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width - 8);
                for (const auto &line : lyrics.lines) {
                    ImGui::TextUnformatted(displayable(gui->font_bold, line.text).c_str());
                }
                ImGui::PopTextWrapPos();
            }
            ImGui::PopFont();
        }
        return;
    }
    bool local = tab == Tab::SAVED;
    int count = static_cast<int>(local ? saved.size() : queueUris.size());
    if (!count) {
        greyText(local ? "Use the heart on a song to save it here. Your Spotify library stays unchanged."
                       : "Start a playlist on this Vita to see the queue.");
        return;
    }
    if (!local) {
        ImGui::PushFont(gui->log_font);
        greyText(std::to_string(count) + (count == 1 ? " song" : " songs") + " on this Vita");
        ImGui::PopFont();
    }
    int pick = -1, removeAt = -1;
    ImGuiListClipper clipper;
    clipper.Begin(count, LIST_ROW_H + ImGui::GetStyle().ItemSpacing.y);
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const std::string &uri = local ? saved[i].uri : queueUris[i];
            auto it = queueNames.find(uri);
            const SongInfo *song = !local && it != queueNames.end() ? &it->second : nullptr;
            std::string label = local ? saved[i].name : song ? song->name : "";
            std::string artist = local ? saved[i].artist : song ? song->artist : "";
            int ms = local ? saved[i].durationMs : song ? song->durationMs : 0;
            if (label.empty()) label = "Track " + std::to_string(i + 1);
            if (artist.empty()) artist = " ";
            const bool current = uri == snap.uri && (local || !inQueue() || i == static_cast<int>(queueAt));
            const Art art = current && !remoteMode ? coverArt(snap, &Cover::mini)
                                                   : songArt(uri, song ? song->imageUrl : "");
            ImGui::PushID(i);
            if (listRow("##item", label, artist, width - (local ? 60 : 0),
                        current ? COL_GREENV : COL_TEXT, gui->log_font, &art, gui->small_icon_font,
                        ms > 0 ? fmtTime(ms) : "")) pick = i;
            if (local) {
                ImGui::SameLine();
                ImGui::PushFont(gui->small_icon_font);
                if (iconButton(ICON_FA_HEART "##remove", {48, 60}, COL_GREENV, COL_CLEAR)) removeAt = i;
                ImGui::PopFont();
            }
            ImGui::PopID();
        }
    }
    if (removeAt >= 0) {
        toggleSaved(saved[removeAt]);
    } else if (pick >= 0 && gui->cspot_started) {
        if (!local) {
            sendWindow(pick);
        } else {
            std::vector<std::string> uris;
            queueNames.clear();
            for (auto &row : saved) {
                uris.push_back(row.uri);
                queueNames[row.uri] = {row.name, row.artist, row.durationMs, ""};
            }
            playUris(std::move(uris), pick, false, "");
        }
    }
}

void PlaybackScreen::drawBrowse(const PlayerModel::Snapshot& snap) {
    float avail = ImGui::GetContentRegionAvail().x;
    const Page *top = topPage();
    if (top != nullptr) {
        Page page = *top;   // drawing may push or pop pages
        switch (page.kind) {
            case Page::LIST:
                if (openIndex >= 0 && openIndex < static_cast<int>(playlists.size())) drawPlaylist(snap, avail);
                break;
            case Page::ARTIST:
                drawArtist(page.uri, snap.uri, avail);
                break;
            case Page::SECTION:
                drawSection(page.uri, page.section, snap.uri, avail);
                break;
        }
        return;
    }
    switch (tab) {
        case Tab::SAVED:
        case Tab::QUEUE:
        case Tab::LYRICS:
            drawExtras(snap, avail);
            break;
        case Tab::LIBRARY:
            drawLibrary(snap, avail);
            break;
        case Tab::SEARCH:
            drawSearch(snap, avail);
            break;
        case Tab::LOG:
            drawLog(avail);
            break;
        case Tab::SETTINGS:
            drawSettings(avail);
            break;
    }
}

void PlaybackScreen::draw() {
    thumbs.newFrame();
    syncOpen();
    gui->player.refresh(&local);
    const PlayerModel::Snapshot snap = local;
    // Another device plays and this one does not: the pane follows it.
    remoteMode = remoteShown(snap);
    const PlayerModel::Snapshot shown = remoteMode ? remoteSnapshot() : snap;

    // Global shortcuts, independent of where the gamepad focus is.
    uint32_t pressed = Input::pressed();
    if (Input::displayShortcut()) {
        if (scePowerRequestDisplayOff() >= 0) gui->screenOff.set(true);
        pressed = 0;
    }
    const RearGesture rear = Input::rearGesture();
    if (gui->cspot_started || remoteMode) {
        if ((pressed & SCE_CTRL_START) || rear == RearGesture::DoubleTap) togglePlay(shown);
        if ((pressed & SCE_CTRL_LTRIGGER) || rear == RearGesture::SwipeRight) previous(shown);
        if ((pressed & SCE_CTRL_RTRIGGER) || rear == RearGesture::SwipeLeft) skipNext();
    }
    // Circle closes a menu (ImGui does it) without leaving the page. A menu
    // sets the flag again each frame it is drawn.
    bool menuWasOpen = popupOpen;
    popupOpen = false;
    if (!menuWasOpen) {
        if (rear == RearGesture::TwoFingers) expanded = !expanded;
        if (Input::playerShortcut()) {
            expanded = !expanded;
            ImGui::GetCurrentContext()->NavDisableHighlight = false;
            ImGui::GetCurrentContext()->NavDisableMouseHover = true;
        }
        if (pressed & SCE_CTRL_SELECT) {
            expanded = false;
            if (tab == Tab::SETTINGS) showExtra(Tab::QUEUE);
            else if (tab == Tab::QUEUE) showExtra(Tab::LYRICS);
            else navigate(tab == Tab::LIBRARY ? Tab::SEARCH : tab == Tab::SEARCH ? Tab::SETTINGS : Tab::LIBRARY);
        }
        if (Input::back_pressed()) {
            if (expanded) expanded = false;
            else goBack();
        }
    }
    // Triangle: the menu of the track row the gamepad is on (last frame).
    if ((pressed & SCE_CTRL_TRIANGLE) && focusedMenu && !menuWasOpen) focusedMenu();
    focusedMenu = nullptr;

    if (viewExpanded != expanded) {
        viewExpanded = expanded;
        viewIn.start();
    }
    const bool aero = Theme::aero();
    const bool large = expanded;   // a tap below may change it: the next frame shows it
    if (aero) drawAero(shown);
    else if (large) drawExpanded(shown);
    else drawDesktop(shown);
    if (large) {
        previousPage = 0;
        drawTrackMenu();
        return;
    }

    // One scroll position per view: the ID changes with the view, so
    // opening a playlist or a folder starts at its top.
    // Back returns to the scroll position the page had.
    std::string browseId = "browse" + std::to_string(static_cast<int>(tab));
    const Page *top = topPage();
    if (top != nullptr) {
        browseId += "_p" + std::to_string(static_cast<int>(top->kind)) + "_" + top->uri + "_" +
                    std::to_string(top->section);
    } else if (tab == Tab::LIBRARY) {
        browseId += "_f" + std::to_string(openFolder);
        if (!aero && homeTiles && openFolder < 0) browseId += "_home";
    } else if (tab == Tab::SEARCH) {
        browseId += "_c" + std::to_string(searchChip) + "_" + std::to_string(searchGen.load());
    }
    // A long list has its own thumb in place of the scrollbar.
    bool thumb = fastScroll && top != nullptr && top->kind == Page::LIST && openIndex >= 0;
    ImGui::SetCursorPos(aero ? ImVec2(388, 78) : ImVec2(211, 21));
    ImGui::BeginChild(browseId.c_str(), aero ? ImVec2(548, 344) : ImVec2(474, 415),
                      false, ImGuiWindowFlags_NavFlattened |
                             (thumb ? ImGuiWindowFlags_NoScrollbar : 0));
    // Anchor the D-pad inside the page even when a finger opened it. Only
    // show the cursor after a pad input, never during a tap.
    auto *page = ImGui::GetCurrentWindow();
    auto *ctx = ImGui::GetCurrentContext();
    if (previousPage != page->ID && !menuWasOpen) {
        bool pad = (pressed & SCE_CTRL_SELECT) || !ctx->NavDisableHighlight;
        ImGui::FocusWindow(page);
        ImGui::NavInitWindow(page, true);
        ctx->NavDisableHighlight = !pad;
        ctx->NavDisableMouseHover = pad;
        if (previousPage) pageIn.start();
    }
    previousPage = page->ID;
    // First press after a finger opened the page: on its first item, where
    // ImGui would go to the sidebar.
    if (ctx->NavInitRequestFromMove && ctx->NavWindow == page) {
        ImGui::NavMoveRequestCancel();
        ctx->NavInitRequest = ctx->NavAnyRequest = true;
    }
    Input::scroll_area();
    // Lyrics follow the displayed device. The queue stays local to the Vita.
    drawBrowse(tab == Tab::LYRICS ? shown : snap);
    pageScroll = page->Scroll.y;
    enter(page->DrawList, 0, std::min(pageIn.at(), viewIn.at()), 12);
    ImGui::EndChild();
    drawTrackMenu();
}

// "#rrggbb"
static std::string coverTintName(ImU32 tint) {
    char name[8];
    snprintf(name, sizeof(name), "#%02x%02x%02x", static_cast<unsigned>(tint & 0xFF),
             static_cast<unsigned>((tint >> 8) & 0xFF), static_cast<unsigned>((tint >> 16) & 0xFF));
    return name;
}

std::string PlaybackScreen::debugState() {
    static const char *kTabs[] = {"library", "search", "log", "settings", "queue", "lyrics", "saved"};
    PlayerModel::Snapshot snap = gui->player.snapshot();
    std::string out = "{\"tab\":" + json_quote(kTabs[static_cast<int>(tab)]) +
        ",\"web_api\":" + json_quote(webApi == WebApi::REFUSED ? "refused" : webApi == WebApi::FAILED ? "failed" :
                                     webApi == WebApi::ASKING ? "asking" : "waiting") +
        ",\"expanded\":" + (expanded ? "true" : "false") +
        ",\"saved\":" + std::to_string(saved.size()) +
        ",\"artist_text\":" + json_quote(displayable(gui->font, snap.artist)) +
        ",\"issue\":" + json_quote(snap.issue) +
        ",\"lyrics_uri\":" + json_quote(lyricsUri) +
        ",\"lyric_line\":" + std::to_string(lyrics.active(remoteShown(snap) ?
            remoteSnapshot().positionMs : snap.positionMs)) +
        ",\"lyric_middle\":" + std::to_string(lyricMiddle) +
        ",\"theme\":" + json_quote(Theme::key(Theme::look())) +
        ",\"release\":" + json_quote(newest) +
        ",\"release_newer\":" + (newerOut ? "true" : "false") +
        ",\"release_state\":" + json_quote(stateName(newestState)) +
        ",\"quality\":" + std::to_string(gui->quality_kbps.load()) +
        ",\"loading\":" + (snap.loading ? "true" : "false") +
        ",\"waitedMs\":" + std::to_string(snap.waitedMs) +
        ",\"cover\":" + (coverLoaded ? json_quote(coverTintName(cover.tint)) : std::string("null")) +
        ",\"shuffle\":" + (shuffleOn ? "true" : "false") +
        ",\"repeat\":" + std::to_string(repeatMode) +
        ",\"remote\":" + (remoteShown(snap) ? json_quote(remote.deviceName + ": " + remoteSnapshot().name +
                                                         (remote.playing ? " (playing)" : " (paused)"))
                                            : std::string("null")) +
        ",\"library\":{\"state\":" + json_quote(stateName(libraryState)) +
        ",\"error\":" + json_quote(libraryError) +
        ",\"count\":" + std::to_string(playlists.size()) +
        ",\"folders\":" + std::to_string(folders.size()) +
        ",\"names_left\":" + std::to_string(namesLeft) +
        ",\"folder\":" + (openFolder >= 0 && openFolder < static_cast<int>(folders.size())
                              ? json_quote(folders[openFolder].name) : std::string("null")) +
        ",\"view\":[";
    // The rows of the folder shown, folders ending in '/', with the index that
    // "open" or "folder" takes.
    int n = 0;
    for (const auto &e : order) {
        int parent = e.isFolder ? folders[e.index].parent : playlists[e.index].folder;
        if (parent != openFolder) continue;
        if (n++ >= 30) break;
        if (n > 1) out += ",";
        out += e.isFolder ? json_quote(std::to_string(e.index) + ":" + folders[e.index].name + "/")
                          : json_quote(std::to_string(e.index) + ":" + playlists[e.index].name);
    }
    out += "]},\"open\":";
    if (openIndex >= 0 && openIndex < static_cast<int>(playlists.size())) {
        const Playlist &p = playlists[openIndex];
        if (viewDirty || viewOf != openIndex) buildView();
        out += "{\"index\":" + std::to_string(openIndex) + ",\"name\":" + json_quote(p.name) +
               ",\"state\":" + json_quote(stateName(p.tracksState)) +
               ",\"fresh\":" + (p.fresh ? "true" : "false") +
               ",\"count\":" + std::to_string(p.tracks.size()) +
               ",\"rows\":" + std::to_string(view.size()) +
               ",\"missing\":" + std::to_string(viewMissing) +
               ",\"total_min\":" + std::to_string(viewTotalMs / 60000) +
               ",\"sort\":" + json_quote(kSortKeys[p.sort]) +
               ",\"desc\":" + (p.sortDesc ? "true" : "false") +
               ",\"filter\":" + json_quote(p.filter) +
               ",\"external\":" + (p.external ? "true" : "false") +
               ",\"subtitle\":" + json_quote(p.subtitle) +
               ",\"artists\":" + std::to_string(p.artists.size()) +
               ",\"image\":" + (p.imageUrl.empty() ? "false" : "true") +
               ",\"scroll\":" + std::to_string(static_cast<int>(lastScrollY)) +
               ",\"tracks\":[";
        // The view in display order: "row:title - artist (m:ss)".
        for (size_t r = 0; r < view.size() && r < 12; r++) {
            const TrackRow &t = p.tracks[view[r]];
            if (r) out += ",";
            out += json_quote(std::to_string(r) + ":" + t.name + " - " + t.artist +
                              " (" + fmtTime(t.durationMs) + ")");
        }
        out += "]}";
    } else {
        out += "null";
    }
    uint64_t now = sceKernelGetProcessTimeWide();
    out += ",\"queue\":{\"size\":" + std::to_string(queueUris.size()) +
           ",\"at\":" + std::to_string(queueAt) + ",\"next\":" + std::to_string(queueNext) + "}" +
           ",\"sleep\":" + (sleepEndOfTrack ? json_quote("track")
                              : sleepAtUs == 0 ? json_quote("off")
                              : std::to_string(sleepAtUs > now ? (sleepAtUs - now) / 1000000ULL : 0));
    out += "," + browseState() + "}";
    return out;
}

#ifdef SPOTIVITA_DEVKIT
// Drive the same touch targets, menus and page stack as a populated account.
void PlaybackScreen::seedCatalog() {
    const Link artist = {"spotify:artist:fixture", "夜空"};
    const Link album = {"spotify:album:fixture", "Tidal Pool"};
    std::vector<Playlist> lists(4);
    lists[0].name = "Morning tide";
    lists[1].name = "Late night";
    lists[2].name = "On repeat";
    for (int i = 0; i < 3; ++i) {
        lists[i].uri = "spotify:playlist:fixture" + std::to_string(i);
        lists[i].tracksState = LoadState::LOADED;
        for (const auto &uri : queueUris) {
            const auto &song = queueNames.at(uri);
            lists[i].tracks.push_back({song.name, song.artist, album.name, uri,
                                       static_cast<uint32_t>(lists[i].tracks.size()), song.durationMs});
        }
    }
    lists[3] = lists[0];
    lists[3].external = true;
    lists[3].uri = album.uri;
    lists[3].name = album.name;
    lists[3].subtitle = "Album, 2025";
    lists[3].artists = {artist};
    setLibrary({}, std::move(lists), {{false, 0}, {false, 1}, {false, 2}});
    libraryState = LoadState::LOADED;

    CatalogItem track;
    track.uri = queueUris.front();
    const auto &song = queueNames.at(track.uri);
    track.name = song.name;
    track.subtitle = song.artist;
    track.durationMs = song.durationMs;
    track.album = album;
    track.artists = {artist};
    nowLinks = {track.uri, track.name, track.subtitle, album, {artist}, LoadState::LOADED};
    ArtistView &view = artists[artist.uri];
    view.state = LoadState::LOADED;
    view.info.uri = artist.uri;
    view.info.name = artist.name;
    view.info.sections[AS_POPULAR] = {{track}, 1};
    searchQuery = track.name;
    searchLists[SEARCH_TRACKS] = {{track}, 1};
    searchStates[SEARCH_TRACKS] = LoadState::LOADED;
}

// The library of the project page: tools/vita3k/showcase.py writes the file
// and leaves its made-up covers in both disk caches.
bool PlaybackScreen::seedShowcase(size_t now) {
    std::string text;
    if (!read_file("ux0:data/cspot/showcase.json", &text)) return false;
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_Parse(text.c_str()), cJSON_Delete);
    if (!root) return false;
    auto field = [](const cJSON *o, const char *key) -> std::string {
        const cJSON *v = cJSON_GetObjectItem(o, key);
        return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
    };
    auto number = [](const cJSON *o, const char *key) {
        const cJSON *v = cJSON_GetObjectItem(o, key);
        return cJSON_IsNumber(v) ? v->valueint : 0;
    };
    auto items = [&](const cJSON *o, const char *key) {
        ItemList out;
        const cJSON *it = nullptr;
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(o, key)) {
            CatalogItem item;
            item.kind = static_cast<CatalogItem::Kind>(number(it, "kind"));
            item.uri = field(it, "uri");
            item.name = field(it, "name");
            item.subtitle = field(it, "sub");
            item.imageUrl = field(it, "image");
            item.durationMs = number(it, "ms");
            item.album = {field(it, "album_uri"), field(it, "album")};
            item.artists = {{field(it, "artist_uri"), field(it, "artist")}};
            out.items.push_back(std::move(item));
        }
        out.total = static_cast<int>(out.items.size());
        return out;
    };
    auto rows = [&](const ItemList &songs) {
        std::vector<TrackRow> out;
        for (const auto &s : songs.items) {
            out.push_back({s.name, s.subtitle, s.album.name, s.uri, static_cast<uint32_t>(out.size()), s.durationMs});
        }
        return out;
    };
    const ItemList songs = items(root.get(), "songs");
    if (now >= songs.items.size()) return false;
    queueUris.clear();
    queueNames.clear();
    for (const auto &s : songs.items) {
        queueUris.push_back(s.uri);
        queueNames[s.uri] = {s.name, s.subtitle, s.durationMs, s.imageUrl};
        songCovers.learn(s.uri, s.imageUrl);
    }
    if (playlists.size() == 1) {
        std::vector<Playlist> lists;
        std::vector<LibraryEntry> order;
        const cJSON *it = nullptr;
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(root.get(), "lists")) {
            Playlist list;
            list.name = field(it, "name");
            list.uri = field(it, "uri");
            list.imageUrl = field(it, "image");
            list.subtitle = field(it, "sub");
            list.external = !list.subtitle.empty();
            if (list.external) list.artists = {{field(it, "artist_uri"), field(it, "artist")}};
            list.tracks = rows(items(it, "songs"));
            list.tracksState = LoadState::LOADED;
            list.picture.known = true;
            if (!list.external) order.push_back({false, static_cast<int>(lists.size())});
            lists.push_back(std::move(list));
        }
        setLibrary({}, std::move(lists), std::move(order));
        playlists[0].tracks = rows(songs);
        playlists[0].tracksState = LoadState::LOADED;
        libraryState = LoadState::LOADED;
        const cJSON *who = cJSON_GetObjectItem(root.get(), "artist");
        ArtistView &page = artists[field(who, "uri")];
        page.state = LoadState::LOADED;
        page.info.uri = field(who, "uri");
        page.info.name = field(who, "name");
        page.info.imageUrl = field(who, "image");
        page.info.monthlyListeners = number(who, "listeners");
        page.info.sections[AS_POPULAR] = items(who, "popular");
        page.info.sections[AS_ALBUMS] = items(who, "albums");
        page.info.sections[AS_RELATED] = items(who, "related");
        const cJSON *found = cJSON_GetObjectItem(root.get(), "search");
        searchQuery = field(found, "query");
        const char *kinds[SEARCH_KINDS] = {"songs", "artists", "albums", "playlists"};
        for (int k = 0; k < SEARCH_KINDS; k++) {
            searchLists[k] = items(found, kinds[k]);
            searchStates[k] = LoadState::LOADED;
        }
    }
    const CatalogItem &song = songs.items[now];
    const cJSON *play = cJSON_GetArrayItem(cJSON_GetObjectItem(root.get(), "songs"), static_cast<int>(now));
    gui->player.setTrack(song.name, song.album.name, song.subtitle, field(play, "cover"), song.durationMs, song.uri);
    gui->player.setIssue("", false);
    gui->player.setLoading(false);
    gui->player.setPosition(number(play, "at"));
    gui->player.setPaused(false);
    queueNext = queueUris.size();
    nowLinks = {song.uri, song.name, song.subtitle, song.album, song.artists, LoadState::LOADED};
    lyricsUri = song.uri;
    lyrics = Lyrics::parse(field(play, "lyrics"));
    lyricsState = LoadState::LOADED;
    return true;
}
#endif

bool PlaybackScreen::debugCommand(const std::string &cmd, const std::string &arg) {
#ifdef SPOTIVITA_DEVKIT
    if (cmd == "showcase" && loopback_mode() && !gui->api.has_token()) {
        return seedShowcase(static_cast<size_t>(atoi(arg.c_str())));
    }
    if (cmd == "fixture" && loopback_mode() && !gui->api.has_token()) {
        const std::string uri = "spotify:track:0000000000000000000001";
        gui->player.setTrack("Clear Water", "Tidal Pool", "夜空 • 蓝海 • 서울", "", 185000, uri);
        if (arg == "refused") {
            gui->player.setLoading(true);
            gui->player.setPaused(false);
            auto issue = spotivita::makeIssue(spotivita::PlaybackIssue::Kind::KeyRefused,
                                              {spotivita::TrackFailureKind::KeyRefused, 2, 6, 0});
            gui->player.setIssue(issue.message, issue.stopped);
            return true;
        }
        gui->player.setIssue("", false);
        gui->player.setLoading(false);
        gui->player.setPosition(48000);
        gui->player.setPaused(true);
        queueUris = {uri, "spotify:track:0000000000000000000002", "spotify:track:0000000000000000000003"};
        queueNames = {{uri, {"Clear Water", "夜空 • 蓝海 • 서울", 185000, ""}},
                      {queueUris[1], {"Daybreak", "朝の光", 232000, ""}},
                      {queueUris[2], {"Orbit", "달빛", 161000, ""}}};
        if (playlists.size() == 1) seedCatalog();
        // "fixture covers": pictures the harness left in both disk caches.
        if (arg == "covers") {
            gui->player.setTrack("Clear Water", "Tidal Pool", "夜空 • 蓝海 • 서울",
                                 "https://i.scdn.co/image/ab67616d00001e02fixture", 185000, uri);
            for (size_t i = 1; i < 4 && i < playlists.size(); i++) {
                playlists[i].imageUrl = "https://i.scdn.co/image/fixture" + std::to_string(i);
            }
        }
        // "fixture waiting": nothing answers, the song and every picture are on
        // their way.
        const bool waiting = arg == "waiting";
        if (waiting) {
            gui->player.setTrack("Clear Water", "Tidal Pool", "夜空 • 蓝海 • 서울",
                                 "https://127.0.0.1/waiting", 185000, uri);
            gui->player.setPaused(false);
            gui->player.setLoading(true);
        }
        for (auto &list : playlists) list.picture.known = !waiting;
        for (const auto &song : queueUris) {
            if (!waiting) songCovers.learn(song, "");
        }
        lyricsUri = uri;
        lyrics = Lyrics::parse(R"({"lyrics":{"syncType":"LINE_SYNCED","lines":[
            {"startTimeMs":"0","words":"Blue on the windowsill"},
            {"startTimeMs":"24000","words":"A ferry leaving in the rain"},
            {"startTimeMs":"46000","words":"Clear water, carry me home"},
            {"startTimeMs":"53000","words":"Under a paper moon"}]}})");
        lyricsState = LoadState::LOADED;
        return true;
    }
    // "added N": as if the player had put this song at N of the tracks it holds.
    if (cmd == "added" && loopback_mode() && !gui->api.has_token()) {
        queueTook("spotify:track:0000000000000000000004", {"Ferry", "Tidal Pool", 201000, ""}, atoi(arg.c_str()));
        return true;
    }
    if (cmd == "shuffle" && loopback_mode() && !gui->api.has_token()) {
        toggleShuffle(gui->player.snapshot().uri);
        return true;
    }
#endif
    if (cmd == "theme") {
        for (int i = 0; i < Theme::LOOKS; i++) {
            const auto look = static_cast<Theme::Look>(i);
            if (arg == Theme::key(look)) Theme::select(look);
        }
        return true;
    }
    if (cmd == "release") {   // as if GitHub had answered
        learnNewest(arg);
        return true;
    }
    if (cmd == "tab") {
        static const char *kTabs[] = {"library", "search", "log", "settings", "queue", "lyrics", "saved"};
        for (int i = 0; i < 7; i++) {
            if (arg == kTabs[i]) {
                tab = static_cast<Tab>(i);
                return true;
            }
        }
        return false;
    }
    if (cmd == "search") {
        tab = Tab::SEARCH;
        startSearch(arg);
        return true;
    }
    if (cmd == "open") {
        // open N: library row N, over the library's top.
        int i = atoi(arg.c_str());
        if (i < 0 || i >= static_cast<int>(playlists.size())) return false;
        tab = Tab::LIBRARY;
        clearPages(0);
        openPlaylist(i);
        return true;
    }
    if (cmd == "folder") {
        int i = atoi(arg.c_str());
        if (i < 0 || i >= static_cast<int>(folders.size())) return false;
        tab = Tab::LIBRARY;
        clearPages(0);
        openFolder = i;
        return true;
    }
    if (cmd == "back") {
        goBack();
        return true;
    }
    syncOpen();
    bool listOpen = openIndex >= 0 && openIndex < static_cast<int>(playlists.size());
    if (cmd == "play") {
        // play N: row N of the open playlist, as shown (sorted, filtered).
        if (!listOpen) return false;
        if (viewDirty || viewOf != openIndex) buildView();
        size_t r = static_cast<size_t>(atoi(arg.c_str()));
        if (r >= view.size()) return false;
        playView(r, false);
        return true;
    }
    if (cmd == "shuffleplay") {
        if (!listOpen) return false;
        playView(SIZE_MAX, true);
        return true;
    }
    if (cmd == "sort") {
        // sort MODE [desc]: MODE is one of kSortKeys.
        if (!listOpen) return false;
        std::string mode = arg.substr(0, arg.find(' '));
        bool desc = arg.find(" desc") != std::string::npos;
        for (int m = 0; m < SORT_COUNT; m++) {
            if (mode != kSortKeys[m]) continue;
            Playlist &p = playlists[openIndex];
            p.sort = m;
            p.sortDesc = !desc;   // setSort on the same mode flips it
            setSort(m);
            return true;
        }
        return false;
    }
    if (cmd == "filter") {
        if (!listOpen) return false;
        playlists[openIndex].filter = arg;
        viewDirty = true;
        scrollToRow = 0;
        return true;
    }
    if (cmd == "locate") {
        if (!listOpen) return false;
        locateCurrent(gui->player.snapshot());
        return true;
    }
    if (cmd == "row") {
        // row N: scroll the open list to center row N.
        if (!listOpen) return false;
        scrollToRow = atoi(arg.c_str());
        return true;
    }
    if (cmd == "sleep") {
        // sleep off | track | MINUTES
        sleepEndOfTrack = false;
        sleepAtUs = 0;
        if (arg == "off") return true;
        if (arg == "track") {
            sleepTrack = gui->player.snapshot().name;
            sleepEndOfTrack = !sleepTrack.empty();
            return sleepEndOfTrack;
        }
        int min = atoi(arg.c_str());
        if (min <= 0) return false;
        sleepAtUs = sceKernelGetProcessTimeWide() + static_cast<uint64_t>(min) * 60000000ULL;
        return true;
    }
    if (cmd == "quality") {
        int kbps = atoi(arg.c_str());
        if (kbps != 96 && kbps != 160 && kbps != 320) return false;
        gui->qualityCallback(kbps);
        return true;
    }
    if (cmd == "refresh") {
        loadLibrary();
        return true;
    }
    if (cmd == "connect") {
        // connect cmd ENDPOINT [MS]: a command to the active device.
        // connect here: transfer to this Vita. connect fake NAME [paused]: a
        // made-up device playing the track this Vita shows, held until
        // "connect fake off" (UI tests).
        std::string sub = arg.substr(0, arg.find(' '));
        std::string rest = arg.size() > sub.size() ? arg.substr(sub.size() + 1) : "";
        if (sub == "cmd") {
            std::string endpoint = rest.substr(0, rest.find(' '));
            int64_t ms = rest.size() > endpoint.size() ? atoll(rest.c_str() + endpoint.size() + 1) : -1;
            std::string target = gui->connect.snapshot().activeId;
            GUI *g = gui;
            gui->net.post([g, target, endpoint, ms] {
                bool ok = g->connect.command(target, endpoint, ms);
                g->net.deliver([g, ok] { g->toast(ok ? "Command sent." : "Command refused."); });
            }, true);
            return !target.empty();
        }
        if (sub == "here") {
            playHere();
            return true;
        }
        if (sub == "fake" && rest == "off") {
            gui->connect.release();
            return true;
        }
        if (sub == "fake") {
            PlayerModel::Snapshot local = gui->player.snapshot();
            ConnectState f;
            bool paused = rest.size() > 7 && rest.compare(rest.size() - 7, 7, " paused") == 0;
            f.activeId = "fake_device";
            f.deviceName = paused ? rest.substr(0, rest.size() - 7) : rest;
            f.deviceType = "SMARTPHONE";
            f.trackUri = "spotify:track:fake";
            f.title = local.name;
            f.artist = local.artist;
            f.imageUrl = local.imageUrl;
            f.durationMs = local.durationMs;
            f.positionMs = local.positionMs;
            f.playing = !paused;
            f.volume = 40000;
            // "connect fake spotify:track:<id>": only the URI, like a speaker's
            // cluster, so the metadata and the cover come from this app.
            if (startsWith(f.deviceName, "spotify:track:")) {
                f.trackUri = f.deviceName;
                f.deviceName = "Test speaker";
                f.deviceType = "SPEAKER";
                f.title.clear();
                f.artist.clear();
                f.imageUrl.clear();
                f.durationMs = 0;
                f.positionMs = 0;
            }
            gui->connect.inject(f);
            return !f.deviceName.empty();
        }
        return false;
    }
    return browseCommand(cmd, arg);
}
