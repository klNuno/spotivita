#pragma once
#include <cstdint>
#include <vector>

struct TrackReference {
    std::vector<uint8_t> gid;
    bool isEpisode = false;
};
