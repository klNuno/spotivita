#include "Render.h"

#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>
#include <Logger.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <memory>
#include <vector>
#include "DrawClip.h"

// Shader blobs linked from libimgui_vita2d.a (only these two objects are pulled
// in; its backend object is never referenced).
extern "C" {
extern const SceGxmProgram _binary_assets_imgui_v_cg_gxp_start;
extern const SceGxmProgram _binary_assets_imgui_f_cg_gxp_start;
}

namespace Render {
namespace {

const int SCREEN_W = 960;
const int SCREEN_H = 544;
// vita2d's per-frame scratch memory: ImGui vertices and indices are copied
// here every frame. A full library list is ~150 KB; the default 1 MB pool left
// no margin for the log view.
const unsigned int POOL_SIZE = 4 * 1024 * 1024;
// Corners added by triangles cut at the edge of a pane, in one buffer.
const size_t CUT_VERTICES = 4096;

SceGxmShaderPatcherId g_vertexId;
SceGxmShaderPatcherId g_fragmentId;
SceGxmVertexProgram *g_vertex = nullptr;
SceGxmFragmentProgram *g_fragment = nullptr;
const SceGxmProgramParameter *g_wvp = nullptr;
float g_ortho[16];
vita2d_texture *g_font = nullptr;
bool g_poolWarned = false;
Stats g_stats;

// ---- Textures --------------------------------------------------------------
//
// vita2d gives each texture its own memory block, and video memory comes in
// blocks of 256 KB: a 36 KB thumbnail used 256, and each one that scrolled in
// or out cost several system calls. Thumbnails take a slot of one shared block.

struct Texture : vita2d_texture {
    int slots = -1;   // index in g_slots, -1 for a block of its own
    int slot = 0;
};

struct Slots {
    int side;
    int count;
    uint8_t *base = nullptr;
    std::vector<int> free{};
    size_t bytes() const { return static_cast<size_t>(side) * side * 4; }
};
// Rows and tiles, then page headers. ThumbCache keeps 96 textures.
Slots g_slots[] = {{96, 112}, {160, 23}};

std::vector<Texture *> g_retired;   // freed once the GPU is done with them

const size_t VRAM_PAGE = 256 * 1024;

uint8_t *allocVram(size_t bytes, SceUID *uid) {
    bytes = (bytes + VRAM_PAGE - 1) / VRAM_PAGE * VRAM_PAGE;
    *uid = sceKernelAllocMemBlock("texture", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, bytes, nullptr);
    if (*uid < 0) return nullptr;
    void *base = nullptr;
    if (sceKernelGetMemBlockBase(*uid, &base) < 0 || sceGxmMapMemory(base, bytes, SCE_GXM_MEMORY_ATTRIB_READ) < 0) {
        sceKernelFreeMemBlock(*uid);
        return nullptr;
    }
    return static_cast<uint8_t *>(base);
}

void initSlots() {
    size_t bytes = 0;
    for (const Slots &s : g_slots) bytes += s.bytes() * s.count;
    SceUID uid;
    uint8_t *base = allocVram(bytes, &uid);
    if (base == nullptr) return;   // each texture then takes its own block
    for (Slots &s : g_slots) {
        s.base = base;
        base += s.bytes() * s.count;
        for (int i = s.count; i-- > 0;) s.free.push_back(i);
    }
}

Texture *create(const uint8_t *pixels, int w, int h, SceGxmTextureFormat format, int texel) {
    if (pixels == nullptr || w <= 0 || h <= 0) return nullptr;
    const size_t stride = static_cast<size_t>((w + 7) & ~7) * texel;   // linear textures: 8 texels
    auto tex = std::make_unique<Texture>();
    tex->data_UID = -1;
    uint8_t *data = nullptr;
    for (int i = 0; i < static_cast<int>(std::size(g_slots)) && data == nullptr; i++) {
        Slots &s = g_slots[i];
        if (stride * h > s.bytes() || stride * h * 4 < s.bytes() || s.free.empty()) continue;
        tex->slots = i;
        tex->slot = s.free.back();
        s.free.pop_back();
        data = s.base + s.bytes() * tex->slot;
    }
    if (data == nullptr) data = allocVram(stride * h, &tex->data_UID);
    if (data == nullptr) return nullptr;
    for (int y = 0; y < h; y++) {
        memcpy(data + y * stride, pixels + static_cast<size_t>(y) * w * texel, static_cast<size_t>(w) * texel);
    }
    sceGxmTextureInitLinear(&tex->gxm_tex, data, format, w, h, 0);
    sceGxmTextureSetMinFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    // Clamp, or linear filtering blends the opposite edge into the border.
    sceGxmTextureSetUAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    return tex.release();
}

void destroy(Texture *tex) {
    if (tex->slots >= 0) {
        g_slots[tex->slots].free.push_back(tex->slot);
    } else {
        sceGxmUnmapMemory(sceGxmTextureGetData(&tex->gxm_tex));
        sceKernelFreeMemBlock(tex->data_UID);
    }
    delete tex;
}

// ---- Drawing ---------------------------------------------------------------

const SceGxmProgram *vertexProgram() { return &_binary_assets_imgui_v_cg_gxp_start; }
const SceGxmProgram *fragmentProgram() { return &_binary_assets_imgui_f_cg_gxp_start; }

// Same matrix as the stock imgui_vita2d backend (near 0, far 1), which these
// shaders were written against.
void orthographic(float *m, float l, float r, float b, float t) {
    memset(m, 0, 16 * sizeof(float));
    m[0x0] = 2.0f / (r - l);
    m[0xC] = -(r + l) / (r - l);
    m[0x5] = 2.0f / (t - b);
    m[0xD] = -(t + b) / (t - b);
    m[0xA] = -2.0f;
    m[0xE] = 1.0f;
    m[0xF] = 1.0f;
}

bool createPrograms() {
    SceGxmShaderPatcher *patcher = vita2d_get_shader_patcher();
    if (sceGxmProgramCheck(vertexProgram()) < 0 || sceGxmProgramCheck(fragmentProgram()) < 0 ||
        sceGxmShaderPatcherRegisterProgram(patcher, vertexProgram(), &g_vertexId) < 0 ||
        sceGxmShaderPatcherRegisterProgram(patcher, fragmentProgram(), &g_fragmentId) < 0) {
        return false;
    }
    const SceGxmProgramParameter *pos = sceGxmProgramFindParameterByName(vertexProgram(), "aPosition");
    const SceGxmProgramParameter *uv = sceGxmProgramFindParameterByName(vertexProgram(), "aTexcoord");
    const SceGxmProgramParameter *col = sceGxmProgramFindParameterByName(vertexProgram(), "aColor");
    g_wvp = sceGxmProgramFindParameterByName(vertexProgram(), "wvp");
    if (pos == nullptr || uv == nullptr || col == nullptr || g_wvp == nullptr) {
        return false;
    }

    // ImDrawVert: float pos[2], float uv[2], uint32 col (RGBA bytes).
    static_assert(sizeof(ImDrawVert) == 20 && sizeof(DrawClip::Vertex) == 20 &&
                      offsetof(ImDrawVert, uv) == offsetof(DrawClip::Vertex, u) &&
                      offsetof(ImDrawVert, col) == offsetof(DrawClip::Vertex, color),
                  "ImDrawVert layout");
    static_assert(sizeof(ImDrawIdx) == 2, "16-bit indices");
    SceGxmVertexAttribute attrs[3];
    memset(attrs, 0, sizeof(attrs));
    attrs[0].offset = offsetof(ImDrawVert, pos);
    attrs[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attrs[0].componentCount = 2;
    attrs[0].regIndex = sceGxmProgramParameterGetResourceIndex(pos);
    attrs[1].offset = offsetof(ImDrawVert, uv);
    attrs[1].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attrs[1].componentCount = 2;
    attrs[1].regIndex = sceGxmProgramParameterGetResourceIndex(uv);
    attrs[2].offset = offsetof(ImDrawVert, col);
    attrs[2].format = SCE_GXM_ATTRIBUTE_FORMAT_U8N;
    attrs[2].componentCount = 4;
    attrs[2].regIndex = sceGxmProgramParameterGetResourceIndex(col);
    SceGxmVertexStream stream;
    stream.stride = sizeof(ImDrawVert);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    if (sceGxmShaderPatcherCreateVertexProgram(patcher, g_vertexId, attrs, 3, &stream, 1, &g_vertex) < 0) {
        return false;
    }

    SceGxmBlendInfo blend;
    memset(&blend, 0, sizeof(blend));
    blend.colorFunc = SCE_GXM_BLEND_FUNC_ADD;
    blend.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    blend.colorSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    blend.colorDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    blend.alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorMask = SCE_GXM_COLOR_MASK_ALL;
    // Multisample mode must match the one vita2d_init_advanced picked (NONE).
    return sceGxmShaderPatcherCreateFragmentProgram(patcher, g_fragmentId,
                                                    SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                    SCE_GXM_MULTISAMPLE_NONE, &blend,
                                                    vertexProgram(), &g_fragment) >= 0;
}

// Draws the lists [first, last) out of one vertex and one index buffer.
// Clipping happens on the way in (DrawClip.h), so consecutive commands with
// the same texture become one draw call.
bool drawLists(SceGxmContext *ctx, const ImDrawData *data, int first, int last, size_t vertices, size_t indices) {
    if (vertices == 0 || indices == 0) return true;
    if (vertices > 0xFFFF) return false;   // one list past what its 16-bit indices reach
    DrawClip::Output out;
    out.vertexCount = vertices;
    out.vertexRoom = std::min<size_t>(vertices + CUT_VERTICES, 0xFFFF);
    out.indexCount = 0;
    out.indexRoom = indices + 3 * CUT_VERTICES;
    out.vertices = static_cast<DrawClip::Vertex *>(
        vita2d_pool_memalign(out.vertexRoom * sizeof(DrawClip::Vertex), sizeof(DrawClip::Vertex)));
    out.indices = static_cast<uint16_t *>(vita2d_pool_memalign(out.indexRoom * sizeof(uint16_t), sizeof(void *)));
    if (out.vertices == nullptr || out.indices == nullptr) return false;
    sceGxmSetVertexStream(ctx, 0, out.vertices);

    vita2d_texture *texture = nullptr;
    size_t start = 0;
    auto submit = [&] {
        if (out.indexCount == start) return;
        sceGxmSetFragmentTexture(ctx, 0, &texture->gxm_tex);
        sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, out.indices + start,
                   out.indexCount - start);
        g_stats.draws++;
        start = out.indexCount;
    };

    bool complete = true;
    const ImVec2 off = data->DisplayPos;
    size_t base = 0;
    for (int n = first; n < last; n++) {
        const ImDrawList *list = data->CmdLists[n];
        const size_t count = static_cast<size_t>(list->VtxBuffer.Size);
        memcpy(out.vertices + base, list->VtxBuffer.Data, count * sizeof(ImDrawVert));
        for (int i = 0; i < list->CmdBuffer.Size; i++) {
            const ImDrawCmd &cmd = list->CmdBuffer[i];
            if (cmd.UserCallback != nullptr) {
                submit();
                cmd.UserCallback(list, &cmd);
                continue;
            }
            // Whole pixels, as the stencil clip had them.
            DrawClip::Rect clip = {
                floorf(std::max(cmd.ClipRect.x - off.x, 0.0f)),
                floorf(std::max(cmd.ClipRect.y - off.y, 0.0f)),
                floorf(std::min(cmd.ClipRect.z - off.x, static_cast<float>(SCREEN_W)) + 0.5f),
                floorf(std::min(cmd.ClipRect.w - off.y, static_cast<float>(SCREEN_H)) + 0.5f),
            };
            if (clip.x1 <= clip.x0 || clip.y1 <= clip.y0 || cmd.ElemCount == 0 || cmd.TextureId == nullptr) {
                continue;
            }
            auto *next = static_cast<vita2d_texture *>(cmd.TextureId);
            if (next != texture) {
                submit();
                texture = next;
            }
            complete &= DrawClip::append(
                reinterpret_cast<const DrawClip::Vertex *>(list->VtxBuffer.Data) + cmd.VtxOffset,
                list->IdxBuffer.Data + cmd.IdxOffset, cmd.ElemCount, clip,
                static_cast<uint16_t>(base + cmd.VtxOffset), &out);
        }
        base += count;
    }
    submit();
    g_stats.vertices += out.vertexCount;
    return complete;
}

}  // namespace

void init() {
    vita2d_init_advanced(POOL_SIZE);
    vita2d_set_clear_color(RGBA8(0, 0, 0, 0xFF));
    if (!createPrograms()) {
        CSPOT_LOG(error, "render: ImGui shader setup failed");
    }
    orthographic(g_ortho, 0.0f, SCREEN_W, SCREEN_H, 0.0f);
    initSlots();
}

void upload_fonts() {
    ImGuiIO &io = ImGui::GetIO();
    unsigned char *pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsAlpha8(&pixels, &w, &h);
    free_texture(g_font);
    // One byte per texel, read as white with that alpha: a quarter of the RGBA
    // atlas, for the memory and for the GPU's texture cache.
    g_font = create(pixels, w, h, SCE_GXM_TEXTURE_FORMAT_U8_R111, 1);
    if (g_font == nullptr) {
        CSPOT_LOG(error, "render: no memory for the %dx%d font atlas", w, h);
    }
    io.Fonts->TexID = tex_id(g_font);
    // The GPU copy is all ImGui needs from here on; drop the CPU one.
    io.Fonts->ClearTexData();
}

void begin_frame() {
    // The pool is single-buffered: the previous frame must be off the GPU
    // before its vertices are overwritten.
    vita2d_wait_rendering_done();
    for (Texture *tex : g_retired) destroy(tex);
    g_retired.clear();
    vita2d_pool_reset();
    vita2d_start_drawing();
    vita2d_clear_screen();
}

void draw(ImDrawData *data) {
    if (data == nullptr || g_vertex == nullptr || g_fragment == nullptr) {
        return;
    }
    SceGxmContext *ctx = vita2d_get_context();
    // Every draw below shares the programs and the projection.
    sceGxmSetVertexProgram(ctx, g_vertex);
    sceGxmSetFragmentProgram(ctx, g_fragment);
    void *uniforms = nullptr;
    sceGxmReserveVertexDefaultUniformBuffer(ctx, &uniforms);
    sceGxmSetUniformDataF(uniforms, g_wvp, 0, 16, g_ortho);

    g_stats.frames++;
    g_stats.draws = g_stats.vertices = 0;
    bool complete = true;
    for (int first = 0; first < data->CmdListsCount;) {
        // As many lists as 16-bit indices reach share one buffer.
        size_t vertices = 0, indices = 0;
        int last = first;
        for (; last < data->CmdListsCount; last++) {
            const ImDrawList *list = data->CmdLists[last];
            size_t more = static_cast<size_t>(list->VtxBuffer.Size);
            if (last > first && vertices + more + CUT_VERTICES > 0xFFFF) break;
            vertices += more;
            indices += static_cast<size_t>(list->IdxBuffer.Size);
        }
        complete &= drawLists(ctx, data, first, last, vertices, indices);
        first = last;
    }
    if (!complete && !g_poolWarned) {
        CSPOT_LOG(error, "render: frame pool exhausted, dropping triangles");
        g_poolWarned = true;
    }
}

void end_frame(bool dialog) {
    vita2d_end_drawing();
    if (dialog) {
        vita2d_common_dialog_update();
    }
    vita2d_swap_buffers();
}

vita2d_texture *texture_from_rgba(const uint8_t *rgba, int w, int h) {
    // Bytes R, G, B, A in memory, as decoded.
    return create(rgba, w, h, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, 4);
}

void free_texture(vita2d_texture *tex) {
    // A frame in flight may still sample it: begin_frame waits for the GPU, so
    // it goes there.
    if (tex != nullptr) g_retired.push_back(static_cast<Texture *>(tex));
}

const Stats &stats() { return g_stats; }

}  // namespace Render
