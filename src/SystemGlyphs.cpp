#include "SystemGlyphs.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
#include <utility>
#include "Frames.h"
#include "NetWorker.h"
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
std::bitset<65536> asked;      // waiting or being drawn
NetWorker worker;
bool started = false;
bool drawing = false;          // the worker has some: one batch at a time
FT_Library library = nullptr;
constexpr int ICONS = 3;       // the one font of the atlas without text
int firstIndex[8] = {};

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

// One character, drawn by the worker: the firmware's fonts are read from the
// console's memory, which took up to a third of a second of one frame.
struct Sign {
    ImWchar code = 0;
    bool found = false;
    int w = 0, h = 0, top = 0;
    std::vector<uint8_t> pixels;
};

Sign draw(ImWchar code) {
    Sign sign;
    sign.code = code;
    const FT_GlyphSlot glyph = raster(code);
    if (!glyph) return sign;
    const auto &bitmap = glyph->bitmap;
    sign.found = true;
    sign.w = static_cast<int>(bitmap.width);
    sign.h = static_cast<int>(bitmap.rows);
    sign.top = glyph->bitmap_top;
    sign.pixels.resize(static_cast<size_t>(sign.w) * sign.h);
    for (int row = 0; row < sign.h; ++row) {
        std::copy_n(bitmap.buffer + row * bitmap.pitch, sign.w, sign.pixels.data() + row * sign.w);
    }
    return sign;
}

// Puts a glyph in the font's own tables. ImFont::BuildLookupTable makes them
// again from all its glyphs, three times over for one character.
void enter(ImFont *font, int *first, int slot, const ImFontGlyph &glyph) {
    if (*first == 0) {
        *first = font->Glyphs.Size;
        // The fallback glyph is a pointer into this array, which must not move.
        font->Glyphs.reserve(*first + slots);
        font->FallbackGlyph = font->FindGlyphNoFallback(font->FallbackChar);
    }
    const int index = *first + slot;
    if (index < font->Glyphs.Size) {
        const unsigned old = font->Glyphs[index].Codepoint;
        font->IndexLookup[old] = static_cast<ImWchar>(-1);
        font->IndexAdvanceX[old] = font->FallbackAdvanceX;
        font->Glyphs[index] = glyph;
    } else {
        font->Glyphs.push_back(glyph);
    }
    const int code = glyph.Codepoint, known = font->IndexLookup.Size;
    font->GrowIndex(code + 1);
    for (int i = known; i < font->IndexAdvanceX.Size; ++i) font->IndexAdvanceX[i] = font->FallbackAdvanceX;
    font->IndexLookup[code] = static_cast<ImWchar>(index);
    font->IndexAdvanceX[code] = glyph.AdvanceX;
    font->Used4kPagesMap[code / 4096 / 8] |= 1 << (code / 4096 % 8);
}

// Between frames only: a draw list holds what this changes.
void place(const std::vector<Sign> &signs) {
    auto *atlas = ImGui::GetIO().Fonts;
    auto *rect = atlas->GetCustomRectByIndex(region);
    auto *tex = static_cast<vita2d_texture *>(atlas->TexID);
    if (!tex || !rect->IsPacked()) return;
    auto *pixels = static_cast<uint8_t *>(vita2d_texture_get_datap(tex));
    const unsigned stride = vita2d_texture_get_stride(tex);
    vita2d_wait_rendering_done();
    for (const Sign &sign : signs) {
        asked.reset(sign.code);
        if (!sign.found) {
            missing.set(sign.code);
            continue;
        }
        const int slot = cursor++ % slots;
        const int x = rect->X + cell * (slot % columns);
        const int y = rect->Y + cell * (slot / columns);
        for (int row = 0; row < cell; ++row) {
            uint8_t *dst = pixels + (y + row) * stride + x;
            memset(dst, 0, cell);
            if (row == 0 || row > sign.h) continue;
            memcpy(dst + 1, sign.pixels.data() + (row - 1) * sign.w, sign.w);
        }
        // Every text font shares the same pixels at its own scale.
        for (int i = 0; i < std::min<int>(atlas->Fonts.Size, 8); ++i) {
            if (i == ICONS) continue;
            ImFont *font = atlas->Fonts[i];
            const float scale = font->FontSize / 26.0f;
            ImFontGlyph g{};
            g.Codepoint = sign.code;
            g.Visible = true;
            g.AdvanceX = 23.0f * scale;
            g.X0 = (22 - sign.w) * scale * 0.5f;
            g.X1 = g.X0 + sign.w * scale;
            g.Y0 = (21 - sign.top) * scale;
            g.Y1 = g.Y0 + sign.h * scale;
            g.U0 = (x + 1) * atlas->TexUvScale.x;
            g.U1 = (x + 1 + sign.w) * atlas->TexUvScale.x;
            g.V0 = (y + 1) * atlas->TexUvScale.y;
            g.V1 = (y + 1 + sign.h) * atlas->TexUvScale.y;
            enter(font, &firstIndex[i], slot, g);
        }
    }
}
}  // namespace

int reserve() {
    auto *atlas = ImGui::GetIO().Fonts;
    atlas->TexDesiredWidth = 1024;
    region = atlas->AddCustomRectRegular(cell * columns, cell * (slots / columns));
    return region;
}

void reserved(int rect) { region = rect; }

bool request(unsigned int c) {
    if (!((c >= 0x3000 && c <= 0x318f) || (c >= 0x3400 && c <= 0x9fff) ||
          (c >= 0xac00 && c <= 0xd7af) || (c >= 0xff01 && c <= 0xffef))) return false;
    if (missing[c]) return false;
    if (asked[c] || pending.size() >= slots) return true;
    asked.set(c);
    pending.push_back(static_cast<ImWchar>(c));
    Frames::within(0);
    return true;
}

bool update() {
    if (!pending.empty() && !drawing) {
        if (!started) worker.start("glyphs");
        started = drawing = true;
        const size_t count = std::min<size_t>(pending.size(), 16);
        std::vector<ImWchar> codes(pending.begin(), pending.begin() + count);
        pending.erase(pending.begin(), pending.begin() + count);
        worker.post([codes = std::move(codes)] {
            std::vector<Sign> signs;
            for (ImWchar code : codes) signs.push_back(draw(code));
            worker.deliver([signs = std::move(signs)] {
                drawing = false;
                place(signs);
            });
        });
    }
    return started && worker.drainResults();
}

void shutdown() {
    if (drawing) return;   // the worker still reads the fonts
    for (auto face : faces) if (face) FT_Done_Face(face);
    if (library) FT_Done_FreeType(library);
}
}  // namespace SystemGlyphs
