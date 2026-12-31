#include "PlaybackScreen.h"

#include <algorithm>
#include <string>
#include "Font.h"
#include "Frames.h"
#include "Gui.h"
#include "PlayerParts.h"
#include "Theme.h"
#include "Widgets.h"

// The Aero layout: tabs on black glass above, the player on black glass below,
// and between them the record in its jewel case beside a white page. The large
// player keeps both bars: only the case grows, over the page.

namespace {
using namespace Parts;   // NOLINT(build/namespaces)

constexpr float DOCK_Y = 495;
constexpr ImU32 LIT = Theme::GLASS_LIT, SOFT = Theme::GLASS_GREY;

// Two triangles and a bar, on whichever side they point.
void skipSign(ImVec2 c, float way, ImU32 color) {
    auto *dl = ImGui::GetWindowDrawList();
    for (float x : {-13.0f, 1.0f}) {
        ImVec2 a(c.x + way * x, c.y - 10), b(c.x + way * (x + 14), c.y), d(c.x + way * x, c.y + 10);
        dl->AddTriangleFilled(a, way > 0 ? b : d, way > 0 ? d : b, color);
    }
    const float bar = c.x + way * 16.5f;
    dl->AddRectFilled({bar - 1.5f, c.y - 10}, {bar + 1.5f, c.y + 10}, color);
}
}  // namespace

void PlaybackScreen::drawAero(const PlayerModel::Snapshot &snap) {
    if (running(snap)) Frames::within(Frames::ANIMATION_MS);
    const float moved = viewIn.at(), open = expanded ? moved : 1 - moved;
    const float scale = COVER_PANE / Theme::CASE_SIDE + (1 - COVER_PANE / Theme::CASE_SIDE) * open;
    const ImVec2 at(28.7f + 19.3f * open, 82.5f - 1.5f * open);
    // Under the bars, so that its reflection stops at the dock.
    Theme::jewelCase(at, scale, coverArt(snap, open > 0 ? &Cover::large : &Cover::pane), pageTint(snap),
                     snap.positionMs);
    Theme::sheet({372, 70}, {944, 426}, 1 - open);
    Theme::topBar();
    Theme::dock();

    const bool links = !idle(snap) && !snap.uri.empty() && snap.uri == nowLinks.uri;
    const float side = Theme::CASE_SIDE * scale;
    const ImVec2 cover(at.x + Theme::CASE_LEFT * scale + side / 2, at.y + Theme::CASE_TOP * scale + side / 2);
    const bool album = links && target("##cover", cover, side, side);
    swipeSong({cover.x - side / 2, cover.y - side / 2}, {cover.x + side / 2, cover.y + side / 2}, snap);

    float x = 16;
    auto tabTo = [&](const char *name, float width, bool active) {
        const bool hit = target(name, {x + width / 2, 30}, width, 60, LIT);
        const bool held = ImGui::IsItemActive();
        if (active || held) Theme::topTab({x, 0}, {x + width, 54}, active ? 1.0f : 0.6f);
        ImFont *font = active ? gui->font_bold : gui->font;
        label(font, gui->font->FontSize, {x + width / 2, 27}, active ? COL_WHITE : IM_COL32(222, 232, 239, 255), name);
        x += width;
        return hit;
    };
    if (tabTo("Now playing", 148, expanded)) expanded = !expanded;
    auto page = [&](const char *name, float width, Tab next) {
        const bool on = !expanded && (tab == next || (next == Tab::SETTINGS && inSettings(tab)) ||
                                      (tab == Tab::SAVED && next == Tab::LIBRARY));
        if (!tabTo(name, width, on)) return;
        // From the large player, a tab only shows its page.
        if (!expanded || tab != next) navigate(next);
        expanded = false;
    };
    page("Library", 116, Tab::LIBRARY);
    page("Search", 110, Tab::SEARCH);
    page("Queue", 106, Tab::QUEUE);
    page("Lyrics", 104, Tab::LYRICS);
    page("Settings", 122, Tab::SETTINGS);
    if (newerOut) ImGui::GetWindowDrawList()->AddCircleFilled({x - 9, 17}, 4, COL_LEAF, 16);
    drawTimer({900, 27}, LIT, COL_WHITE);

    drawDock(snap);
    if (expanded) drawAeroSong(snap, open);
    const std::string note = notice(snap);
    if (!note.empty()) drawAeroNote(note, expanded ? ImVec2(540, 352) : ImVec2(28, 330), expanded ? 396 : 316);
    if (remoteMode) {
        if (expanded) drawRemoteBar({540, 296}, 396);
        else drawRemoteBar({28, 388}, 316);
    }
    if (album) {
        expanded = false;
        goNowAlbum();
    }
}

// The song in full, beside its case.
void PlaybackScreen::drawAeroSong(const PlayerModel::Snapshot &snap, float open) {
    const bool nothing = idle(snap);
    const bool links = !nothing && !snap.uri.empty() && snap.uri == nowLinks.uri;
    const std::string title = nothing ? "Nothing playing" : snap.name;
    const std::string artist = nothing ? "Choose a playlist" : snap.artist;
    label(gui->font_bold, 38, {540, 156}, fade(COL_TEXT, open), fitText(gui->font_bold, title, 350), false);
    label(gui->font, 28, {540, 200}, fade(COL_GREENV, open), fitText(gui->font, artist, 360), false);
    label(gui->log_font, 22, {540, 236}, fade(COL_GREY, open), fitText(gui->log_font, snap.album, 350), false);
    const bool album = links && (target("##title", {738, 156}, 396, 46) || target("##albumname", {738, 236}, 396, 32));
    const bool credits = links && target("##artist", {738, 199}, 396, 40);
    if (!remoteMode && open == 1) {
        auto action = [&](float x, const char *name, Tab next) {
            ImGui::SetCursorPos({x, 284});
            if (!pillButton(name, {150, 48}, COL_CARD, COL_TEXT)) return;
            expanded = false;
            showExtra(next);
        };
        action(540, "Queue##large", Tab::QUEUE);
        action(702, "Lyrics##large", Tab::LYRICS);
    }
    if (album || credits) expanded = false;
    if (album) goNowAlbum();
    if (credits) goNowArtist();
}

