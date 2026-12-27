#include "Picture.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

// On this relative luminance white type has a contrast of 9.7:1 and the grey
// of secondary text 4.6:1.
constexpr float TINT_LUMINANCE = 0.058f;
constexpr int HUES = 24;

float linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

float luminance(const float *rgb) {
    return 0.2126f * linear(rgb[0]) + 0.7152f * linear(rgb[1]) + 0.0722f * linear(rgb[2]);
}

}  // namespace

Picture shrink(const Picture &from, int maxSide) {
    const int side = std::max(from.w, from.h);
    if (from.empty() || side <= maxSide) return from;
    Picture out;
    out.w = std::max(1, (from.w * maxSide + side / 2) / side);
    out.h = std::max(1, (from.h * maxSide + side / 2) / side);
    out.rgba.resize(static_cast<size_t>(out.w) * out.h * 4);

    // 8 fractional bits: where output pixel i starts in the source.
    auto edge = [](int i, int size, int count) {
        return static_cast<int>(static_cast<int64_t>(i) * size * 256 / count);
    };
    const size_t rowBytes = static_cast<size_t>(from.w) * 4;
    std::vector<uint32_t> rows(rowBytes);
    for (int y = 0; y < out.h; y++) {
        const int top = edge(y, from.h, out.h), bottom = edge(y + 1, from.h, out.h);
        std::fill(rows.begin(), rows.end(), 0);
        for (int sy = top >> 8; sy << 8 < bottom; sy++) {
            const uint32_t weight = std::min(bottom, (sy + 1) << 8) - std::max(top, sy << 8);
            const uint8_t *src = from.rgba.data() + sy * rowBytes;
            for (size_t i = 0; i < rowBytes; i++) rows[i] += src[i] * weight;
        }
        // Back to 16 bits a channel, so that any width fits in the sums below.
        const uint32_t height = bottom - top;
        for (uint32_t &v : rows) v = v / height * 256 + v % height * 256 / height;

        uint8_t *dst = out.rgba.data() + static_cast<size_t>(y) * out.w * 4;
        for (int x = 0; x < out.w; x++, dst += 4) {
            const int left = edge(x, from.w, out.w), right = edge(x + 1, from.w, out.w);
            uint64_t sum[4] = {};
            for (int sx = left >> 8; sx << 8 < right; sx++) {
                const uint32_t weight = std::min(right, (sx + 1) << 8) - std::max(left, sx << 8);
                for (int c = 0; c < 4; c++) sum[c] += static_cast<uint64_t>(rows[sx * 4 + c]) * weight;
            }
            const uint64_t total = static_cast<uint64_t>(right - left) * 256;
            for (int c = 0; c < 4; c++) dst[c] = static_cast<uint8_t>((sum[c] + total / 2) / total);
        }
    }
    return out;
}

Color coverTint(const Picture &cover) {
    struct Bin { float weight = 0, rgb[3] = {}; } bins[HUES], all;
    const size_t pixels = cover.rgba.size() / 4;
    const size_t step = std::max<size_t>(1, pixels / 4096);
    for (size_t i = 0; i < pixels; i += step) {
        const uint8_t *p = &cover.rgba[i * 4];
        const float rgb[3] = {p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f};
        const float hi = std::max({rgb[0], rgb[1], rgb[2]}), lo = std::min({rgb[0], rgb[1], rgb[2]});
        const float chroma = hi - lo;
        auto add = [&rgb](Bin *bin, float weight) {
            bin->weight += weight;
            for (int c = 0; c < 3; c++) bin->rgb[c] += rgb[c] * weight;
        };
        add(&all, 1.0f);
        if (chroma < 0.08f) continue;
        float hue = hi == rgb[0] ? (rgb[1] - rgb[2]) / chroma
                  : hi == rgb[1] ? 2.0f + (rgb[2] - rgb[0]) / chroma
                                 : 4.0f + (rgb[0] - rgb[1]) / chroma;
        const int bin = static_cast<int>((hue < 0 ? hue + 6.0f : hue) * HUES / 6.0f) % HUES;
        // A vivid pixel says more than a dull one.
        add(&bins[bin], chroma * chroma);
    }
    if (all.weight == 0) return {};

    // Neighbouring hues belong together: a face or a sky never falls in one.
    auto around = [&bins](int i) {
        return bins[(i + HUES - 1) % HUES].weight + bins[i].weight + bins[(i + 1) % HUES].weight;
    };
    int best = 0;
    for (int i = 1; i < HUES; i++) {
        if (around(i) > around(best)) best = i;
    }
    float rgb[3] = {}, weight = 0;
    // Too few vivid pixels: the page stays as grey as the cover.
    const bool vivid = around(best) > 0.004f * all.weight;
    for (int i = -1; i <= 1 && vivid; i++) {
        const Bin &b = bins[(best + i + HUES) % HUES];
        weight += b.weight;
        for (int c = 0; c < 3; c++) rgb[c] += b.rgb[c];
    }
    if (!vivid) {
        weight = 3.0f;
        rgb[0] = rgb[1] = rgb[2] = std::max(0.02f, all.rgb[0] + all.rgb[1] + all.rgb[2]) / all.weight;
    }
    for (float &c : rgb) c /= weight;

    // Same hue at the wanted luminance. Scaling keeps the ratio between the
    // channels; what a full channel cannot give goes to all three.
    float lo = 0.0f, hi = 1.0f / std::max({rgb[0], rgb[1], rgb[2], 0.001f});
    float scaled[3];
    for (int i = 0; i < 16; i++) {
        const float mid = (lo + hi) / 2;
        for (int c = 0; c < 3; c++) scaled[c] = rgb[c] * mid;
        (luminance(scaled) < TINT_LUMINANCE ? lo : hi) = mid;
    }
    auto byte = [&](int c) { return static_cast<uint8_t>(std::min(1.0f, rgb[c] * lo) * 255.0f + 0.5f); };
    return {byte(0), byte(1), byte(2)};
}
