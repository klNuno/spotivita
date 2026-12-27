#include "FontCache.h"

#include <psp2/io/stat.h>
#include <imgui_vita2d/imgui_internal.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>
#include "CliFile.h"
#include "SystemGlyphs.h"
#include "Utils.h"

namespace FontCache {
namespace {

const char *PATH = "ux0:data/cspot/fonts.bin";
const uint32_t MAGIC = 0x31465653;   // "SVF1"

// Another build may want other fonts. Its program has another size: the file
// is compressed, so nearly any change shows there.
uint64_t build() {
    SceIoStat app;
    return sceIoGetstat("app0:eboot.bin", &app) < 0 ? 0 : static_cast<uint64_t>(app.st_size);
}

struct Head {
    uint32_t magic;
    uint32_t bytes;      // of the whole file
    uint64_t build;
    int width, height, fonts, rects, mouse, lines, glyphs;
    ImVec2 white;
    ImVec4 thin[IM_DRAWLIST_TEX_LINES_WIDTH_MAX + 1];
};

struct FontHead {
    float size, ascent, descent;
    uint32_t ellipsis;
    int glyphs;
};

struct Rect {
    uint16_t w, h, x, y;
};

class Writer {
 public:
    template <typename T> void put(const T &value) { put(&value, 1); }
    template <typename T> void put(const T *values, size_t count) {
        static_assert(std::is_trivially_copyable_v<T>);
        file.append(reinterpret_cast<const char *>(values), count * sizeof(T));
    }
    std::string file;
};

class Reader {
 public:
    explicit Reader(const std::string &file) : at_(file.data()), left_(file.size()) {}
    template <typename T> bool get(T *values, size_t count = 1) {
        static_assert(std::is_trivially_copyable_v<T>);
        if (count > left_ / sizeof(T)) return false;
        memcpy(static_cast<void *>(values), at_, count * sizeof(T));
        at_ += count * sizeof(T);
        left_ -= count * sizeof(T);
        return true;
    }
    size_t left() const { return left_; }

 private:
    const char *at_;
    size_t left_;
};

}  // namespace

std::string pack(int glyphs) {
    ImFontAtlas *atlas = ImGui::GetIO().Fonts;
    unsigned char *pixels = nullptr;
    Head head{};
    atlas->GetTexDataAsAlpha8(&pixels, &head.width, &head.height);
    head.magic = MAGIC;
    head.build = build();
    if (head.build == 0) return "";
    head.fonts = atlas->Fonts.Size;
    head.rects = atlas->CustomRects.Size;
    head.mouse = atlas->PackIdMouseCursors;
    head.lines = atlas->PackIdLines;
    head.glyphs = glyphs;
    head.white = atlas->TexUvWhitePixel;
    memcpy(head.thin, atlas->TexUvLines, sizeof(head.thin));
    Writer out;
    out.put(head);
    for (const auto &r : atlas->CustomRects) out.put(Rect{r.Width, r.Height, r.X, r.Y});
    for (const ImFont *font : atlas->Fonts) {
        // The tab BuildLookupTable adds comes last, and is made again.
        int count = font->Glyphs.Size;
        if (count > 0 && font->Glyphs.back().Codepoint == '\t') count--;
        out.put(FontHead{font->FontSize, font->Ascent, font->Descent, font->EllipsisChar, count});
        out.put(font->Glyphs.Data, count);
    }
    out.put(pixels, static_cast<size_t>(head.width) * head.height);
    head.bytes = static_cast<uint32_t>(out.file.size());
    memcpy(out.file.data(), &head, sizeof(head));
    return out.file;
}

void save(const std::string &file) {
    if (!file.empty()) CliFile().writeFile(PATH, file);
}

std::vector<ImFont *> load() {
    std::string file;
    if (!read_file(PATH, &file)) return {};
    Reader in(file);
    Head head;
    if (!in.get(&head) || head.magic != MAGIC || head.bytes != file.size() || head.build != build()) return {};
    std::vector<Rect> rects(head.rects);
    if (!in.get(rects.data(), rects.size())) return {};
    std::vector<ImFont *> fonts;
    ImFontAtlas *atlas = ImGui::GetIO().Fonts;
    bool ok = true;
    for (int i = 0; ok && i < head.fonts; i++) {
        FontHead saved;
        ok = in.get(&saved) && saved.glyphs > 0 && saved.glyphs < 0xFFFF;
        if (!ok) break;
        ImFont *font = IM_NEW(ImFont);
        font->FontSize = saved.size;
        font->Ascent = saved.ascent;
        font->Descent = saved.descent;
        font->EllipsisChar = static_cast<ImWchar>(saved.ellipsis);
        font->ContainerAtlas = atlas;
        font->Glyphs.resize(saved.glyphs);
        ok = in.get(font->Glyphs.Data, saved.glyphs);
        fonts.push_back(font);
    }
    const size_t area = static_cast<size_t>(head.width) * head.height;
    if (!ok || in.left() != area) {
        for (ImFont *font : fonts) IM_DELETE(font);
        return {};
    }
    atlas->TexPixelsAlpha8 = static_cast<unsigned char *>(IM_ALLOC(area));
    in.get(atlas->TexPixelsAlpha8, area);
    atlas->TexWidth = head.width;
    atlas->TexHeight = head.height;
    atlas->TexUvScale = ImVec2(1.0f / head.width, 1.0f / head.height);
    atlas->TexUvWhitePixel = head.white;
    memcpy(atlas->TexUvLines, head.thin, sizeof(head.thin));
    atlas->PackIdMouseCursors = head.mouse;
    atlas->PackIdLines = head.lines;
    for (const Rect &r : rects) {
        ImFontAtlasCustomRect rect;
        rect.Width = r.w;
        rect.Height = r.h;
        rect.X = r.x;
        rect.Y = r.y;
        atlas->CustomRects.push_back(rect);
    }
    for (ImFont *font : fonts) {
        atlas->Fonts.push_back(font);
        font->BuildLookupTable();
    }
    SystemGlyphs::reserved(head.glyphs);
    return fonts;
}

}  // namespace FontCache
