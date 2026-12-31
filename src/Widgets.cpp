#include "Widgets.h"
#include "Font.h"
#include "Frames.h"
#include "Theme.h"
#include "SystemGlyphs.h"
#include <imgui_vita2d/imgui_internal.h>
#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <string>

// Drops what the font cannot draw (emoji, joiners) instead of showing
// '?' boxes, and the spaces left around them. A name made only of such
// characters stays "?".
std::string displayable(ImFont *font, const std::string &text) {
    const char *start = text.c_str(), *end = start + text.size();
    auto next = [&](const char *p, unsigned int *c) {
        *c = static_cast<unsigned char>(*p);
        return *c < 0x80 ? 1 : ImTextCharFromUtf8(c, p, end);
    };
    auto drawn = [font](unsigned int c) {
        return c < 0x80 || (c <= 0xFFFF && font->FindGlyphNoFallback(static_cast<ImWchar>(c)) != nullptr);
    };
    // Nearly every name passes whole: look before copying anything.
    const char *p = start;
    unsigned int c = 0;
    while (p < end) {
        int len = next(p, &c);
        if (len <= 0 || !drawn(c)) break;
        p += len;
    }
    if (p >= end) return text;

    std::string out;
    bool dropped = false, coming = false;
    for (p = start; p < end;) {
        int len = next(p, &c);
        if (len <= 0) break;
        const bool keep = drawn(c);
        if (keep && !(c == ' ' && (out.empty() || out.back() == ' '))) out.append(p, len);
        if (!keep) coming |= SystemGlyphs::request(c);
        dropped |= !keep;
        p += len;
    }
    if (!dropped) return text;
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.empty()) return coming ? " " : "?";
    return out;
}

// Cuts text to maxW pixels with a trailing "...", on UTF-8 boundaries.
std::string fitText(ImFont *font, const std::string &raw, float maxW) {
    std::string text = displayable(font, raw);
    // One pass over the advances, which is what CalcTextSizeA adds up at the
    // font's own size.
    const float dots = 3.0f * font->GetCharAdvance('.');
    const char *start = text.c_str(), *end = start + text.size();
    const char *cut = start;   // the last place that leaves room for the dots
    float width = 0.0f;
    for (const char *p = start; p < end;) {
        unsigned int c = static_cast<unsigned char>(*p);
        int len = c < 0x80 ? 1 : ImTextCharFromUtf8(&c, p, end);
        if (len <= 0) break;
        p += len;
        if (c != '\r' && c != '\n') width += font->GetCharAdvance(static_cast<ImWchar>(c));
        if (width > maxW) {
            while (cut > start && cut[-1] == ' ') cut--;
            return std::string(start, cut) + "...";
        }
        if (width + dots <= maxW) cut = p;
    }
    return text;
}

namespace {
// ImGui's own button, for its layout, label and pad handling, over the glossy
// one of Aero.
bool glossyButton(const char *label, ImVec2 size, bool primary, ImU32 fg) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImGuiID id = ImGui::GetID(label);
    if (size.x <= 0) {
        size.x = ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2 + 16;
    }
    if (ImGui::IsRectVisible(size)) {
        const bool held = ImGui::GetCurrentContext()->ActiveId == id;
        Theme::button(p, {p.x + size.x, p.y + size.y}, primary, held);
    }
    for (auto role : {ImGuiCol_Button, ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive}) {
        ImGui::PushStyleColor(role, COL_CLEAR);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, fg);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    const bool hit = ImGui::Button(label, size);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    return hit;
}
}  // namespace

// Flat icon button with explicit glyph/background colors.
bool iconButton(const char* label, ImVec2 size, ImU32 fg, ImU32 bg) {
    if (Theme::aero() && bg != COL_CLEAR) return glossyButton(label, size, bg == COL_GREENV, fg);
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg);
    ImGui::PushStyleColor(ImGuiCol_Text, fg);
    bool r = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return r;
}

