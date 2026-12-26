#pragma once
#include <functional>
#include <string>

#include "TrackReference.h"

struct TrackInfo {
    std::string name, album, artist, imageUrl;
    int duration = 0;
    std::string gid;
};
typedef std::function<void(TrackInfo &)> trackChangedCallback;
