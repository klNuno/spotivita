#pragma once

#include <imgui_vita2d/imgui.h>
#include <string>
#include "Log.h"

// ImGui helper functions
ImFont* AddDefaultFont(float pixel_size);
// A text font with the Roboto fallback merged in (Greek, Cyrillic).
// fallbackPath: for the scripts the first one lacks, or null.
ImFont* AddTextFont(const char *path, const char *fallbackPath, float pixel_size);
// Gives a font the characters it lacks, as another one of the atlas draws them.
void BorrowGlyphs(ImFont *font, const ImFont &from);
void AlignForWidth(float width, float alignment = 0.5f);
void TextCentered(const std::string& text);

// JSON string literal (quotes included) for the debug server's state dumps.
std::string json_quote(const std::string &s);
