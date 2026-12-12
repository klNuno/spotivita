#include "SystemGlyphs.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
#include "Render.h"
#include <Logger.h>
#include <bitset>

namespace SystemGlyphs {
namespace {
constexpr int cell = 26;
constexpr int columns = 20;
constexpr int slots = columns * 20;
int region = -1;
unsigned cursor = 0;
std::vector<ImWchar> pending;
std::array<FT_Face, 3> faces{};
std::array<bool, 3> opened{};
std::bitset<65536> missing;
FT_Library library = nullptr;
int firstIndex[3] = {};

// VitaSDK FreeType can read PVF outlines but exposes no usable Unicode
// charmap on these firmware files. Read their OpenType format 4 mapping.
class UnicodeMap {
    std::vector<FT_Byte> bytes;
    unsigned start = 0;
    unsigned word(unsigned at) const {
        return at + 1 < bytes.size() ? (bytes[at] << 8) | bytes[at + 1] : 0;
    }

 public:
    void load(FT_Face face) {
        constexpr auto tag = FT_MAKE_TAG('c', 'm', 'a', 'p');
        FT_ULong length = 0;
        if (FT_Load_Sfnt_Table(face, tag, 0, nullptr, &length) || length > 256 * 1024) return;
        bytes.resize(length);
        if (FT_Load_Sfnt_Table(face, tag, 0, bytes.data(), &length)) return;
        for (unsigned i = 4; i + 8 <= length && i < 4 + 8 * word(2); i += 8) {
            if (word(i) != 3 || word(i + 2) != 1) continue;
            unsigned offset = (word(i + 4) << 16) | word(i + 6);
            if (offset < length && word(offset) == 4) start = offset;
        }
    }

