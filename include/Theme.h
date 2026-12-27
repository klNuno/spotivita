#pragma once

#include <imgui_vita2d/imgui.h>
#include "Widgets.h"

namespace Theme {
void init();
bool aero();
void select(bool enabled);
void backdrop(bool player);
void glass(ImVec2 a, ImVec2 b);
void record(ImVec2 center, float radius, const Art &cover, int positionMs);
void bubble(ImVec2 center, float radius, bool active);
void shutdown();
}  // namespace Theme
