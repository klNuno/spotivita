// The CPU clipper against a pixel-exact reference: what it draws must cover the
// same area, with the same colours, as the triangles cut by a scissor would.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>
#include "DrawClip.h"
#include "check.h"

using DrawClip::Rect;
using DrawClip::Vertex;

namespace {

float cross(const Vertex &a, const Vertex &b, float x, float y) {
    return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
}

// How many triangles cover a point, and the horizontal texture coordinate there.
struct Hit { int count = 0; float u = 0; };
Hit at(const std::vector<Vertex> &v, const uint16_t *idx, size_t n, float x, float y) {
    Hit hit;
    for (size_t i = 0; i + 2 < n; i += 3) {
        const Vertex &a = v[idx[i]], &b = v[idx[i + 1]], &c = v[idx[i + 2]];
        const float area = cross(a, b, c.x, c.y);
        if (std::fabs(area) < 1e-3f) continue;
        const float wa = cross(b, c, x, y) / area, wb = cross(c, a, x, y) / area, wc = cross(a, b, x, y) / area;
        if (wa <= 0 || wb <= 0 || wc <= 0) continue;
        hit.count++;
        hit.u = wa * a.u + wb * b.u + wc * c.u;
    }
    return hit;
}

struct Drawn {
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    bool complete;
};

Drawn clip(const std::vector<Vertex> &v, const std::vector<uint16_t> &idx, Rect r, size_t spare, size_t room) {
    Drawn out;
    out.vertices = v;
    out.vertices.resize(v.size() + spare);
    out.indices.resize(room);
    DrawClip::Output to = {out.vertices.data(), v.size(), out.vertices.size(), out.indices.data(), 0, room};
    out.complete = DrawClip::append(v.data(), idx.data(), idx.size(), r, 0, &to);
    CHECK(to.vertexCount <= out.vertices.size());
    CHECK(to.indexCount <= room);
    out.vertices.resize(to.vertexCount);
    out.indices.resize(to.indexCount);
    return out;
}

void testInsideIsUntouched() {
    std::vector<Vertex> v = {{0, 0, 0, 0, 1}, {10, 0, 1, 0, 2}, {10, 10, 1, 1, 3}, {0, 10, 0, 1, 4}};
    std::vector<uint16_t> idx = {0, 1, 2, 0, 2, 3};
    Drawn d = clip(v, idx, {0, 0, 10, 10}, 0, 6);
    CHECK(d.complete);
    CHECK(d.indices == idx);
}

void testOutsideIsDropped() {
    std::vector<Vertex> v = {{20, 0, 0, 0, 0}, {30, 0, 0, 0, 0}, {30, 9, 0, 0, 0}};
    Drawn d = clip(v, {0, 1, 2}, {0, 0, 10, 10}, 16, 32);
    CHECK(d.complete);
    CHECK(d.indices.empty());
}

void testRandomTriangles() {
    srand(7);
    auto coordinate = [] { return static_cast<float>(rand() % 1600 - 300) / 10.0f; };
    int cut = 0;
    for (int round = 0; round < 3000; round++) {
        std::vector<Vertex> v;
        for (int k = 0; k < 3; k++) {
            float x = coordinate(), y = coordinate();
            v.push_back({x, y, x / 100, y / 100, 0xFF336699u});
        }
        Rect r = {20, 30, 80, 70};
        const std::vector<uint16_t> idx = {0, 1, 2};
        Drawn d = clip(v, idx, r, 8, 32);
        CHECK(d.complete);
        cut += d.vertices.size() > 3;
        for (size_t i = 3; i < d.vertices.size(); i++) {
            const Vertex &p = d.vertices[i];
            CHECK(p.x > r.x0 - 0.01f && p.x < r.x1 + 0.01f && p.y > r.y0 - 0.01f && p.y < r.y1 + 0.01f);
            CHECK(p.color == 0xFF336699u);
        }
        for (int s = 0; s < 40; s++) {
            const float x = coordinate(), y = coordinate();
            // Points on an edge may fall on either side.
            bool edge = false;
            for (int k = 0; k < 3; k++) {
                const Vertex &a = v[k], &b = v[(k + 1) % 3];
                edge |= std::fabs(cross(a, b, x, y)) < 0.3f * std::hypot(b.x - a.x, b.y - a.y);
            }
            for (float line : {x - r.x0, x - r.x1, y - r.y0, y - r.y1}) edge |= std::fabs(line) < 0.3f;
            if (edge) continue;
            const bool visible = x > r.x0 && x < r.x1 && y > r.y0 && y < r.y1;
            const Hit want = visible ? at(v, idx.data(), 3, x, y) : Hit();
            const Hit got = at(d.vertices, d.indices.data(), d.indices.size(), x, y);
            // On the seam between two pieces the point belongs to neither.
            if (want.count == 1 && got.count == 0) {
                const Hit beside = at(d.vertices, d.indices.data(), d.indices.size(), x + 0.02f, y + 0.013f);
                CHECK(beside.count == 1);
                continue;
            }
            CHECK(got.count == want.count);
            if (want.count) CHECK(std::fabs(got.u - want.u) < 0.01f);
        }
    }
    CHECK(cut > 500);
}

void testColoursAreMixed() {
    std::vector<Vertex> v = {{0, 0, 0, 0, 0xFF000000u}, {100, 0, 0, 0, 0xFF0000C8u}, {0, 100, 0, 0, 0xFF000000u}};
    Drawn d = clip(v, {0, 1, 2}, {0, 0, 50, 100}, 8, 32);
    bool found = false;
    for (size_t i = 3; i < d.vertices.size(); i++) {
        const Vertex &p = d.vertices[i];
        if (std::fabs(p.x - 50) < 0.01f && std::fabs(p.y) < 0.01f) {
            found = true;
            CHECK(p.color == 0xFF000064u);
        }
    }
    CHECK(found);
}

void testNoRoom() {
    std::vector<Vertex> v = {{-5, 0, 0, 0, 0}, {30, 0, 0, 0, 0}, {30, 30, 0, 0, 0}, {1, 1, 0, 0, 0}, {5, 1, 0, 0, 0},
                             {5, 5, 0, 0, 0}};
    Drawn d = clip(v, {0, 1, 2, 3, 4, 5}, {0, 0, 10, 10}, 0, 32);
    CHECK(!d.complete);                                    // the cut one needs corners
    CHECK((d.indices == std::vector<uint16_t>{3, 4, 5}));  // the whole one does not
    CHECK(!clip(v, {3, 4, 5}, {0, 0, 10, 10}, 0, 2).complete);
}

}  // namespace

int main() {
    testInsideIsUntouched();
    testOutsideIsDropped();
    testRandomTriangles();
    testColoursAreMixed();
    testNoRoom();
    return check_report("draw_clip", 5);
}
