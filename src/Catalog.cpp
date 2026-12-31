#include "Catalog.h"
#include "Proto.h"
#include "SongFiles.h"
#include <cJSON.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

const char *IMAGE_BASE = "https://i.scdn.co/image/";
// Rows show 48 px art: the smallest source at least this wide.
const int ROW_IMAGE_MIN = 60;
const int HEADER_IMAGE_MIN = 300;

// ---------------------------------------------------------------- protobuf

// cover_group=17 { image=1 { file_id=1, size=2 } }: the default size (0,
// about 300 px), else the first image.
std::string coverFromGroup(const PbField &msg) {
    auto group = pbLenFields(msg, 17);
    if (group.empty()) return "";
    std::string fileId;
    for (auto &img : pbLenFields(group[0], 1)) {
        auto id = pbLenFields(img, 1);
        if (id.empty()) continue;
        bool isDefault = pbVarintField(img, 2) == 0;
        if (fileId.empty() || isDefault) fileId = pbString(id[0]);
        if (isDefault) break;
    }
    return fileId.empty() ? std::string() : IMAGE_BASE + bytes_to_hex(fileId);
}

// { gid=1, name=2 } of an artist or album.
Link linkOf(const PbField &msg, const char *prefix) {
    Link l;
    auto gid = pbLenFields(msg, 1);
    auto name = pbLenFields(msg, 2);
    std::string id = gid.empty() ? std::string() : gid_to_base62(pbString(gid[0]));
    if (!id.empty()) l.uri = prefix + id;
    if (!name.empty()) l.name = pbString(name[0]);
    return l;
}

// ---------------------------------------------------------------- JSON

// Dotted path of object keys: "data.searchV2.tracksV2".
cJSON *jget(cJSON *o, const char *path) {
    std::string p(path);
    size_t s = 0;
    while (o != nullptr && s <= p.size()) {
        size_t e = p.find('.', s);
        if (e == std::string::npos) e = p.size();
        o = cJSON_GetObjectItem(o, p.substr(s, e - s).c_str());
        s = e + 1;
    }
    return o;
}

std::string jstr(cJSON *o, const char *path) {
    cJSON *v = jget(o, path);
    return cJSON_IsString(v) && v->valuestring ? std::string(v->valuestring) : std::string();
}

// Numbers, and the counts Spotify sends as strings ("playcount").
int64_t jnum(cJSON *o, const char *path) {
    cJSON *v = jget(o, path);
    if (cJSON_IsNumber(v)) return static_cast<int64_t>(v->valuedouble);
    if (cJSON_IsString(v) && v->valuestring) return strtoll(v->valuestring, nullptr, 10);
    return 0;
}

// sources: [{url, width, height}]. The smallest one at least `want` wide, else
// the largest. Some lists leave the sizes out; their 64 px album cover is
// recognised by its URL.
std::string pickImage(cJSON *sources, int want) {
    std::string best, largest, small, any;
    int bestW = 0, largestW = 0;
    cJSON *s = nullptr;
    cJSON_ArrayForEach(s, sources) {
        std::string url = jstr(s, "url");
        if (url.empty()) continue;
        if (any.empty()) any = url;
        int w = static_cast<int>(jnum(s, "width"));
        if (w >= want && (bestW == 0 || w < bestW)) {
            best = url;
            bestW = w;
        }
        if (w > largestW) {
            largest = url;
            largestW = w;
        }
        if (w == 0 && want <= 64 && url.find("ab67616d00004851") != std::string::npos) small = url;
    }
    if (!best.empty()) return best;
    if (!small.empty()) return small;
    return !largest.empty() ? largest : any;
}

// {items: [{uri, profile: {name}}]}
std::vector<Link> readArtists(cJSON *artists) {
    std::vector<Link> out;
    cJSON *items = cJSON_GetObjectItem(artists, "items");
    cJSON *a = nullptr;
    cJSON_ArrayForEach(a, items) {
        Link l{jstr(a, "uri"), jstr(a, "profile.name")};
        if (!l.name.empty()) out.push_back(l);
    }
    return out;
}

