#pragma once

#include <imgui_vita2d/imgui.h>
#include <string>

// ImGui helper functions
ImFont* AddDefaultFont(float pixel_size);
// A text font with the Roboto fallback merged in (Greek, Cyrillic).
// fallbackPath: for the scripts the first one lacks, or null.
ImFont* AddTextFont(const char *path, const char *fallbackPath, float pixel_size);
// Gives a font the characters it lacks, as another one of the atlas draws them.
void BorrowGlyphs(ImFont *font, const ImFont &from);
void AlignForWidth(float width, float alignment = 0.5f);
void TextCentered(const std::string& text);

// Logger. Written from every thread (cspot, net, GUI), read by the GUI thread.
// The on-screen copy keeps the last LOG_KEEP_BYTES; the file keeps everything.
void init_logger();
void flush_logger();
// Copies the log into *out if it changed since *version; returns true if so.
bool log_snapshot(std::string *out, unsigned *version);
// Last `bytes` of the in-memory log (debug server).
std::string log_tail(size_t bytes);

// JSON string literal (quotes included) for the debug server's state dumps.
std::string json_quote(const std::string &s);
