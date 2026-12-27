#include "DrawClip.h"

#include <algorithm>
#include <vector>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

namespace DrawClip {
namespace {

// A triangle cut by four edges has seven corners at most.
constexpr int MAX_CORNERS = 7;

uint32_t mixColor(uint32_t a, uint32_t b, float t) {
    if (a == b) return a;
    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        float from = static_cast<float>((a >> shift) & 0xFF), to = static_cast<float>((b >> shift) & 0xFF);
        out |= static_cast<uint32_t>(from + (to - from) * t + 0.5f) << shift;
    }
    return out;
}

Vertex mix(const Vertex &a, const Vertex &b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t,
            mixColor(a.color, b.color, t)};
}

// Signed distance inside one edge of the rectangle.
float inside(const Vertex &p, const Rect &r, int edge) {
    switch (edge) {
        case 0: return p.x - r.x0;
        case 1: return r.x1 - p.x;
        case 2: return p.y - r.y0;
        default: return r.y1 - p.y;
    }
}

int cut(Vertex *corners, const Rect &clip) {
    int n = 3;
    for (int edge = 0; edge < 4 && n > 0; edge++) {
        Vertex next[MAX_CORNERS + 1];
        int m = 0;
        for (int i = 0; i < n; i++) {
            const Vertex &a = corners[i], &b = corners[(i + 1) % n];
            const float da = inside(a, clip, edge), db = inside(b, clip, edge);
            if (da >= 0) next[m++] = a;
            if ((da > 0 && db < 0) || (da < 0 && db > 0)) next[m++] = mix(a, b, da / (da - db));
        }
        n = m;
        for (int i = 0; i < n; i++) corners[i] = next[i];
    }
    return n;
}

// For each vertex, one bit per edge it lies beyond: left 1, top 2, right 4,
// bottom 8. Returns all of them together. A float comparison that ends in a
// branch stalls the Cortex-A9, so NEON does the four at once.
uint8_t beyond(const Vertex *vertices, size_t count, const Rect &r, uint8_t *bits) {
#ifdef __ARM_NEON
    const float low[2] = {r.x0, r.y0}, high[2] = {r.x1, r.y1};
    const float32x2_t lo = vld1_f32(low), hi = vld1_f32(high);
    static const uint32_t weights[4] = {1, 2, 4, 8};
    const uint32x2_t loBits = vld1_u32(weights), hiBits = vld1_u32(weights + 2);
    uint32x2_t all = vdup_n_u32(0);
    for (size_t i = 0; i < count; i++) {
        const float32x2_t p = vld1_f32(&vertices[i].x);
        uint32x2_t out = vorr_u32(vand_u32(vclt_f32(p, lo), loBits), vand_u32(vcgt_f32(p, hi), hiBits));
        out = vpadd_u32(out, out);
        all = vorr_u32(all, out);
        vst1_lane_u8(bits + i, vreinterpret_u8_u32(out), 0);
    }
    return static_cast<uint8_t>(vget_lane_u32(all, 0));
#else
    uint8_t all = 0;
    for (size_t i = 0; i < count; i++) {
        const Vertex &p = vertices[i];
        bits[i] = static_cast<uint8_t>((p.x < r.x0) | (p.y < r.y0) << 1 | (p.x > r.x1) << 2 | (p.y > r.y1) << 3);
        all |= bits[i];
    }
    return all;
#endif
}

}  // namespace

bool append(const Vertex *vertices, const uint16_t *indices, size_t count, const Rect &clip,
            uint16_t base, Output *out) {
    count -= count % 3;
    if (count == 0) return true;
    // A command draws from one stretch of its list.
    uint16_t lowest = 0xFFFF, highest = 0;
    for (size_t i = 0; i < count; i++) {
        lowest = std::min(lowest, indices[i]);
        highest = std::max(highest, indices[i]);
    }
    static std::vector<uint8_t> flags;   // only the GUI thread draws
    if (flags.size() <= highest) flags.resize(highest + 1);
    const uint8_t any = beyond(vertices + lowest, highest - lowest + 1, clip, flags.data() + lowest);

    uint16_t *to = out->indices + out->indexCount;
    uint16_t *const end = out->indices + out->indexRoom;
    if (any == 0 && count <= static_cast<size_t>(end - to)) {
        for (size_t i = 0; i < count; i++) to[i] = static_cast<uint16_t>(base + indices[i]);
        out->indexCount += count;
        return true;
    }

    bool complete = true;
    for (size_t i = 0; i < count; i += 3) {
        const uint16_t ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
        const uint8_t ba = flags[ia], bb = flags[ib], bc = flags[ic];
        if (ba & bb & bc) continue;
        if ((ba | bb | bc) == 0) {
            if (end - to < 3) {
                complete = false;
                break;
            }
            *to++ = static_cast<uint16_t>(base + ia);
            *to++ = static_cast<uint16_t>(base + ib);
            *to++ = static_cast<uint16_t>(base + ic);
            continue;
        }
        Vertex corners[MAX_CORNERS + 1] = {vertices[ia], vertices[ib], vertices[ic]};
        const int n = cut(corners, clip);
        if (n < 3) continue;
        const size_t first = out->vertexCount;
        if (first + n > out->vertexRoom || first + n > 0xFFFF || end - to < 3 * (n - 2)) {
            complete = false;
            continue;
        }
        for (int k = 0; k < n; k++) out->vertices[first + k] = corners[k];
        out->vertexCount += n;
        for (int k = 1; k + 1 < n; k++) {
            *to++ = static_cast<uint16_t>(first);
            *to++ = static_cast<uint16_t>(first + k);
            *to++ = static_cast<uint16_t>(first + k + 1);
        }
    }
    out->indexCount = static_cast<size_t>(to - out->indices);
    return complete;
}

}  // namespace DrawClip