    FT_UInt lookup(unsigned code) const {
        if (!start) return 0;
        unsigned span = word(start + 6);
        unsigned lo = 0, hi = span / 2;
        while (lo < hi) {
            unsigned mid = lo + (hi - lo) / 2;
            if (word(start + 14 + 2 * mid) < code) lo = mid + 1;
            else hi = mid;
        }
        unsigned begin = start + 16 + span + 2 * lo;
        if (lo == span / 2 || code < word(begin)) return 0;
        unsigned range = begin + 2 * span;
        unsigned glyph = word(range) ? word(range + word(range) + 2 * (code - word(begin))) : code;
        return glyph ? (glyph + word(begin + span)) & 0xffff : 0;
    }
};
std::array<UnicodeMap, 3> unicode;

// PVF files on sa0 are OpenType. FreeType streams them from the firmware.
// The Japanese face covers kana and kanji. Try the Chinese face for other Han.
FT_GlyphSlot raster(ImWchar code) {
    static const char *files[] = {"sa0:data/font/pvf/jpn0.pvf", "sa0:data/font/pvf/cn0.pvf",
                                  "sa0:data/font/pvf/kr0.pvf"};
    bool hangul = (code >= 0xac00 && code <= 0xd7af) || (code >= 0x3130 && code <= 0x318f);
    if (!library && FT_Init_FreeType(&library)) return nullptr;
    for (int i = hangul ? 2 : 0; i < (hangul ? 3 : 2); ++i) {
        if (!opened[i]) {
            opened[i] = true;
            int err = FT_New_Face(library, files[i], 0, &faces[i]);
            if (!err) unicode[i].load(faces[i]);
            if (!err) err = FT_Set_Pixel_Sizes(faces[i], 0, 22);
            if (err) {
                CSPOT_LOG(info, "System font %d unavailable (%d)", i, err);
                if (faces[i]) FT_Done_Face(faces[i]);
                faces[i] = nullptr;
            }
        }
        FT_Face face = faces[i];
        if (!face) continue;
        FT_UInt glyph = FT_Get_Char_Index(face, code);
        if (!glyph) glyph = unicode[i].lookup(code);
        if (!glyph || FT_Load_Glyph(face, glyph, FT_LOAD_RENDER | FT_LOAD_NO_BITMAP)) continue;
        const auto &bitmap = face->glyph->bitmap;
        if (bitmap.width <= cell - 2 && bitmap.rows <= cell - 2 && bitmap.pixel_mode == FT_PIXEL_MODE_GRAY)
            return face->glyph;
    }
    return nullptr;
}
}  // namespace

void reserve() {
    auto *atlas = ImGui::GetIO().Fonts;
    atlas->TexDesiredWidth = 1024;
    region = atlas->AddCustomRectRegular(cell * columns, cell * (slots / columns));
}

void request(unsigned int c) {
    if (!((c >= 0x3000 && c <= 0x318f) || (c >= 0x3400 && c <= 0x9fff) ||
          (c >= 0xac00 && c <= 0xd7af) || (c >= 0xff01 && c <= 0xffef))) return;
    if (!missing[c] && pending.size() < slots && std::find(pending.begin(), pending.end(), c) == pending.end())
        pending.push_back(static_cast<ImWchar>(c));
}

void update() {
    if (pending.empty()) return;
    auto *atlas = ImGui::GetIO().Fonts;
    auto *rect = atlas->GetCustomRectByIndex(region);
    auto *tex = static_cast<vita2d_texture *>(atlas->TexID);
    if (!tex || !rect->IsPacked()) return;
    auto *pixels = static_cast<uint8_t *>(vita2d_texture_get_datap(tex));
    const unsigned stride = vita2d_texture_get_stride(tex);
    const int count = std::min<int>(pending.size(), 32);
    // Mutate pixels and glyph indices only between frames, never in a draw list.
    vita2d_wait_rendering_done();
    for (int n = 0; n < count; ++n) {
        ImWchar c = pending[n];
        auto *glyph = raster(c);
        if (!glyph) {
            missing.set(c);
            continue;
        }
        int slot = cursor++ % slots;
        int x = rect->X + cell * (slot % columns);
        int y = rect->Y + cell * (slot / columns);
        const auto &bm = glyph->bitmap;
        for (int row = 0; row < cell; ++row) {
            uint8_t *dst = pixels + (y + row) * stride + x * 4;
            memset(dst, 0, cell * 4);
            if (row == 0 || row > static_cast<int>(bm.rows)) continue;
            for (unsigned col = 0; col < bm.width; ++col) {
                auto *px = dst + (col + 1) * 4;
                px[0] = px[1] = px[2] = 255;
                px[3] = bm.buffer[(row - 1) * bm.pitch + col];
            }
        }
        // Regular, small and bold share the same pixels at their own scale.
        for (int i = 0; i < 3; ++i) {
            ImFont *f = atlas->Fonts[i];
            if (f->Glyphs.back().Codepoint == '\t') f->Glyphs.pop_back();
            if (!firstIndex[i]) firstIndex[i] = f->Glyphs.Size;
            const float scale = f->FontSize / 26.0f;
            ImFontGlyph g{};
            g.Codepoint = c;
            g.Visible = true;
            g.AdvanceX = 23.0f * scale;
            g.X0 = (22 - static_cast<int>(bm.width)) * scale * 0.5f;
            g.X1 = g.X0 + bm.width * scale;
            g.Y0 = (21 - glyph->bitmap_top) * scale;
            g.Y1 = g.Y0 + bm.rows * scale;
            g.U0 = (x + 1) * atlas->TexUvScale.x;
            g.U1 = (x + 1 + bm.width) * atlas->TexUvScale.x;
            g.V0 = (y + 1) * atlas->TexUvScale.y;
            g.V1 = (y + 1 + bm.rows) * atlas->TexUvScale.y;
            int index = firstIndex[i] + slot;
            if (index == f->Glyphs.Size) f->Glyphs.push_back(g);
            else f->Glyphs[index] = g;
        }
    }
    for (int i = 0; i < 3; ++i) {
        ImFont *font = atlas->Fonts[i];
        font->IndexLookup.resize(0);
        font->IndexAdvanceX.resize(0);
        font->BuildLookupTable();
    }
    pending.erase(pending.begin(), pending.begin() + count);
}

void shutdown() {
    for (auto face : faces) if (face) FT_Done_Face(face);
    if (library) FT_Done_FreeType(library);
}
}  // namespace SystemGlyphs
