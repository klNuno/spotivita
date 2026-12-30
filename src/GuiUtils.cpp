#include <psp2/io/stat.h>
#include <cstdio>
#include <string>
#include "GuiUtils.h"

ImFont* AddTextFont(const char *path, const char *fallbackPath, float pixel_size) {
    ImGuiIO &io = ImGui::GetIO();
    static const ImWchar ranges[] = {
        0x0020, 0x017F,  // Basic Latin + Latin-1 Supplement + Latin Extended-A
        0x2010, 0x2027,  // dashes, curly quotes, bullet, ellipsis
        0x2030, 0x203A,
        0x20AC, 0x20AC,  // euro
        0,
    };
    // Plus Jakarta Sans has no Greek or Cyrillic: Roboto fills them in, and
    // whatever Jakarta lacks in the ranges above. The first font wins a glyph.
    static const ImWchar fallback[] = {
        0x0370, 0x03FF,  // Greek
        0x0400, 0x04FF,  // Cyrillic
        0x2010, 0x2027,
        0x2030, 0x203A,
        0x20AC, 0x20AC,
        0,
    };
    // ImGui asserts on a missing file, which killed the app at boot when only
    // eboot.bin was copied over an install without the Roboto files.
    SceIoStat st;
    if (sceIoGetstat(path, &st) < 0) {
        print_to_menu("font missing: %s\n", path);
        return io.Fonts->AddFontDefault();
    }
    ImFont *font = io.Fonts->AddFontFromFileTTF(path, pixel_size, NULL, ranges);
    if (fallbackPath == nullptr) return font;
    if (sceIoGetstat(fallbackPath, &st) < 0) {
        print_to_menu("font missing: %s\n", fallbackPath);
        return font;
    }
    ImFontConfig merge;
    merge.MergeMode = true;
    io.Fonts->AddFontFromFileTTF(fallbackPath, pixel_size, &merge, fallback);
    return font;
}

void BorrowGlyphs(ImFont *font, const ImFont &from) {
    const float down = font->Ascent - from.Ascent;   // the same baseline
    for (const ImFontGlyph &g : from.Glyphs) {
        if (g.Codepoint == '\t' || font->FindGlyphNoFallback(static_cast<ImWchar>(g.Codepoint)) != nullptr) continue;
        ImFontGlyph own = g;
        own.Y0 += down;
        own.Y1 += down;
        font->Glyphs.push_back(own);
    }
    font->BuildLookupTable();
}

ImFont* AddDefaultFont(float pixel_size) {
    return AddTextFont("app0:PlusJakartaSans-Regular.ttf", "app0:Roboto-Regular.ttf", pixel_size);
}

void AlignForWidth(float width, float alignment) {
    const float room = ImGui::GetContentRegionAvail().x - width;
    if (room <= 0) return;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + alignment * room);
}

void TextCentered(const std::string& text) {
    float avail = ImGui::GetContentRegionAvail().x;
    float textWidth = ImGui::CalcTextSize(text.c_str()).x;
    // Long titles would start left of the pane and get clipped on both sides;
    // pin them to the left edge instead so at least the start is readable.
    float x = (avail - textWidth) * 0.5f;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (x > 0.0f ? x : 0.0f));
    // TextUnformatted, not Text: track/artist names come from Spotify and can
    // contain '%', which ImGui::Text would interpret as a printf format.
    ImGui::TextUnformatted(text.c_str());
}

std::string json_quote(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 0x20) {
            char b[8];
            snprintf(b, sizeof(b), "\\u%04x", c);
            out += b;
        } else {
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}