Art iconArt(const char *icon, ImU32 bg, ImU32 fg) {
    Art art;
    art.icon = icon;
    art.bg = bg;
    art.fg = fg;
    return art;
}

namespace {
// A picture from the memory card is there within a frame or two: no spinner.
const int SPINNER_AFTER_MS = 200;
// Past that the link is down. The spinner would keep the console busy for
// nothing; the picture still shows if it comes.
const int SPINNER_UNTIL_MS = 25000;

// ImGui 1.79 rounds a corner with three edges, which shows on a large disc.
void imageDisc(ImDrawList *dl, ImTextureID image, ImVec2 p, float side, ImU32 shade) {
    const float r = side * 0.5f;
    dl->PushTextureID(image);
    const int first = dl->VtxBuffer.Size;
    dl->PathArcTo({p.x + r, p.y + r}, r, 0.0f, 2.0f * IM_PI, 48);
    dl->PathFillConvex(shade);
    ImGui::ShadeVertsLinearUV(dl, first, dl->VtxBuffer.Size, p, {p.x + side, p.y + side}, {0, 0}, {1, 1}, true);
    dl->PopTextureID();
}

// Drawn, not written: a glyph of the atlas is 24 px high, a cover up to 378.
void drawSign(ImDrawList *dl, ImVec2 c, float side, Blank blank, ImU32 color) {
    const float u = side / 24.0f;
    auto at = [&](float x, float y) { return ImVec2(c.x + (x - 12.0f) * u, c.y + (y - 12.0f) * u); };
    switch (blank) {
        case Blank::SONG:
            dl->AddRectFilled(at(7, 3), at(21, 5.6f), color);
            dl->AddRectFilled(at(7, 3), at(9, 18.5f), color);
            dl->AddRectFilled(at(19, 3), at(21, 18.5f), color);
            for (float x : {6.0f, 18.0f}) dl->AddCircle(at(x, 18.5f), 2.1f * u, color, 24, 1.9f * u);
            break;
        case Blank::ALBUM:
            dl->AddCircle(c, 9.5f * u, color, 48, 2.0f * u);
            dl->AddCircle(c, 2.6f * u, color, 24, 2.0f * u);
            break;
        case Blank::ARTIST:
            dl->AddCircle(at(12, 7.6f), 3.9f * u, color, 32, 2.0f * u);
            dl->PathArcTo(at(12, 21), 7.4f * u, IM_PI, 2.0f * IM_PI, 24);
            dl->PathStroke(color, true, 2.0f * u);
            break;
    }
}

void drawSpinner(ImDrawList *dl, ImVec2 c, float r, ImU32 color) {
    Frames::within(Frames::ANIMATION_MS);
    const float turn = static_cast<float>(ImGui::GetTime()) * 6.0f;
    dl->PathArcTo(c, r, turn, turn + 4.2f, 28);
    dl->PathStroke(color, false, std::max(2.0f, r * 0.22f));
}
}  // namespace