// The information bar of the period.
void PlaybackScreen::drawAeroNote(const std::string &note, ImVec2 at, float width) {
    ImFont *font = gui->log_font;
    const ImVec2 size = font->CalcTextSizeA(font->FontSize, FLT_MAX, width - 24, note.c_str());
    const ImVec2 end(at.x + width, at.y + size.y + 14);
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilledMultiColor(at, end, IM_COL32(255, 253, 232, 255), IM_COL32(255, 253, 232, 255),
                                IM_COL32(255, 243, 188, 255), IM_COL32(255, 243, 188, 255));
    dl->AddRect(at, end, IM_COL32(196, 168, 84, 255), 2);
    dl->AddText(font, font->FontSize, {at.x + 12, at.y + 7}, IM_COL32(74, 54, 6, 255), note.c_str(), nullptr,
                width - 24);
}

void PlaybackScreen::drawDock(const PlayerModel::Snapshot &snap) {
    // Play first: it stands over the seek bar.
    const ImVec2 play(480, DOCK_Y);
    if (target("##play", play, 92, 92, LIT)) press(Control::PLAY, snap);
    const bool playHeld = ImGui::IsItemActive();
    focusPlay();

    bool held = false;
    const float x0 = 20, x1 = 940;
    const int ms = scrub(snap, x0 + 8, x1 - x0 - 16, 442, 40, &held);
    const float fraction = snap.durationMs ? std::clamp(static_cast<float>(ms) / snap.durationMs, 0.0f, 1.0f) : 0;
    Theme::seekBar(x0, x1, 440, x0 + 8 + (x1 - x0 - 16) * fraction, held);

    Theme::pill({330, 470}, {630, 520});
    auto control = [&](const char *id, float dx, Control what, bool on, auto sign) {
        const ImVec2 p(play.x + dx, DOCK_Y);
        const bool hit = target(id, p, 52, 56, LIT);
        const ImU32 idleColor = dx > 100 || dx < -100 ? SOFT : COL_WHITE;
        const bool off = remoteMode && (what == Control::SHUFFLE || what == Control::REPEAT);
        sign(p, off ? IM_COL32(96, 112, 122, 255) : on || ImGui::IsItemActive() ? LIT : idleColor);
        if (hit) press(what, snap);
    };
    auto icon = [this](const char *name) {
        return [this, name](ImVec2 p, ImU32 color) { label(gui->small_icon_font, 23, p, color, name); };
    };
    control("##shuffle", -124, Control::SHUFFLE, !remoteMode && shuffleOn, icon(ICON_FA_RANDOM));
    control("##prev", -76, Control::PREVIOUS, false, [](ImVec2 p, ImU32 color) { skipSign(p, -1, color); });
    control("##next", 76, Control::NEXT, false, [](ImVec2 p, ImU32 color) { skipSign(p, 1, color); });
    control("##repeat", 124, Control::REPEAT, !remoteMode && repeatMode, icon(ICON_FA_REDO));
    if (repeatMode == 2 && !remoteMode) label(gui->font_bold, 18, {play.x + 139, DOCK_Y - 11}, LIT, "1");
    Theme::playOrb(play, playHeld);
    playSign(play, 18, snap.paused, COL_WHITE);
    if (waiting(snap)) waitArc(play, 49, LIT);

    const bool nothing = idle(snap);
    const std::string title = nothing ? "Nothing playing" : snap.name;
    const std::string artist = nothing ? (gui->cspot_started ? "Choose a playlist" : "Connecting to Spotify...")
                                       : (snap.artist.empty() ? snap.album : snap.artist);
    if (target("##mini", {140, 501}, 248, 76, LIT)) expanded = !expanded;
    swipeSong({16, 463}, {264, 539}, snap);
    // The font at this size: fitText measures at the font's own.
    ImFont *bold = gui->font_bold;
    const float size = 27;
    label(bold, size, {22, 484}, COL_WHITE, fitText(bold, title, 240 * bold->FontSize / size), false);
    label(gui->log_font, gui->log_font->FontSize, {22, 511}, SOFT, fitText(gui->log_font, artist, 240), false);
    if (!remoteMode) {
        const ImVec2 heart(294, DOCK_Y);
        if (target("##save", heart, 52, 60, LIT)) pressHeart(snap);
        label(gui->small_icon_font, 24, heart, likes.has(snap.uri) ? LIT : SOFT, ICON_FA_HEART);
    }

    const std::string total = " / " + fmtTime(snap.durationMs), now = fmtTime(ms);
    ImFont *font = gui->font;
    const float wide = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, total.c_str()).x;
    const float nowWide = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, now.c_str()).x;
    label(font, font->FontSize, {938 - wide, DOCK_Y}, SOFT, total, false);
    label(font, font->FontSize, {938 - wide - nowWide, DOCK_Y}, COL_WHITE, now, false);
}
