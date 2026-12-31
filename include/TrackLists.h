#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "Proto.h"

// The songs kept on this Vita before the heart was the one of the account.
constexpr char SAVED_FILE[] = "ux0:data/cspot/saved.tsv";
// One file per opened playlist: its rows with titles, so a reopen (even of a
// 4000-track list) shows at once and only new tracks need metadata.
constexpr char TRACK_CACHE_DIR[] = "ux0:data/cspot/tracks";

struct TrackRow {
    std::string name;     // "" until metadata arrives
    std::string artist;
    std::string album;
    std::string uri;      // spotify:track:<id>
    uint32_t position = 0;  // index inside the playlist (custom order)
    int durationMs = 0;
    int64_t addedMs = 0;  // when it joined the playlist, 0 if unknown
};

// One entry of a track list, before its metadata.
struct ListItem {
    std::string uri;
    int64_t addedMs;
};

// Header of a playlist opened from the catalog: attributes=3 { name=1,
// picture=13 { size=1, url=2 } }, owner_username=16.
struct ListHeader {
    std::string name, picture, owner;
};
ListHeader parseListHeader(const std::string &body);
std::string playlistPicture(const PbField &attributes);

std::string parseLikedPage(const std::string &body, std::vector<ListItem> *items);
std::vector<ListItem> parseListItems(const std::string &body, size_t limit);
std::vector<TrackRow> rowsFromItems(const std::vector<ListItem> &items, const std::vector<TrackRow> &known);
// The song `uri` where it was in the list, or as close as it is now. Null when
// it left.
TrackRow *rowNear(std::vector<TrackRow> *rows, size_t at, const std::string &uri);
bool sameRows(const std::vector<TrackRow> &a, const std::vector<TrackRow> &b);

// Text for one field of a file whose fields end in a tab.
std::string plainField(const std::string &s);
std::string trackTable(const std::vector<TrackRow> &rows);
void saveTrackCache(const std::string &uri, const std::vector<TrackRow> &rows);
std::vector<TrackRow> loadTrackCache(const std::string &uri);
