#pragma once

#include <cstddef>
#include <cstdint>

// Cuts triangles to a rectangle on the CPU.
//
// vita2d clips through the stencil buffer: each new rectangle costs two full
// screen draws, and ImGui changes it for every pane, popup and list. Nearly
// all of what ImGui submits already lies inside its rectangle, so testing the
// corners here removes those draws and lets commands share one draw call.
namespace DrawClip {

// Same layout as ImDrawVert.
struct Vertex {
    float x, y, u, v;
    uint32_t color;
};

struct Rect {
    float x0, y0, x1, y1;
};

// Where the triangles go. Both arrays may be write-combined GPU memory: they
// are only written, in order. `vertexCount` starts at the vertices the caller
// already copied: indices count from there.
struct Output {
    Vertex *vertices;
    size_t vertexCount, vertexRoom;
    uint16_t *indices;
    size_t indexCount, indexRoom;
};

// Appends `count` indices of `vertices`, whose copy starts at `base` in the
// output, cut to `clip`. False when a triangle had to be dropped for lack of
// room.
bool append(const Vertex *vertices, const uint16_t *indices, size_t count, const Rect &clip,
            uint16_t base, Output *out);

}  // namespace DrawClip