void drawArt(ImVec2 p, float side, const Art &art, ImFont *iconFont, float rounding) {
    auto *dl = ImGui::GetWindowDrawList();
    const ImVec2 end(p.x + side, p.y + side), c(p.x + side * 0.5f, p.y + side * 0.5f);
    const bool disc = art.blank == Blank::ARTIST || rounding >= side * 0.5f;
    if (art.image != nullptr) {
        if (art.shade != COL_WHITE) {   // fading in
            if (art.under != nullptr) dl->AddImageRounded(art.under, p, end, {0, 0}, {1, 1}, COL_WHITE, rounding);
            else if (!disc) dl->AddRectFilled(p, end, COL_BLANK, rounding);
        }
        if (disc) imageDisc(dl, art.image, p, side, art.shade);
        else dl->AddImageRounded(art.image, p, end, {0, 0}, {1, 1}, art.shade, rounding);
        return;
    }
    if (art.icon != nullptr) {
        if (art.bg == COL_LIKED) {
            dl->AddRectFilledMultiColor(p, end, IM_COL32(61, 10, 232, 255), art.bg,
                                        IM_COL32(173, 206, 214, 255), art.bg);
        } else {
            dl->AddRectFilled(p, end, art.bg, rounding);
        }
        if (iconFont == nullptr) return;
        const float size = std::min(iconFont->FontSize, side * 0.52f);
        const ImVec2 box = iconFont->CalcTextSizeA(size, FLT_MAX, 0.0f, art.icon);
        dl->AddText(iconFont, size, {c.x - box.x * 0.5f, c.y - box.y * 0.5f}, art.fg, art.icon);
        return;
    }
    if (disc) dl->AddCircleFilled(c, side * 0.5f, COL_BLANK, 48);
    else dl->AddRectFilled(p, end, COL_BLANK, rounding);
    if (art.waitedMs < 0 || art.waitedMs > SPINNER_UNTIL_MS) {
        drawSign(dl, c, std::max(side * 0.36f, 22.0f), art.blank, COL_SIGN);
    } else if (art.waitedMs < SPINNER_AFTER_MS) {
        Frames::within(SPINNER_AFTER_MS - art.waitedMs);
    } else {
        drawSpinner(dl, c, std::min(std::max(side * 0.1f, 9.0f), 22.0f), COL_SIGN);
    }
}

bool listRow(const char *id, const std::string &title, const std::string &subtitle,
             float width, ImU32 fg, ImFont *subFont, const Art *art, ImFont *artFont,
             const std::string &right) {
    const float h = (subtitle.empty() && art == nullptr) ? 50.0f : LIST_ROW_H;
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, ImVec2(width, h));
    if (!ImGui::IsItemVisible()) return clicked;
    bool held = ImGui::IsItemActive();
    bool focused = ImGui::IsItemFocused();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (held || focused) {
        if (Theme::aero()) Theme::rowLight(p, ImVec2(p.x + width, p.y + h), held);
        else dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), COL_ROW_HI, 6.0f);
    }
    float tx = p.x + 8.0f;
    if (art != nullptr) {
        const float side = 48.0f;
        const ImVec2 a(p.x + 6.0f, p.y + (h - side) * 0.5f);
        drawArt(a, side, *art, artFont);
        tx = a.x + side + 12.0f;
    }
    float maxW = p.x + width - 8.0f - tx;
    if (!right.empty()) {
        float rw = subFont->CalcTextSizeA(subFont->FontSize, FLT_MAX, 0.0f, right.c_str()).x;
        dl->AddText(subFont, subFont->FontSize,
                    ImVec2(p.x + width - 10.0f - rw, p.y + (h - subFont->FontSize) * 0.5f),
                    COL_GREY, right.c_str());
        maxW -= rw + 14.0f;
    }
    ImFont *font = ImGui::GetFont();
    float ty = subtitle.empty() ? p.y + (h - font->FontSize) * 0.5f : p.y + 6.0f;
    dl->AddText(font, font->FontSize, ImVec2(tx, ty), fg, fitText(font, title, maxW).c_str());
    if (!subtitle.empty()) {
        dl->AddText(subFont, subFont->FontSize, ImVec2(tx, p.y + 8.0f + font->FontSize),
                    COL_GREY, fitText(subFont, subtitle, maxW).c_str());
    }
    return clicked;
}

bool pillButton(const char *label, ImVec2 size, ImU32 bg, ImU32 fg) {
    if (Theme::aero()) return glossyButton(label, size, bg == COL_GREENV, fg);
    // This ImGui version draws large rounded corners with just three edges.
    // Keep Button's layout, label and gamepad handling over two smooth caps.
    if (size.x > size.y) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::IsRectVisible(size)) {
            auto *dl = ImGui::GetWindowDrawList();
            float r = size.y / 2;
            dl->PathArcTo({p.x + size.x - r, p.y + r}, r, -IM_PI / 2, IM_PI / 2, 20);
            dl->PathArcTo({p.x + r, p.y + r}, r, IM_PI / 2, 3 * IM_PI / 2, 20);
            dl->PathFillConvex(bg);
        }
        bg = COL_CLEAR;
    }
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg);
    ImGui::PushStyleColor(ImGuiCol_Text, fg);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, size.y * 0.5f);
    bool r = ImGui::Button(label, size);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    return r;
}

