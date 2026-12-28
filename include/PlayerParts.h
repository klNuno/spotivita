#pragma once

#include <imgui_vita2d/imgui.h>
#include <string>
#include "PlayerModel.h"
#include "Widgets.h"

// What the two player layouts (PlayerLayout.cpp and AeroLayout.cpp) share.
// Both use screen pixels in the fixed 960 x 544 root window. Only the page
// between the controls scrolls.
namespace Parts {
// A part of the screen that answers a touch, with a ring for the pad.
bool target(const char *id, ImVec2 center, float width, float height, ImU32 ring = COL_GREENV);
void label(ImFont *font, float size, ImVec2 p, ImU32 color, const std::string &text, bool center = true);

bool waiting(const PlayerModel::Snapshot &snap);
// A song playing moves the clock, and turns the Aero disc.
bool running(const PlayerModel::Snapshot &snap);
bool idle(const PlayerModel::Snapshot &snap);
// Why there is no sound, empty when all is well.
std::string notice(const PlayerModel::Snapshot &snap);

// Play or pause, `half` pixels from its middle to its edge.
void playSign(ImVec2 center, float half, bool paused, ImU32 color);
// The arc that turns around Play while a song is on its way.
void waitArc(ImVec2 center, float radius, ImU32 color);
const char *deviceIcon(const std::string &type);
}  // namespace Parts
