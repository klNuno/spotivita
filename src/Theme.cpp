#include "Theme.h"
#include <cstdio>
#include <cstring>
#include "Utils.h"
#include "Widgets.h"

namespace Theme {
namespace {
constexpr char path[] = "ux0:data/cspot/aero";
vita2d_texture *wallpaper = nullptr;
bool enabled = false;

void apply(bool useGlass) {
    if (useGlass && !wallpaper) {
        int w, h;
        LoadTextureFromFile("app0:aero.jpg", &wallpaper, &w, &h);
    }
    enabled = useGlass && wallpaper;
    COL_GREENV = enabled ? IM_COL32(97, 247, 255, 255) : IM_COL32(30, 215, 96, 255);
    COL_GREY = enabled ? IM_COL32(198, 226, 255, 255) : IM_COL32(179, 179, 179, 255);
    COL_CARD = enabled ? IM_COL32(25, 72, 131, 224) : IM_COL32(40, 40, 40, 255);
    COL_ROW_HI = enabled ? IM_COL32(46, 132, 192, 180) : COL_CARD;
    COL_TRACK = enabled ? IM_COL32(108, 155, 209, 195) : IM_COL32(83, 83, 83, 255);
    auto &style = ImGui::GetStyle();
    style.FrameRounding = enabled ? 20.0f : 4.0f;
    for (auto role : {ImGuiCol_Button, ImGuiCol_ButtonHovered, ImGuiCol_FrameBg,
                      ImGuiCol_FrameBgActive, ImGuiCol_Header, ImGuiCol_ScrollbarGrab}) {
        style.Colors[role] = ImGui::ColorConvertU32ToFloat4(COL_CARD);
    }
    for (auto role : {ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_CheckMark, ImGuiCol_NavHighlight}) {
        style.Colors[role] = ImGui::ColorConvertU32ToFloat4(COL_GREENV);
    }
    style.Colors[ImGuiCol_TextDisabled] = ImGui::ColorConvertU32ToFloat4(COL_GREY);
}

void glass(ImDrawList *dl, ImVec2 a, ImVec2 b) {
    dl->AddRectFilled(a, b, IM_COL32(3, 15, 54, 181), 25);
    dl->AddRect(a, b, IM_COL32(190, 239, 255, 122), 25);
    dl->AddLine(ImVec2(a.x + 25, a.y + 1), ImVec2(b.x - 25, a.y + 1), IM_COL32(255, 255, 255, 88));
}
}  // namespace

bool aero() { return enabled; }

void init() {
    FILE *file = fopen(path, "rb");
    apply(file != nullptr);
    if (file) fclose(file);
}

void select(bool useGlass) {
    if (useGlass == enabled) return;
    apply(useGlass);
    if (!enabled) {
        remove(path);
    } else if (FILE *file = fopen(path, "wb")) {
        fclose(file);
    }
}

void backdrop(bool player) {
    if (!enabled) {
        // The last frame mentioning the old texture has already been submitted.
        if (wallpaper) {
            Render::free_texture(wallpaper);
            wallpaper = nullptr;
        }
        return;
    }
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddImage(Render::tex_id(wallpaper), {0, 0}, {960, 544});
    if (player) {
        glass(dl, {10, 8}, {443, 536});
        glass(dl, {452, 8}, {950, 454});
    } else {
        glass(dl, {16, 10}, {944, 534});
        dl->AddLine({480, 197}, {480, 473}, IM_COL32(190, 239, 255, 95));
    }
}

void record(ImVec2 center, float radius) {
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddCircleFilled({center.x, center.y + 4}, radius, IM_COL32(4, 14, 53, 185), 64);
    dl->AddCircleFilled(center, radius, IM_COL32(17, 81, 170, 212), 64);
    dl->AddCircle(center, radius - 1, IM_COL32(182, 255, 255, 245), 64, 2);
    for (int i = 0; i < 9; ++i) {
        dl->AddCircle(center, radius * (0.50f + i * 0.05f), IM_COL32(137, 245, 255, 52), 64, 1);
    }
    for (float a : {0.6f, 3.74f}) {
        dl->PathArcTo(center, radius - 6, a, a + 1.08f, 20);
        dl->PathLineTo(center);
        dl->PathFillConvex(IM_COL32(160, 247, 255, 50));
    }
    dl->AddCircleFilled(center, radius * 0.45f, IM_COL32(22, 201, 223, 255), 48);
    dl->AddCircle(center, radius * 0.45f, COL_GREENV, 48, 2);
    float r = radius * 0.24f;
    dl->AddTriangleFilled({center.x - r * 0.55f, center.y - r}, {center.x + r, center.y},
                          {center.x - r * 0.55f, center.y + r}, COL_WHITE);
    dl->PathArcTo(center, radius - 8, 3.8f, 5.55f, 32);
    dl->PathFillConvex(IM_COL32(255, 255, 255, 80));
}

bool bubble(const char *id, bool active) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 c(p.x + 31, p.y + 31);
    bool hit = ImGui::InvisibleButton(id, {62, 62});
    auto *dl = ImGui::GetWindowDrawList();
    const float r = ImGui::IsItemActive() ? 26 : 29;
    dl->AddCircleFilled({c.x, c.y + 2}, r + 1, IM_COL32(0, 13, 61, 190), 40);
    dl->AddCircleFilled(c, r, active ? IM_COL32(4, 179, 193, 252) : IM_COL32(28, 73, 176, 236), 40);
    dl->AddCircle(c, r, active || ImGui::IsItemFocused() ? COL_GREENV : IM_COL32(168, 216, 255, 255), 40, 2);
    ImVec2 size = ImGui::CalcTextSize(id, nullptr, true);
    dl->AddText({c.x - size.x / 2, c.y - size.y / 2}, COL_WHITE, id, strstr(id, "##"));
    dl->PathArcTo(c, r - 4, 3.8f, 5.55f, 20);
    dl->PathFillConvex(IM_COL32(255, 255, 255, 115));
    dl->PathArcTo(c, r - 4, 0.84f, 2.3f, 16);
    dl->PathStroke(IM_COL32(125, 255, 248, 166), false, 2);
    return hit;
}

void shutdown() { Render::free_texture(wallpaper); }
}  // namespace Theme