std::string joinNames(const std::vector<Link> &links) {
    std::string out;
    for (size_t i = 0; i < links.size() && i < 3; i++) {
        if (i) out += ", ";
        out += links[i].name;
    }
    return out;
}

std::string releaseType(const std::string &t) {
    if (t == "SINGLE") return "Single";
    if (t == "EP") return "EP";
    if (t == "COMPILATION") return "Compilation";
    return "Album";
}

CatalogItem trackItem(cJSON *t) {
    CatalogItem it;
    it.kind = CatalogItem::TRACK;
    it.uri = jstr(t, "uri");
    it.name = jstr(t, "name");
    it.durationMs = static_cast<int>(jnum(t, "duration.totalMilliseconds"));
    it.artists = readArtists(cJSON_GetObjectItem(t, "artists"));
    it.album.uri = jstr(t, "albumOfTrack.uri");
    it.album.name = jstr(t, "albumOfTrack.name");
    it.imageUrl = pickImage(jget(t, "albumOfTrack.coverArt.sources"), ROW_IMAGE_MIN);
    it.playable = !cJSON_IsFalse(jget(t, "playability.playable"));
    it.subtitle = joinNames(it.artists);
    return it;
}

CatalogItem artistItem(cJSON *a) {
    CatalogItem it;
    it.kind = CatalogItem::ARTIST;
    it.uri = jstr(a, "uri");
    it.name = jstr(a, "profile.name");
    it.imageUrl = pickImage(jget(a, "visuals.avatarImage.sources"), ROW_IMAGE_MIN);
    it.subtitle = "Artist";
    return it;
}

// An album of search results ("Daft Punk, 2001") or of an artist page
// ("Album, 2001"; "The Weeknd, 2016" for an appearance).
CatalogItem albumItem(cJSON *a, bool byArtist) {
    CatalogItem it;
    it.kind = CatalogItem::ALBUM;
    it.uri = jstr(a, "uri");
    it.name = jstr(a, "name");
    it.artists = readArtists(cJSON_GetObjectItem(a, "artists"));
    it.imageUrl = pickImage(jget(a, "coverArt.sources"), ROW_IMAGE_MIN);
    int64_t year = jnum(a, "date.year");
    std::string first = byArtist && !it.artists.empty() ? joinNames(it.artists)
                                                        : releaseType(jstr(a, "type"));
    it.subtitle = year > 0 ? first + ", " + std::to_string(year) : first;
    return it;
}

CatalogItem playlistItem(cJSON *p) {
    CatalogItem it;
    it.kind = CatalogItem::PLAYLIST;
    it.uri = jstr(p, "uri");
    it.name = jstr(p, "name");
    cJSON *first = cJSON_GetArrayItem(jget(p, "images.items"), 0);
    it.imageUrl = pickImage(cJSON_GetObjectItem(first, "sources"), ROW_IMAGE_MIN);
    std::string owner = jstr(p, "ownerV2.data.name");
    it.subtitle = owner.empty() ? std::string("Playlist") : "By " + owner;
    return it;
}

void addItem(ItemList *out, const CatalogItem &it) {
    if (!it.uri.empty() && !it.name.empty()) out->items.push_back(it);
}

// {totalCount, items: [{releases: {items: [release]}}]}
bool readReleases(cJSON *list, bool byArtist, ItemList *out) {
    cJSON *items = cJSON_GetObjectItem(list, "items");
    if (!cJSON_IsArray(items)) return false;
    out->total = static_cast<int>(jnum(list, "totalCount"));
    cJSON *it = nullptr;
    cJSON_ArrayForEach(it, items) {
        cJSON *r = cJSON_GetArrayItem(jget(it, "releases.items"), 0);
        if (r != nullptr) addItem(out, albumItem(r, byArtist));
    }
    return true;
}

