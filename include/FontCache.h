#pragma once

#include <imgui_vita2d/imgui.h>
#include <string>
#include <vector>

// The font atlas as the first launch drew it. Drawing it again from the fonts
// took most of the time the app needs to open.
namespace FontCache {

// The fonts, in the order they were added, ready for Render::upload_fonts.
// Empty when this installation has not saved them yet.
std::vector<ImFont *> load();

// The atlas just built, as a file. `glyphs`: the rectangle of SystemGlyphs.
std::string pack(int glyphs);
void save(const std::string &file);   // any thread

}  // namespace FontCache
