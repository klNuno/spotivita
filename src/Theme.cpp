#include "Theme.h"
#include <cstdio>
#include <cmath>
#include "Frames.h"
#include "Utils.h"
#include "Widgets.h"

namespace Theme {
namespace {
constexpr char path[] = "ux0:data/cspot/aero";
vita2d_texture *wallpaper = nullptr;
vita2d_texture *material = nullptr;
bool enabled = false;

void apply(bool useGlass) {
    if (useGlass && !wallpaper) {
        int w, h;
        LoadTextureFromFile("app0:aero.jpg", &wallpaper, &w, &h);
    }
    if (useGlass && !material) {
        int w, h;
        LoadTextureFromFile("app0:glass.png", &material, &w, &h);
    }
    enabled = useGlass && wallpaper && material;
    COL_GREENV = enabled ? IM_COL32(185, 255, 74, 255) : IM_COL32(30, 215, 96, 255);
    COL_GREY = enabled ? IM_COL32(201, 237, 255, 255) : IM_COL32(179, 179, 179, 255);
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

// Atlas: a 320 px disc and three 96 px glass buttons in the last column.
void orb(ImVec2 c, float r, int tile, int opacity) {
    auto *dl = ImGui::GetWindowDrawList();
    const float y = tile * 96;
    dl->AddImage(Render::tex_id(material), {c.x - r, c.y - r}, {c.x + r, c.y + r},
                 {320.5f / 416, (y + 0.5f) / 320}, {415.5f / 416, (y + 95.5f) / 320},
                 IM_COL32(255, 255, 255, opacity));
}

void freeGlass() {
    Render::free_texture(material);
    Render::free_texture(wallpaper);
    material = nullptr;
    wallpaper = nullptr;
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

void glass(ImVec2 a, ImVec2 b) {
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled({a.x, a.y + 4}, {b.x, b.y + 4}, IM_COL32(3, 10, 52, 70), 28);
    dl->AddRectFilled(a, b, IM_COL32(1, 23, 79, 159), 28);
    dl->AddRect(a, b, IM_COL32(164, 234, 255, 174), 28, ImDrawCornerFlags_All, 1.5f);
    dl->AddRect({a.x + 2, a.y + 2}, {b.x - 2, b.y - 2}, IM_COL32(93, 197, 255, 97), 26);
    dl->AddLine({a.x + 28, a.y + 1}, {b.x - 28, a.y + 1}, IM_COL32(255, 255, 255, 182));
}

void backdrop(bool player) {
    if (!enabled) {
        // A switch made in Settings takes effect after the last draw is submitted.
        if (wallpaper || material) freeGlass();
        return;
    }
    auto *dl = ImGui::GetWindowDrawList();
    dl->PushClipRectFullScreen();
    dl->AddImage(Render::tex_id(wallpaper), {0, 0}, {960, 544});
    // A few suspended droplets, 12 px a second at the fastest.
    Frames::within(2 * Frames::ANIMATION_MS);
    const float t = static_cast<float>(ImGui::GetTime());
    for (int i = 0; i < 7; ++i) {
        float x = 26 + (i * 193) % 924 + 11 * sinf(t * 0.4f + i);
        float y = 580 - fmodf(123 * i + t * (6 + i), 624);
        orb({x, y}, 9 + (i * 7) % 18, 2, 180);
    }
    // Keep the waves in view beneath the controls without losing white type.
    ImU32 shade = IM_COL32(0, 15, 70, 139);
    dl->AddRectFilledMultiColor({0, 195}, {960, 375}, COL_CLEAR, COL_CLEAR, shade, shade);
    dl->AddRectFilledMultiColor({0, 375}, {960, 518}, shade, shade, COL_CLEAR, COL_CLEAR);
    dl->PopClipRect();
    if (!player) glass({28, 158}, {932, 502});
}

void record(ImVec2 center, float radius, ImTextureID cover, ImU32 coverColor, int positionMs) {
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddCircleFilled({center.x, center.y + 6}, radius + 1, IM_COL32(0, 8, 41, 136), 80);
    const float angle = (positionMs % 24000) * (6.2831853f / 24000);
    const float x = radius * cosf(angle), y = radius * sinf(angle);
    dl->AddImageQuad(Render::tex_id(material),
                     {center.x - x + y, center.y - y - x}, {center.x + x + y, center.y + y - x},
                     {center.x + x - y, center.y + y + x}, {center.x - x - y, center.y - y + x},
                     {0, 0}, {320.0f / 416, 0}, {320.0f / 416, 1}, {0, 1});
    float r = radius * 0.717f;
    if (cover) {
        dl->AddImageRounded(cover, {center.x - r, center.y - r}, {center.x + r, center.y + r},
                            {0, 0}, {1, 1}, coverColor, r);
        dl->AddCircle(center, r, IM_COL32(210, 253, 255, 200), 80, 2);
    }
}

void bubble(ImVec2 c, float r, bool active) {
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddCircleFilled({c.x, c.y + 3}, r, IM_COL32(0, 21, 88, 123), 48);
    if (active) dl->AddCircle(c, r + 1, IM_COL32(215, 255, 152, 165), 48, 3);
    orb(c, r, active ? 1 : 0, 255);
}

void shutdown() { freeGlass(); }
}  // namespace Theme