const char *releasesPath(ArtistSection s) {
    switch (s) {
        case AS_ALBUMS: return "data.artistUnion.discography.albums";
        case AS_SINGLES: return "data.artistUnion.discography.singles";
        case AS_COMPILATIONS: return "data.artistUnion.discography.compilations";
        case AS_APPEARS_ON: return "data.artistUnion.relatedContent.appearsOn";
        default: return nullptr;
    }
}

// Track: gid=1, restriction=11, file=12 { file_id=1, format=2 }, alternative=13.
// A song that plays everywhere as it is can start from here (SpotifyTrack).
void rememberFiles(const std::string &uri, const std::string &msg, const TrackMeta &meta) {
    PbField all(reinterpret_cast<const uint8_t*>(msg.data()), msg.size());
    auto gid = pbLenFields(all, 1);
    if (gid.empty() || uri != "spotify:track:" + gid_to_base62(pbString(gid[0]))) return;
    if (!pbLenFields(all, 11).empty() || !pbLenFields(all, 13).empty() || meta.durationMs <= 0) return;
    spotivita::SongFiles song;
    for (auto &f : pbLenFields(all, 12)) {
        auto id = pbLenFields(f, 1);
        const uint64_t format = pbVarintField(f, 2);
        if (id.empty() || format >= song.files.size()) continue;
        song.files[format].assign(id[0].first, id[0].first + id[0].second);
    }
    if (song.file(2).empty()) return;
    song.name = meta.name;
    song.album = meta.album;
    song.artist = meta.artists.empty() ? std::string() : meta.artists[0].name;
    song.imageUrl = meta.coverUrl;
    song.durationMs = meta.durationMs;
    spotivita::songFiles().remember({gid[0].first, gid[0].first + gid[0].second}, song);
}

}  // namespace

// BatchedExtensionResponse: extended_metadata=2 { extension_data=3 {
// header=1, entity_uri=2, extension_data=3 (Any) { value=2 } } }.
std::map<std::string, std::string> parseExtendedEntities(const std::string &body) {
    std::map<std::string, std::string> out;
    const uint8_t *data = reinterpret_cast<const uint8_t*>(body.data());
    for (auto &arr : pbLenFields(data, data + body.size(), 2)) {
        for (auto &d : pbLenFields(arr, 3)) {
            auto uri = pbLenFields(d, 2);
            auto any = pbLenFields(d, 3);
            if (uri.empty() || any.empty()) continue;
            auto value = pbLenFields(any[0], 2);
            if (!value.empty()) out[pbString(uri[0])] = pbString(value[0]);
        }
    }
    return out;
}

// metadata Track: name=2, album=3 { gid=1, name=2, cover_group=17 },
// artist=4 { gid=1, name=2 }, duration=7 (sint32).
TrackMeta parseTrackMeta(const std::string &msg) {
    TrackMeta m;
    PbField all(reinterpret_cast<const uint8_t*>(msg.data()), msg.size());
    auto n = pbLenFields(all, 2);
    if (!n.empty()) m.name = pbString(n[0]);
    auto album = pbLenFields(all, 3);
    if (!album.empty()) {
        m.albumLink = linkOf(album[0], "spotify:album:");
        m.album = m.albumLink.name;
        m.coverUrl = coverFromGroup(album[0]);
    }
    for (auto &a : pbLenFields(all, 4)) {
        Link l = linkOf(a, "spotify:artist:");
        if (l.name.empty()) continue;
        if (!m.artist.empty()) m.artist += ", ";
        m.artist += l.name;
        m.artists.push_back(l);
    }
    m.durationMs = pbZigzag(pbVarintField(all, 7));
    return m;
}

void parseExtendedMetadata(const std::string &body, std::map<std::string, TrackMeta> *out) {
    for (const auto &e : parseExtendedEntities(body)) {
        const TrackMeta &meta = (*out)[e.first] = parseTrackMeta(e.second);
        rememberFiles(e.first, e.second, meta);
    }
}

