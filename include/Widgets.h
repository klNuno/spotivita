#pragma once

#include <imgui_vita2d/imgui.h>
#include "Frames.h"
#include <string>

const ImU32 COL_WHITE  = IM_COL32(255, 255, 255, 255);
const ImU32 COL_CLEAR  = IM_COL32(0, 0, 0, 0);
const ImU32 COL_DARK   = IM_COL32(18, 18, 18, 255);
const ImU32 COL_LEAF   = IM_COL32(30, 215, 96, 255);    // Spotify's green
const ImU32 COL_LIKED  = IM_COL32(80, 56, 200, 255);    // Liked Songs art

// Each theme sets these (Theme.cpp).
inline ImU32 COL_TEXT, COL_GREY, COL_DIM;   // on a page: text, secondary text, a song that cannot play
inline ImU32 COL_GREENV, COL_ON;            // the accent, and text on it
inline ImU32 COL_CARD, COL_ROW_HI;          // a button, the row under the finger
inline ImU32 COL_TRACK;                     // of a scroll bar or a seek bar
inline ImU32 COL_BLANK, COL_SIGN;           // no picture, and its note or disc
inline ImU32 COL_PANEL, COL_GROUND;         // a page, and what is behind them
inline ImU32 COL_TILE, COL_ROUND;           // a tile on a page, the disc behind the arrow back
inline ImU32 COL_NOTE;                      // what went wrong with a song
inline ImU32 COL_VEIL;                      // over the screen, behind a menu

// Height of a list row with a subtitle or art.
const float LIST_ROW_H = 60.0f;

// Drops what the font cannot draw (emoji, joiners) instead of showing
// '?' boxes. A name made only of such characters stays "?".
std::string displayable(ImFont *font, const std::string &text);
// Cuts text to maxW pixels with a trailing "...", on UTF-8 boundaries.
std::string fitText(ImFont *font, const std::string &raw, float maxW);

// Flat icon button with explicit glyph/background colors.
bool iconButton(const char *label, ImVec2 size, ImU32 fg, ImU32 bg);
bool pillButton(const char *label, ImVec2 size, ImU32 bg, ImU32 fg);
// "Try again", under what went wrong. label: with its ImGui id.
bool retryButton(const char *label);
// A button of the settings list, the whole width of the page.
bool wideButton(const char *label, float width);
// The arrow that leaves a page.
bool backButton(ImFont *icons);
// Filter chip: green when on, sized to its text.
bool chipButton(const char *label, bool on, float height);

// What Spotify shows for a picture that does not exist: a grey tile with a
// note for a song or a playlist, a disc for an album, a person for an artist.
enum class Blank { SONG, ALBUM, ARTIST };

// Square art, a disc for an artist. The picture when there is one, a spinner
// while it is on its way, the blank of what it pictures once none will come.
// An icon on a colour instead for the rows that never have a picture.
struct Art {
    ImTextureID image = nullptr;
    ImTextureID under = nullptr;  // the picture it takes the place of
    int waitedMs = -1;            // since the picture was asked for, -1: settled
    Blank blank = Blank::SONG;
    const char *icon = nullptr;   // glyph of the small icon font, on bg
    ImU32 bg = 0;
    ImU32 fg = 0;
    ImU32 shade = COL_WHITE;      // of the picture, to fade it in
};
Art iconArt(const char *icon, ImU32 bg, ImU32 fg);
void drawArt(ImVec2 p, float side, const Art &art, ImFont *iconFont = nullptr, float rounding = 4.0f);

// Full-width list row: optional art, title, optional grey subtitle, optional
// grey text at the right end (a duration), highlight while pressed. Long text
// ends in "...". Rows outside the view only take their space.
bool listRow(const char *id, const std::string &title, const std::string &subtitle,
             float width, ImU32 fg, ImFont *subFont, const Art *art = nullptr,
             ImFont *artFont = nullptr, const std::string &right = std::string());

ImU32 fade(ImU32 color, float alpha);
ImU32 mixColors(ImU32 from, ImU32 to, float t);

// A colour that slides to its next value instead of jumping.
class FadingColor {
 public:
    ImU32 at(ImU32 want) {
        if (want != to_) {
            from_ = to_ ? mixColors(from_, to_, move_.at()) : want;
            to_ = want;
            move_.start();
        }
        return mixColors(from_, to_, move_.at());
    }

 private:
    ImU32 from_ = 0, to_ = 0;
    Frames::Transition move_{260};
};

// Shows what was drawn in dl since vertex `first` at the moment t (0 to 1) of
// its entrance: see-through at first, and up to `rise` pixels too low.
void enter(ImDrawList *dl, int first, float t, float rise);

// A press of the D-pad that the item just drawn keeps for itself, when it has
// the focus: -1, 1, or 0 for none.
int padStep(ImGuiDir less, ImGuiDir more);

std::string fmtTime(int ms);
// Spinning arc + label, drawn inline.
void Spinner(const char *label);
void greyText(const std::string &text);
