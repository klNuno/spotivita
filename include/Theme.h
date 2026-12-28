#pragma once

#include <imgui_vita2d/imgui.h>
#include "Widgets.h"

// OLED black by default, and the same in the light. Aero: a media player of
// 2007, with black glass above and below a daylight sky. Its pictures are
// common_data/sky.jpg and aero.png, made by tools/aero.
namespace Theme {
enum class Look { Oled, Light, Aero };
constexpr int LOOKS = 3;
const char *name(Look look);
const char *key(Look look);   // of its file and of the debug server
void init();
Look look();
inline bool aero() { return look() == Look::Aero; }
// Takes effect at the next frame: the one being drawn keeps its colours.
void select(Look look);
// The colour of a cover behind the text of a page.
ImU32 wash(ImU32 tint);
// Between frames. True when the theme has just changed.
bool settle();
void backdrop();
void shutdown();

// The pieces of Aero, on the window being drawn.
void topBar();
void topTab(ImVec2 a, ImVec2 b, float light);
void dock();
void sheet(ImVec2 a, ImVec2 b, float opacity = 1.0f);
void button(ImVec2 a, ImVec2 b, bool primary, bool held);
void roundButton(ImVec2 center, bool held);
void rowLight(ImVec2 a, ImVec2 b, bool held);
void playOrb(ImVec2 center, bool held);
// Dark glass under a short message.
void balloon(ImDrawList *dl, ImVec2 a, ImVec2 b, float opacity);
void pill(ImVec2 a, ImVec2 b);
void seekBar(float x0, float x1, float y, float at, bool held);
// The cover in its jewel case, the disc half out of it and turning with the
// song, and both mirrored in the floor. A scale of 1 is 346 x 327.
void jewelCase(ImVec2 at, float scale, const Art &cover, ImU32 tint, int positionMs);
// Where the cover sits in the case, and its side at a scale of 1.
constexpr float CASE_LEFT = 28, CASE_TOP = 8;
constexpr float CASE_SIDE = 311;

// Text on the black glass.
constexpr ImU32 GLASS_GREY = IM_COL32(176, 196, 208, 255);
constexpr ImU32 GLASS_LIT = IM_COL32(127, 224, 255, 255);
}  // namespace Theme