// metadata Album: name=2, artist=3 { gid=1, name=2 }, type=4 (1 album,
// 2 single, 3 compilation, 4 EP), date=6 { year=1 (sint32) },
// disc=11 { track=3 { gid=1 } }, cover_group=17.
bool parseAlbumMeta(const std::string &msg, AlbumMeta *out) {
    PbField all(reinterpret_cast<const uint8_t*>(msg.data()), msg.size());
    auto n = pbLenFields(all, 2);
    if (n.empty()) return false;
    out->name = pbString(n[0]);
    for (auto &a : pbLenFields(all, 3)) {
        Link l = linkOf(a, "spotify:artist:");
        if (!l.name.empty()) out->artists.push_back(l);
    }
    static const char *kTypes[] = {"Album", "Album", "Single", "Compilation", "EP"};
    uint64_t type = pbVarintField(all, 4);
    out->type = type < 5 ? kTypes[type] : "Album";
    auto date = pbLenFields(all, 6);
    if (!date.empty()) out->year = pbZigzag(pbVarintField(date[0], 1));
    out->coverUrl = coverFromGroup(all);
    for (auto &disc : pbLenFields(all, 11)) {
        for (auto &t : pbLenFields(disc, 3)) {
            auto gid = pbLenFields(t, 1);
            std::string id = gid.empty() ? std::string() : gid_to_base62(pbString(gid[0]));
            if (!id.empty()) out->trackUris.push_back("spotify:track:" + id);
        }
    }
    return true;
}

// Read by its addresses: "uri":"spotify:playlist:...", then, before the next
// one, "lastPlayedTime" in milliseconds, as a number or as text.
std::vector<Played> parseRecentlyPlayed(const std::string &json) {
    static const char kUri[] = "\"uri\"", kTime[] = "\"lastPlayedTime\"";
    static const std::string kUser = "spotify:user:", kLiked = ":collection";
    std::vector<Played> out;
    for (size_t at = json.find(kUri); at != std::string::npos;) {
        const size_t next = json.find(kUri, at + 1), from = json.find('"', at + sizeof(kUri) - 1);
        const size_t to = from == std::string::npos ? from : json.find('"', from + 1);
        if (to == std::string::npos) break;
        Played p;
        p.uri = json.substr(from + 1, to - from - 1);
        if (p.uri.size() > kLiked.size() && p.uri.compare(0, kUser.size(), kUser) == 0 &&
            p.uri.compare(p.uri.size() - kLiked.size(), kLiked.size(), kLiked) == 0) {
            p.uri = "spotify:collection:tracks";
        }
        const bool plain = p.uri.size() <= 64 && std::all_of(p.uri.begin(), p.uri.end(), [](unsigned char c) {
            return isalnum(c) || c == ':';
        });
        size_t time = json.find(kTime, to);
        if (time != std::string::npos && time < next) {
            time = json.find_first_of("0123456789", time + sizeof(kTime) - 1);
            if (time != std::string::npos) {
                p.at = static_cast<uint32_t>(strtoull(json.c_str() + time, nullptr, 10) / 1000);
            }
        }
        for (const char *kind : {"spotify:playlist:", "spotify:album:", "spotify:artist:",
                                 "spotify:collection:tracks"}) {
            if (!plain || p.uri.compare(0, strlen(kind), kind) != 0) continue;
            out.push_back(std::move(p));
            break;
        }
        at = next;
    }
    return out;
}

std::vector<Played> mergePlayed(std::vector<Played> a, const std::vector<Played> &b, size_t most) {
    a.insert(a.end(), b.begin(), b.end());
    std::stable_sort(a.begin(), a.end(), [](const Played &x, const Played &y) { return x.at > y.at; });
    std::vector<Played> out;
    for (auto &p : a) {
        if (out.size() >= most) break;
        const bool there = std::any_of(out.begin(), out.end(), [&p](const Played &o) { return o.uri == p.uri; });
        if (!there) out.push_back(std::move(p));
    }
    return out;
}

