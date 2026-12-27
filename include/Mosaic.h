#pragma once

#include <algorithm>
#include <string>
#include <vector>

// What Spotify shows for a playlist without a picture of its own: the covers
// of its first four albums side by side, made by its mosaic service. With
// fewer albums, the first cover alone; without any, nothing.
const size_t MOSAIC_COVERS = 4;

inline void addCover(std::vector<std::string> *covers, const std::string &url) {
    if (!url.empty() && std::find(covers->begin(), covers->end(), url) == covers->end()) covers->push_back(url);
}

inline std::string playlistMosaic(const std::vector<std::string> &covers) {
    if (covers.empty()) return "";
    std::string out = "https://mosaic.scdn.co/300/";
    for (size_t i = 0; i < MOSAIC_COVERS; i++) {
        const size_t id = i < covers.size() ? covers[i].rfind('/') : std::string::npos;
        // A cover identifier is 20 bytes in hexadecimal.
        if (id == std::string::npos || covers[i].size() - id - 1 != 40) return covers[0];
        out.append(covers[i], id + 1, std::string::npos);
    }
    return out;
}
