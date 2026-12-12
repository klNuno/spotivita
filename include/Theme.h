#pragma once

#include <imgui_vita2d/imgui.h>

namespace Theme {
void init();
bool aero();
void select(bool enabled);
void backdrop(bool player);
void record(ImVec2 center, float radius);
bool bubble(const char *id, bool active);
void shutdown();
}  // namespace Theme
