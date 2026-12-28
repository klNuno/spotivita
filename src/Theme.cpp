#include "Theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include "Frames.h"
#include "Utils.h"
#include "Widgets.h"

namespace Theme {
namespace {
vita2d_texture *sky = nullptr;
vita2d_texture *atlas = nullptr;
Look shown = Look::Oled;
Look wanted = Look::Oled;

// An empty file of this name is the choice made. None is OLED black.
std::string pathOf(Look look) { return std::string("ux0:data/cspot/") + key(look); }

struct Piece { float x, y, w, h; };
// As tools/aero/atlas.html places them, shadows included.
constexpr float ATLAS_W = 1024, ATLAS_H = 512;
constexpr Piece CASE{0, 0, 376, 360}, CASE_BODY{12, 8, 346, 327};
constexpr Piece DISC{376, 0, 304, 304}, PRINT{680, 0, 304, 304};
constexpr Piece ORB{376, 304, 108, 108}, ORB_DOWN{484, 304, 108, 108};
constexpr Piece PILL{599, 310, 258, 53}, ROUND{865, 305, 46, 46}, ROUND_DOWN{913, 305, 46, 46};
constexpr Piece KNOB{960, 304, 32, 34}, SHEET{595, 369, 66, 72};
constexpr Piece BUTTON{664, 368, 40, 44}, GROOVE{824, 370, 24, 13}, FILL{849, 371, 22, 10};
constexpr Piece TAB{872, 368, 124, 54}, GLOW{0, 360, 360, 104};
constexpr Piece TOP{1000, 304, 4, 66}, DOCK{1014, 304, 4, 112};

ImVec2 uv(float x, float y) { return {x / ATLAS_W, y / ATLAS_H}; }

void stamp(const Piece &s, ImVec2 a, ImVec2 b, ImU32 shade = COL_WHITE) {
    ImGui::GetWindowDrawList()->AddImage(Render::tex_id(atlas), a, b, uv(s.x, s.y), uv(s.x + s.w, s.y + s.h), shade);
}

// Keeps the edges of a piece and stretches what is between them.
void stretch(const Piece &s, float left, float top, float right, float bottom, ImVec2 a, ImVec2 b,
             ImU32 shade = COL_WHITE) {
    const float fromX[] = {s.x, s.x + left, s.x + s.w - right, s.x + s.w};
    const float fromY[] = {s.y, s.y + top, s.y + s.h - bottom, s.y + s.h};
    const float toX[] = {a.x, a.x + left, b.x - right, b.x}, toY[] = {a.y, a.y + top, b.y - bottom, b.y};
    for (int row = 0; row < 3; ++row) {
        if (toY[row + 1] <= toY[row]) continue;
        for (int column = 0; column < 3; ++column) {
            const Piece part{fromX[column], fromY[row], fromX[column + 1] - fromX[column], fromY[row + 1] - fromY[row]};
            stamp(part, {toX[column], toY[row]}, {toX[column + 1], toY[row + 1]}, shade);
        }
    }
}

// The lower `height` pixels of a picture, upside down under y and fading out.
void mirror(ImTextureID image, ImVec2 a, ImVec2 b, ImVec2 uvA, ImVec2 uvB, float floor, float height, ImU32 shade) {
    auto *dl = ImGui::GetWindowDrawList();
    const float gap = floor - b.y, shown = std::min(height - gap, b.y - a.y);
    if (shown <= 0) return;
    const float part = shown / (b.y - a.y);
    dl->AddImage(image, {a.x, floor + gap}, {b.x, floor + gap + shown}, {uvA.x, uvB.y},
                 {uvB.x, uvB.y + (uvA.y - uvB.y) * part}, fade(shade, 0.36f * (1 - gap / height)));
    ImDrawVert *corners = &dl->VtxBuffer[dl->VtxBuffer.Size - 4];
    for (int i : {2, 3}) corners[i].col = fade(shade, 0.36f * (1 - (gap + shown) / height));
}

void drop() {
    Render::free_texture(sky);
    Render::free_texture(atlas);
    sky = atlas = nullptr;
}

// The page colour of a cover is dark, for white text. The same colour at full
// strength.
ImU32 inkOf(ImU32 tint) {
    int part[] = {static_cast<int>(tint & 255), static_cast<int>(tint >> 8 & 255), static_cast<int>(tint >> 16 & 255)};
    const int most = std::max({part[0], part[1], part[2], 1});
    for (int &p : part) p = p * 225 / most;
    return IM_COL32(part[0], part[1], part[2], 255);
}

void apply(Look look) {
    int w, h;
    if (look == Look::Aero && !sky) LoadTextureFromFile("app0:sky.jpg", &sky, &w, &h);
    if (look == Look::Aero && !atlas) LoadTextureFromFile("app0:aero.png", &atlas, &w, &h);
    // Its pictures did not load: stay with the default.
    if (look == Look::Aero && !(sky && atlas)) look = Look::Oled;
    shown = look;
    if (look != Look::Aero) drop();

    auto grey = [](int level) { return IM_COL32(level, level, level, 255); };
    auto pick = [look](ImU32 oled, ImU32 light, ImU32 aero) {
        return look == Look::Aero ? aero : look == Look::Light ? light : oled;
    };
    COL_TEXT = pick(COL_WHITE, COL_DARK, IM_COL32(15, 44, 68, 255));
    COL_GREY = pick(grey(179), grey(94), IM_COL32(86, 112, 130, 255));
    COL_DIM = pick(grey(110), grey(150), IM_COL32(158, 175, 187, 255));
    COL_GREENV = pick(COL_LEAF, IM_COL32(17, 122, 55, 255), IM_COL32(11, 111, 179, 255));
    COL_ON = pick(COL_DARK, COL_WHITE, COL_WHITE);
    COL_PANEL = pick(COL_DARK, COL_WHITE, COL_WHITE);
    COL_GROUND = pick(grey(0), grey(228), grey(0));
    COL_CARD = pick(grey(40), grey(233), IM_COL32(222, 233, 240, 255));
    COL_ROW_HI = COL_CARD;
    COL_TILE = pick(IM_COL32(255, 255, 255, 23), IM_COL32(255, 255, 255, 120), COL_CARD);
    COL_ROUND = pick(IM_COL32(0, 0, 0, 105), IM_COL32(0, 0, 0, 24), COL_CLEAR);
    COL_VEIL = pick(IM_COL32(0, 0, 0, 170), IM_COL32(0, 0, 0, 90), IM_COL32(6, 28, 44, 130));
    COL_NOTE = pick(IM_COL32(255, 212, 127, 255), IM_COL32(150, 76, 0, 255), IM_COL32(255, 212, 127, 255));
    COL_TRACK = pick(grey(83), grey(190), IM_COL32(158, 183, 199, 255));
    COL_BLANK = pick(grey(40), grey(217), IM_COL32(214, 225, 233, 255));
    COL_SIGN = pick(grey(127), grey(135), IM_COL32(125, 150, 166, 255));

    auto &style = ImGui::GetStyle();
    auto set = [&style](std::initializer_list<ImGuiCol> roles, ImU32 color) {
        for (auto role : roles) style.Colors[role] = ImGui::ColorConvertU32ToFloat4(color);
    };
    set({ImGuiCol_WindowBg}, COL_GROUND);
    set({ImGuiCol_Text}, COL_TEXT);
    set({ImGuiCol_TextDisabled}, COL_GREY);
    set({ImGuiCol_Button, ImGuiCol_ButtonHovered, ImGuiCol_FrameBg, ImGuiCol_FrameBgActive}, COL_CARD);
    set({ImGuiCol_ButtonActive}, pick(grey(61), grey(208), IM_COL32(195, 211, 221, 255)));
    set({ImGuiCol_Header, ImGuiCol_HeaderActive}, pick(COL_CARD, grey(208), IM_COL32(196, 228, 246, 255)));
    set({ImGuiCol_HeaderHovered}, pick(grey(23), grey(217), IM_COL32(222, 241, 251, 255)));
    set({ImGuiCol_PopupBg}, pick(grey(23), COL_WHITE, IM_COL32(253, 254, 255, 255)));
    set({ImGuiCol_Border}, pick(IM_COL32(110, 110, 128, 128), grey(196), IM_COL32(127, 163, 184, 255)));
    set({ImGuiCol_ScrollbarGrab, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive},
        pick(COL_CARD, COL_TRACK, COL_TRACK));
    set({ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_CheckMark, ImGuiCol_NavHighlight}, COL_GREENV);
}
}  // namespace

const char *name(Look look) { return look == Look::Aero ? "Aero" : look == Look::Light ? "Light" : "OLED black"; }
const char *key(Look look) { return look == Look::Aero ? "aero" : look == Look::Light ? "light" : "oled"; }

Look look() { return shown; }

ImU32 wash(ImU32 tint) { return shown == Look::Light ? mixColors(inkOf(tint), COL_WHITE, 0.68f) : tint; }

void init() {
    wanted = Look::Oled;
    for (Look look : {Look::Light, Look::Aero}) {
        if (FILE *file = fopen(pathOf(look).c_str(), "rb")) {
            fclose(file);
            wanted = look;
        }
    }
    apply(wanted);
}

void select(Look look) {
    if (look == wanted) return;
    remove(pathOf(wanted).c_str());
    wanted = look;
    Frames::within(0);
    if (look == Look::Oled) return;
    if (FILE *file = fopen(pathOf(look).c_str(), "wb")) fclose(file);
}

bool settle() {
    if (wanted == shown) return false;
    apply(wanted);
    wanted = shown;
    return true;
}

void shutdown() { drop(); }

void backdrop() {
    if (!aero()) return;
    auto *dl = ImGui::GetWindowDrawList();
    dl->PushClipRectFullScreen();
    dl->AddImage(Render::tex_id(sky), {0, 0}, {960, 544});
    dl->PopClipRect();
}

void topBar() { stamp(TOP, {0, 0}, {960, 66}); }

void topTab(ImVec2 a, ImVec2 b, float light) {
    stretch(TAB, 1, 0, 1, 0, a, b, fade(COL_WHITE, light));
}

void dock() {
    stamp(DOCK, {0, 432}, {960, 544});
    stamp(GLOW, {300, 440}, {660, 544});
}

void sheet(ImVec2 a, ImVec2 b, float opacity) {
    if (opacity <= 0) return;
    stretch(SHEET, 25, 25, 25, 31, {a.x - 15, a.y - 15}, {b.x + 15, b.y + 21}, fade(COL_WHITE, opacity));
}

void button(ImVec2 a, ImVec2 b, bool primary, bool held) {
    Piece look = BUTTON;
    look.x += look.w * ((primary ? 2 : 0) + (held ? 1 : 0));
    // On whole pixels: the four looks touch each other in the atlas.
    stretch(look, 6, 4, 6, 4, {roundf(a.x), roundf(a.y)}, {roundf(b.x), roundf(b.y)});
}

void roundButton(ImVec2 c, bool held) {
    stamp(held ? ROUND_DOWN : ROUND, {c.x - 23, c.y - 23}, {c.x + 23, c.y + 23});
}

void rowLight(ImVec2 a, ImVec2 b, bool held) {
    auto *dl = ImGui::GetWindowDrawList();
    const ImU32 top = held ? IM_COL32(214, 236, 249, 255) : IM_COL32(244, 251, 255, 255);
    const ImU32 low = held ? IM_COL32(176, 218, 241, 255) : IM_COL32(207, 233, 248, 255);
    dl->AddRectFilledMultiColor({a.x + 1, a.y + 1}, {b.x - 1, b.y - 1}, top, top, low, low);
    dl->AddRect(a, b, IM_COL32(125, 190, 226, 255), 3);
}

void playOrb(ImVec2 c, bool held) {
    stamp(held ? ORB_DOWN : ORB, {c.x - 54, c.y - 54}, {c.x + 54, c.y + 54});
}

void balloon(ImDrawList *dl, ImVec2 a, ImVec2 b, float opacity) {
    const float middle = (a.y + b.y) / 2;
    dl->AddRectFilled({a.x - 1, a.y - 1}, {b.x + 1, b.y + 3}, fade(IM_COL32(8, 30, 44, 90), opacity), 6);
    dl->AddRectFilled(a, b, fade(IM_COL32(20, 30, 37, 245), opacity), 5);
    const ImU32 lit = fade(IM_COL32(255, 255, 255, 84), opacity), dim = fade(IM_COL32(255, 255, 255, 26), opacity);
    dl->AddRectFilledMultiColor({a.x + 1, a.y + 2}, {b.x - 1, middle}, lit, lit, dim, dim);
    dl->AddRect(a, b, fade(IM_COL32(206, 226, 238, 200), opacity), 5);
}

void pill(ImVec2 a, ImVec2 b) { stretch(PILL, 27, 0, 27, 0, {a.x - 1, a.y - 1}, {b.x + 1, b.y + 2}); }

void seekBar(float x0, float x1, float y, float at, bool held) {
    stretch(GROOVE, 8, 0, 8, 0, {x0, y - 6}, {x1, y + 7});
    if (at > x0 + 14) stretch(FILL, 7, 0, 7, 0, {x0 + 1, y - 5}, {at, y + 5});
    const float grow = held ? 4 : 0;
    stamp(KNOB, {at - 16 - grow, y - 16 - grow}, {at + 16 + grow, y + 18 + grow});
}

void jewelCase(ImVec2 at, float k, const Art &cover, ImU32 tint, int positionMs) {
    auto *dl = ImGui::GetWindowDrawList();
    const ImTextureID image = Render::tex_id(atlas);
    const float side = DISC.w * k, r = side / 2, floor = at.y + CASE_BODY.h * k + 1, height = 124 * k;
    const ImVec2 disc(at.x + 151 * k, at.y + 10 * k), c(disc.x + r, disc.y + r);
    const ImVec2 discEnd(disc.x + side, disc.y + side), end(at.x + CASE_BODY.w * k, at.y + CASE_BODY.h * k);
    const ImVec2 art(at.x + CASE_LEFT * k, at.y + CASE_TOP * k);
    const float artSide = CASE_SIDE * k;

    mirror(image, disc, discEnd, uv(DISC.x, DISC.y), uv(DISC.x + DISC.w, DISC.y + DISC.h), floor, height, COL_WHITE);
    mirror(image, at, end, uv(CASE_BODY.x, CASE_BODY.y), uv(CASE_BODY.x + CASE_BODY.w, CASE_BODY.y + CASE_BODY.h),
           floor, height, COL_WHITE);
    if (cover.image) {
        mirror(cover.image, art, {art.x + artSide, art.y + artSide}, {0, 0}, {1, 1}, floor, height, cover.shade);
    }

    stamp(DISC, disc, discEnd);
    const float angle = (positionMs % 12000) * (6.2831853f / 12000);
    const float x = r * cosf(angle), y = r * sinf(angle);
    dl->AddImageQuad(image, {c.x - x + y, c.y - y - x}, {c.x + x + y, c.y + y - x}, {c.x + x - y, c.y + y + x},
                     {c.x - x - y, c.y - y + x}, uv(PRINT.x, PRINT.y), uv(PRINT.x + PRINT.w, PRINT.y),
                     uv(PRINT.x + PRINT.w, PRINT.y + PRINT.h), uv(PRINT.x, PRINT.y + PRINT.h),
                     fade(cover.image ? inkOf(tint) : GLASS_GREY, 0.66f));
    drawArt(art, artSide, cover, nullptr, 0);
    stamp(CASE, {at.x - 12 * k, at.y - 8 * k}, {at.x + (CASE.w - 12) * k, at.y + (CASE.h - 8) * k});
}
}  // namespace Theme
