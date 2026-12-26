#pragma once

#include <imgui_vita2d/imgui.h>

namespace Theme {
void init();
bool aero();
void select(bool enabled);
void backdrop(bool player);
void glass(ImVec2 a, ImVec2 b);
void record(ImVec2 center, float radius, ImTextureID cover, ImU32 coverColor, int positionMs);
void bubble(ImVec2 center, float radius, bool active);
void shutdown();
}  // namespace Theme