bool parseSearch(SearchKind kind, const std::string &json, ItemList *out) {
    static const char *kPaths[SEARCH_KINDS] = {
        "data.searchV2.tracksV2", "data.searchV2.artists", "data.searchV2.albumsV2",
        "data.searchV2.playlists",
    };
    cJSON *root = cJSON_Parse(json.c_str());
    cJSON *list = jget(root, kPaths[kind]);
    cJSON *items = cJSON_GetObjectItem(list, "items");
    bool ok = cJSON_IsArray(items);
    if (ok) out->total = static_cast<int>(jnum(list, "totalCount"));
    cJSON *it = nullptr;
    cJSON_ArrayForEach(it, items) {
        switch (kind) {
            case SEARCH_TRACKS: addItem(out, trackItem(jget(it, "item.data"))); break;
            case SEARCH_ARTISTS: addItem(out, artistItem(jget(it, "data"))); break;
            case SEARCH_ALBUMS: addItem(out, albumItem(jget(it, "data"), true)); break;
            default: addItem(out, playlistItem(jget(it, "data"))); break;
        }
    }
    cJSON_Delete(root);
    return ok;
}

// queryArtistOverview: data.artistUnion { uri, profile.name,
// visuals.avatarImage, stats.monthlyListeners, discography { topTracks,
// albums, singles, compilations }, relatedContent { appearsOn, featuringV2,
// relatedArtists } }.
bool parseArtistOverview(const std::string &json, ArtistInfo *out) {
    cJSON *root = cJSON_Parse(json.c_str());
    cJSON *a = jget(root, "data.artistUnion");
    out->name = jstr(a, "profile.name");
    bool ok = !out->name.empty();
    if (ok) {
        out->uri = jstr(a, "uri");
        out->imageUrl = pickImage(jget(a, "visuals.avatarImage.sources"), HEADER_IMAGE_MIN);
        out->monthlyListeners = jnum(a, "stats.monthlyListeners");

        cJSON *top = jget(a, "discography.topTracks.items");
        cJSON *entry = nullptr;
        cJSON_ArrayForEach(entry, top) {
            cJSON *t = cJSON_GetObjectItem(entry, "track");
            CatalogItem it = trackItem(t);
            int64_t plays = jnum(t, "playcount");
            if (plays > 0) it.subtitle = groupDigits(plays) + " plays";
            addItem(&out->sections[AS_POPULAR], it);
        }
        out->sections[AS_POPULAR].total = static_cast<int>(out->sections[AS_POPULAR].items.size());

        for (int s = AS_ALBUMS; s <= AS_APPEARS_ON; s++) {
            std::string path = releasesPath(static_cast<ArtistSection>(s));
            readReleases(jget(root, path.c_str()), s == AS_APPEARS_ON, &out->sections[s]);
        }

        cJSON *pl = jget(a, "relatedContent.featuringV2");
        cJSON *items = cJSON_GetObjectItem(pl, "items");
        cJSON_ArrayForEach(entry, items) {
            addItem(&out->sections[AS_PLAYLISTS], playlistItem(jget(entry, "data")));
        }
        out->sections[AS_PLAYLISTS].total = static_cast<int>(out->sections[AS_PLAYLISTS].items.size());

        cJSON *rel = jget(a, "relatedContent.relatedArtists.items");
        cJSON_ArrayForEach(entry, rel) addItem(&out->sections[AS_RELATED], artistItem(entry));
        out->sections[AS_RELATED].total = static_cast<int>(out->sections[AS_RELATED].items.size());
    }
    cJSON_Delete(root);
    return ok;
}

bool parseReleases(ArtistSection section, const std::string &json, ItemList *out) {
    const char *path = releasesPath(section);
    if (path == nullptr) return false;
    cJSON *root = cJSON_Parse(json.c_str());
    bool ok = readReleases(jget(root, path), section == AS_APPEARS_ON, out);
    cJSON_Delete(root);
    return ok;
}

std::string groupDigits(int64_t n) {
    std::string digits = std::to_string(n < 0 ? -n : n), out;
    for (size_t i = 0; i < digits.size(); i++) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return n < 0 ? "-" + out : out;
}
