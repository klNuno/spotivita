// PlaybackScreen, Home: what the account played last, here or on another
// device, comes before the library.
#include "PlaybackScreen.h"

#include <psp2/kernel/processmgr.h>
#include <Logger.h>

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "API.h"
#include "Gui.h"
#include "ScreenUtil.h"
#include "Utils.h"

namespace {
constexpr size_t SHOWN = 8;
constexpr uint64_t LOOK_AGAIN_US = 600000000, RETRY_US = 120000000;
constexpr char ALBUM[] = "spotify:album:", ARTIST[] = "spotify:artist:";

std::vector<std::string> fieldsOf(const std::string &line) {
    std::vector<std::string> out;
    for (size_t at = 0; at <= line.size();) {
        const size_t end = std::min(line.find('\t', at), line.size());
        out.push_back(line.substr(at, end - at));
        at = end + 1;
    }
    return out;
}
}  // namespace

CatalogItem PlaybackScreen::itemOf(const HomeItem &item) {
    CatalogItem out;
    out.kind = startsWith(item.uri, ARTIST) ? CatalogItem::ARTIST : startsWith(item.uri, ALBUM) ? CatalogItem::ALBUM
                                                                                            : CatalogItem::PLAYLIST;
    out.uri = item.uri;
    out.name = item.name;
    out.subtitle = item.subtitle;
    out.imageUrl = item.imageUrl;
    return out;
}

void PlaybackScreen::loadHome() {
    std::string text;
    if (!read_file(HOME_FILE, &text)) return;
    for (size_t at = 0; at < text.size() && recent.size() < SHOWN;) {
        const size_t end = std::min(text.find('\n', at), text.size());
        const auto fields = fieldsOf(text.substr(at, end - at));
        at = end + 1;
        if (fields.size() != 5 || !startsWith(fields[0], "spotify:")) continue;
        recent.push_back({fields[0], static_cast<uint32_t>(strtoul(fields[1].c_str(), nullptr, 10)), fields[2],
                          fields[3], fields[4]});
    }
}

// When nobody waits for something else.
void PlaybackScreen::refreshHome() {
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (homeBusy || now < std::min(homeAtUs, homeNamesAtUs) || libraryState != LoadState::LOADED || namesLeft > 0 ||
        local.loading || !gui->api.has_token() || gui->net.busy() || !network_up()) return;
    if (now < homeAtUs) {
        nameHome();
        return;
    }
    homeBusy = true;
    gui->net.post([this] {
        const ApiResult answer = gui->api.get_recently_played();
        const std::vector<Played> lists = parseRecentlyPlayed(answer.body);
        CSPOT_LOG(info, "Played last: HTTP %ld, %d lists", answer.status, static_cast<int>(lists.size()));
        gui->net.deliver([this, lists, ok = answer.ok()] {
            homeBusy = false;
            homeAtUs = sceKernelGetProcessTimeWide() + (ok ? LOOK_AGAIN_US : RETRY_US);
            homeNamesAtUs = 0;
            playedLast(lists);
        });
    });
}

void PlaybackScreen::playedLast(const std::vector<Played> &lists) {
    std::map<std::string, HomeItem> known;
    std::vector<Played> here;
    std::string before, after;
    for (auto &item : recent) {
        here.push_back({item.uri, item.at});
        before += item.uri + " " + std::to_string(item.at) + "\n";
        known[item.uri] = std::move(item);
    }
    recent.clear();
    for (const auto &played : mergePlayed(here, lists, SHOWN)) {
        HomeItem item = std::move(known[played.uri]);
        item.uri = played.uri;
        item.at = played.at;
        after += item.uri + " " + std::to_string(item.at) + "\n";
        recent.push_back(std::move(item));
    }
    if (before == after) return;
    homeNamesAtUs = 0;
    keepHome();
}

void PlaybackScreen::keepHome() {
    std::string table;
    for (const auto &item : recent) {
        table += item.uri + "\t" + std::to_string(item.at) + "\t" + plainField(item.name) + "\t" +
                 plainField(item.imageUrl) + "\t" + plainField(item.subtitle) + "\n";
    }
    save(HOME_FILE, std::move(table));
}