bool retryButton(const char *label) {
    const bool aero = Theme::aero();
    return pillButton(label, {160, 44}, aero ? COL_GREENV : COL_TEXT, aero ? COL_ON : COL_PANEL);
}

bool wideButton(const char *label, float width) {
    if (Theme::aero()) return glossyButton(label, {width, 46}, false, COL_TEXT);
    return ImGui::Button(label, {width, 48});
}

bool backButton(ImFont *icons) {
    ImGui::PushFont(icons);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 22);
    const char *label = ICON_FA_ARROW_LEFT "##back";
    if (Theme::aero()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        Theme::roundButton({p.x + 22, p.y + 22}, ImGui::GetCurrentContext()->ActiveId == ImGui::GetID(label));
    }
    const bool hit = iconButton(label, {44, 44}, Theme::aero() ? COL_WHITE : COL_TEXT, COL_ROUND);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    return hit;
}

ImU32 fade(ImU32 color, float alpha) {
    const float a = static_cast<float>(color >> IM_COL32_A_SHIFT) * alpha + 0.5f;
    return (color & ~IM_COL32_A_MASK) | static_cast<ImU32>(a) << IM_COL32_A_SHIFT;
}

ImU32 mixColors(ImU32 from, ImU32 to, float t) {
    ImU32 out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const float a = static_cast<float>((from >> shift) & 0xFF), b = static_cast<float>((to >> shift) & 0xFF);
        out |= static_cast<ImU32>(a + (b - a) * t + 0.5f) << shift;
    }
    return out;
}

void enter(ImDrawList *dl, int first, float t, float rise) {
    if (t >= 1.0f) return;
    for (int i = first; i < dl->VtxBuffer.Size; i++) {
        ImDrawVert &v = dl->VtxBuffer[i];
        v.pos.y += (1.0f - t) * rise;
        v.col = fade(v.col, t);
    }
}

int padStep(ImGuiDir less, ImGuiDir more) {
    const auto *ctx = ImGui::GetCurrentContext();
    if (!ImGui::IsItemFocused() || !ctx->NavMoveRequest) return 0;
    if (ctx->NavMoveDir != less && ctx->NavMoveDir != more) return 0;
    const int step = ctx->NavMoveDir == less ? -1 : 1;
    ImGui::NavMoveRequestCancel();
    Frames::within(0);
    return step;
}

std::string fmtTime(int ms) {
    if (ms < 0) ms = 0;
    int s = ms / 1000;
    int m = s / 60;
    s %= 60;
    char b[16];
    snprintf(b, sizeof(b), "%d:%02d", m, s);
    return std::string(b);
}

// Spinning arc + label, drawn inline.
void Spinner(const char* label) {
    Frames::within(Frames::ANIMATION_MS);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float r = 9.0f;
    float cx = p.x + r, cy = p.y + r + 4.0f;
    float t = static_cast<float>(ImGui::GetTime());
    float a0 = t * 6.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PathClear();
    dl->PathArcTo(ImVec2(cx, cy), r, a0, a0 + 4.2f, 24);
    dl->PathStroke(COL_GREENV, false, 2.5f);
    ImGui::Dummy(ImVec2(r * 2.0f + 6.0f, r * 2.0f + 4.0f));
    if (label && *label) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, COL_GREY);
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();
    }
}

void greyText(const std::string &text) {
    ImGui::PushStyleColor(ImGuiCol_Text, COL_GREY);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

bool chipButton(const char *label, bool on, float height) {
    ImFont *font = ImGui::GetFont();
    const char *end = strstr(label, "##");
    if (end == nullptr) end = label + strlen(label);
    float w = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, label, end).x + 32.0f;
    return pillButton(label, ImVec2(w, height), on ? COL_GREENV : COL_CARD, on ? COL_ON : COL_TEXT);
}
