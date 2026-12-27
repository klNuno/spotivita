#pragma once

#include <cstdint>
#include <vector>

// Decoded covers and avatars: RGBA8, rows without padding. Nothing here knows
// about the console, so the host tests run it.
struct Picture {
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    bool empty() const { return rgba.empty(); }
};

// The image at most maxSide pixels wide and high. Every source pixel counts,
// by the area it covers: a cover comes in one size and is drawn in several,
// and a linear filter that skips pixels makes the small ones shimmer.
Picture shrink(const Picture &from, int maxSide);

struct Color {
    uint8_t r = 0, g = 0, b = 0;
};

// The colour a cover lends to the page behind it: its most present vivid hue,
// dark enough for white type. A grey cover gives a grey.
Color coverTint(const Picture &cover);