// The names and the pictures of those the library does not have.
void PlaybackScreen::nameHome() {
    std::vector<HomeItem> wanted;
    for (const auto &item : recent) {
        const int i = findPlaylist(playlists, item.uri);
        if (item.name.empty() && !item.nameless && (i < 0 || playlists[i].external)) wanted.push_back(item);
    }
    homeNamesAtUs = wanted.empty() ? UINT64_MAX : sceKernelGetProcessTimeWide() + RETRY_US;
    if (wanted.empty()) return;
    homeBusy = true;
    gui->net.post([this, wanted]() mutable {
        for (const char *kind : {ALBUM, ARTIST}) {
            std::vector<std::string> uris;
            for (const auto &item : wanted) {
                if (startsWith(item.uri, kind)) uris.push_back(item.uri);
            }
            if (uris.empty()) continue;
            const bool album = kind == ALBUM;
            const ApiResult answer = gui->api.get_extended(uris, album ? EXT_ALBUM_V4 : EXT_ARTIST_V4);
            auto entities = parseExtendedEntities(answer.body);
            for (auto &item : wanted) {
                if (!startsWith(item.uri, kind)) continue;
                AlbumMeta meta;
                item.nameless = answer.ok() && !parseAlbumMeta(entities[item.uri], &meta);
                item.name = meta.name;
                item.imageUrl = meta.coverUrl;
                item.subtitle = album ? meta.type : "Artist";
                if (album && meta.year > 0) item.subtitle += ", " + std::to_string(meta.year);
            }
        }
        for (auto &item : wanted) {
            if (!startsWith(item.uri, SPOTIFY_PLAYLIST_HEADER)) continue;
            const ApiResult answer = gui->api.get_playlist(item.uri.substr(item.uri.rfind(':') + 1), 1);
            const ListHeader header = parseListHeader(answer.body);
            // Private or deleted: Spotify will not say more later.
            const bool refused = answer.status == 400 || answer.status == 403 || answer.status == 404;
            item.nameless = refused || (answer.ok() && header.name.empty());
            item.name = header.name;
            item.imageUrl = header.picture;
            item.subtitle = header.owner.empty() ? "Playlist" : "By " + header.owner;
        }
        gui->net.deliver([this, wanted] {
            homeBusy = false;
            for (const auto &named : wanted) {
                for (auto &item : recent) {
                    if (item.uri != named.uri || !item.name.empty()) continue;
                    item.name = named.name;
                    item.imageUrl = named.imageUrl;
                    item.subtitle = named.subtitle;
                    item.nameless = named.nameless;
                }
            }
            keepHome();
        });
    });
}

// A list that starts here is the last one played, whatever the clock says.
void PlaybackScreen::rememberPlayed(const std::string &context) {
    Played now;
    const bool likedSongs = startsWith(context, "spotify:user:") && context.find(":collection") != std::string::npos;
    now.uri = likedSongs ? LIKED_SONGS_URI : context;
    const bool list = startsWith(now.uri, SPOTIFY_PLAYLIST_HEADER) || startsWith(now.uri, ALBUM);
    if (!likedSongs && !list && !startsWith(now.uri, ARTIST)) return;
    now.at = static_cast<uint32_t>(time(nullptr));
    if (!recent.empty()) now.at = std::max(now.at, recent.front().at + 1);
    playedLast({now});
    // What its page shows is known already.
    HomeItem &item = recent.front();
    const int i = findPlaylist(playlists, now.uri);
    const auto artist = artists.find(now.uri);
    if (i >= 0 && playlists[i].external) {
        item.name = playlists[i].name;
        item.imageUrl = playlists[i].imageUrl;
        item.subtitle = playlists[i].subtitle;
    } else if (artist != artists.end()) {
        item.name = artist->second.info.name;
        item.imageUrl = artist->second.info.imageUrl;
        item.subtitle = "Artist";
    } else {
        return;
    }
    keepHome();
}
