#include "PlaybackScreen.h"

#include <psp2/kernel/processmgr.h>
#include <imgui_vita2d/imgui_internal.h>
#include <algorithm>
#include <cfloat>
#include <cstdlib>
#include <string>
#include <vector>
#include "Font.h"
#include "Frames.h"
#include "Gui.h"
#include "Input.h"
#include "PlayerParts.h"
#include "Theme.h"
#include "Utils.h"
#include "Widgets.h"

namespace Parts {
namespace {
// A shorter silence is not worth a spinner.
constexpr int DRY_MS = 400;
// Longer than any song takes to start on a link that works.
constexpr int WAIT_TOLD_MS = 3000;
}  // namespace

bool target(const char *id, ImVec2 c, float width, float height, ImU32 ring) {
    ImGui::SetCursorPos({c.x - width / 2, c.y - height / 2});
    bool hit = ImGui::InvisibleButton(id, {width, height});
    if (ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavDisableMouseHover) {
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                            ring, 10, ImDrawCornerFlags_All, 2);
    }
    return hit;
}

void label(ImFont *font, float size, ImVec2 p, ImU32 color, const std::string &text, bool center) {
    if (center) p.x -= font->CalcTextSizeA(size, FLT_MAX, 0, text.c_str()).x / 2;
    p.y -= size / 2;
    ImGui::GetWindowDrawList()->AddText(font, size, p, color, text.c_str());
}

bool waiting(const PlayerModel::Snapshot &snap) { return snap.loading || snap.waitedMs > DRY_MS; }

bool running(const PlayerModel::Snapshot &snap) { return !snap.paused && !waiting(snap) && snap.durationMs > 0; }

bool idle(const PlayerModel::Snapshot &snap) { return snap.durationMs == 0 && snap.artist.empty(); }

std::string notice(const PlayerModel::Snapshot &snap) {
    if (!snap.issue.empty()) return snap.issue;
    if (clockIsWrong()) return CLOCK_IS_WRONG;
    return snap.waitedMs > WAIT_TOLD_MS ? "Waiting for the network..." : "";
}

void playSign(ImVec2 c, float h, bool paused, ImU32 color) {
    auto *dl = ImGui::GetWindowDrawList();
    if (paused) {
        dl->AddTriangleFilled({c.x - h * 0.62f, c.y - h}, {c.x + h, c.y}, {c.x - h * 0.62f, c.y + h}, color);
        return;
    }
    for (float dx : {-0.68f, 0.19f}) {
        dl->AddRectFilled({c.x + h * dx, c.y - h}, {c.x + h * (dx + 0.49f), c.y + h}, color, 1);
    }
}

void waitArc(ImVec2 c, float radius, ImU32 color) {
    Frames::within(Frames::ANIMATION_MS);
    const float t = static_cast<float>(ImGui::GetTime()) * 6;
    auto *dl = ImGui::GetWindowDrawList();
    dl->PathArcTo(c, radius, t, t + 4.2f, 32);
    dl->PathStroke(color, false, 3);
}

const char *deviceIcon(const std::string &type) {
    return type == "SMARTPHONE" ? ICON_FA_MOBILE_ALT :
           type == "TABLET" ? ICON_FA_TABLET_ALT :
           type == "COMPUTER" || type == "CHROMEBOOK" ? ICON_FA_LAPTOP :
           type == "TV" || type == "STB" || type == "CAST_VIDEO" ? ICON_FA_TV :
           type == "GAME_CONSOLE" ? ICON_FA_GAMEPAD :
           type == "AUTOMOBILE" ? ICON_FA_CAR :
           type == "SPEAKER" || type == "CAST_AUDIO" || type == "AUDIO_DONGLE" ?
           ICON_FA_VOLUME_UP : ICON_FA_BROADCAST_TOWER;
}
}  // namespace Parts

namespace {
using namespace Parts;   // NOLINT(build/namespaces)

// How long the lyrics stay where a finger or the pad left them.
constexpr uint64_t LYRICS_AWAY_US = 4000000;

float between(float a, float b, float t) { return a + (b - a) * t; }

void bookshelf(ImVec2 c, ImU32 color) {
    auto *dl = ImGui::GetWindowDrawList();
    for (float dx : {-9, -2}) dl->AddLine({c.x + dx, c.y - 10}, {c.x + dx, c.y + 10}, color, 3);
    dl->AddLine({c.x + 5, c.y - 10}, {c.x + 10, c.y + 10}, color, 3);
}
}  // namespace

void PlaybackScreen::navigate(Tab next) {
    if (next == Tab::QUEUE || next == Tab::LYRICS || next == Tab::SAVED) {
        if (tab == next) goBack();
        else showExtra(next);
        return;
    }
    if (tab == next && next == Tab::LIBRARY) {
        openFolder = -1;
        clearPages(0);
    } else if (tab == next && next == Tab::SEARCH) {
        clearPages(1);
    }
    tab = next;
    syncOpen();
}

ImU32 PlaybackScreen::headerTint(const PlayerModel::Snapshot &snap) {
    if (tab == Tab::LYRICS) return pageTint(snap);
    const Page *top = topPage();
    if (top == nullptr) {
        const bool home = tab == Tab::LIBRARY && openFolder < 0 && homeTiles;
        return home || tab == Tab::QUEUE ? IM_COL32(36, 67, 87, 255) : 0;
    }
    if (top->kind != Page::LIST) {
        auto found = artists.find(top->uri);
        const ImU32 tint = found == artists.end() ? 0 : thumbs.tint(found->second.info.imageUrl, 160);
        return tint;
    }
    if (openIndex < 0 || openIndex >= static_cast<int>(playlists.size())) return 0;
    const Playlist &list = playlists[openIndex];
    if (!list.imageUrl.empty()) {
        const ImU32 tint = thumbs.tint(list.imageUrl, 160);
        return tint;
    }
    if (list.uri == nowLinks.album.uri) return pageTint(snap);
    return mixColors(COL_DARK, openIndex == 0 ? COL_LIKED : COL_BLANK, 0.5f);
}

void PlaybackScreen::drawDesktop(const PlayerModel::Snapshot &snap) {
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled({8, 8}, {187, 116}, COL_PANEL, 9);
    dl->AddRectFilled({8, 124}, {187, 452}, COL_PANEL, 9);
    dl->AddRectFilled({195, 8}, {699, 452}, COL_PANEL, 9);
    dl->AddRectFilled({707, 8}, {952, 452}, COL_PANEL, 9);

    // The page wears its cover's colour, and loses it as it scrolls away.
    const float gone = std::min(1.0f, pageScroll / 180.0f);
    const ImU32 worn = headerTint(snap);
    const ImU32 tint = mixColors(headerColor.at(worn ? Theme::wash(worn) : COL_PANEL), COL_PANEL, gone);
    if (tint != COL_PANEL) {
        dl->PushClipRect({195, 8}, {699, 19}, true);
        dl->AddRectFilled({195, 8}, {699, 40}, tint, 9);
        dl->PopClipRect();
        dl->AddRectFilledMultiColor({195, 19}, {699, 248}, tint, tint, COL_PANEL, COL_PANEL);
    }
    auto link = [&](const char *name, const char *icon, float y, Tab next) {
        bool hit = target(name, {97, y}, 166, 48);
        bool home = icon && next == Tab::LIBRARY;
        bool atHome = homeTiles && !topPage() && openFolder < 0;
        bool active = tab == next && (next != Tab::LIBRARY || home == atHome);
        ImU32 color = active || ImGui::IsItemActive() ? COL_TEXT : COL_GREY;
        if (icon) label(gui->small_icon_font, 25, {37, y}, color, icon);
        else bookshelf({37, y}, color);
        label(gui->font_bold, 22, {62, y}, color, name, false);
        if (hit && next == Tab::LIBRARY) {
            homeTiles = home;
            tab = next;
            openFolder = -1;
            clearPages(0);
        } else if (hit) {
            navigate(next);
        }
    };
    link("Home", ICON_FA_HOME, 36, Tab::LIBRARY);
    link("Search", ICON_FA_SEARCH, 88, Tab::SEARCH);
    link("Your Library", nullptr, 152, Tab::LIBRARY);

    auto shortcut = [&](int slot, const std::string &name, const Art &art) {
        float y = 206 + slot * 54;
        ImGui::PushID(slot);
        bool hit = target("##shortcut", {97, y}, 166, 50);
        ImGui::PopID();
        drawArt({20, y - 20}, 40, art, gui->small_icon_font);
        label(gui->font, 19, {70, y}, COL_TEXT, fitText(gui->font, name, 126), false);
        return hit;
    };
    if (shortcut(0, "Liked Songs", listArt(&playlists[0], 96))) {
        tab = Tab::LIBRARY;
        clearPages(0);
        openPlaylist(0);
    }
    int slot = 1;
    if (!saved.empty() &&
        shortcut(slot++, "Saved on Vita", iconArt(ICON_FA_HEART, IM_COL32(0, 68, 51, 255), COL_LEAF))) {
        navigate(Tab::SAVED);
    }
    for (const auto &entry : order) {
        if (slot == 5) break;
        const int i = entry.index;
        if (entry.isFolder ? folders[i].parent >= 0 : (i == 0 || playlists[i].folder >= 0)) continue;
        bool hit = entry.isFolder ? shortcut(slot, folders[i].name, iconArt(ICON_FA_FOLDER, COL_CARD, COL_GREY)) :
                   shortcut(slot, playlists[i].name, listArt(&playlists[i], 96));
        ++slot;
        if (hit) {
            tab = Tab::LIBRARY;
            clearPages(0);
            if (entry.isFolder) openFolder = i;
            else openPlaylist(i);
            break;
        }
    }

    label(gui->font_bold, 22, {722, 34}, COL_TEXT, "Now playing", false);
    drawTimer({901, 34});
    drawSong(snap);
    // The large cover shrinks back into the corner it came from.
    if (const float t = viewIn.at(); t < 1) {
        drawArt({between(43, 16, t), between(92, 470, t)}, between(COVER_LARGE, COVER_MINI, t),
                coverArt(snap, &Cover::large), nullptr, 6.0f);
    } else {
        drawArt({16, 470}, COVER_MINI, coverArt(snap, &Cover::mini), nullptr, 6.0f);
    }
    drawTransport(snap);
    drawSeek(snap);
    if (target("##mini", {132, 499}, 238, 74)) expanded = true;
    swipeSong({13, 462}, {251, 536}, snap);
    auto action = [&](float x, const char *name, const char *icon, Tab next) {
        bool hit = target(name, {x, 499}, 70, 67);
        bool active = tab == next || (next == Tab::SETTINGS && inSettings(tab));
        ImU32 color = active ? COL_GREENV : ImGui::IsItemActive() ? COL_TEXT : COL_GREY;
        label(gui->small_icon_font, 25, {x, 487}, color, icon);
        label(gui->log_font, 17, {x, 515}, color, name);
        if (hit) navigate(next);
    };
    action(753, "Lyrics", ICON_FA_MICROPHONE, Tab::LYRICS);
    action(831, "Queue", ICON_FA_LIST, Tab::QUEUE);
    action(909, "Settings", ICON_FA_COG, Tab::SETTINGS);
    if (newerOut) ImGui::GetWindowDrawList()->AddCircleFilled({924, 477}, 5, COL_GREENV, 16);
}

void PlaybackScreen::drawSong(const PlayerModel::Snapshot &snap) {
    const bool nothing = idle(snap);
    const bool links = !nothing && !snap.uri.empty() && snap.uri == nowLinks.uri;
    drawArt({722, 56}, COVER_PANE, coverArt(snap, &Cover::pane), nullptr, 6.0f);
    if (links && target("##cover", {829, 163}, 214, 214)) goNowAlbum();
    swipeSong({722, 56}, {936, 270}, snap);

    const std::string title = nothing ? "Nothing playing" : snap.name;
    const std::string artist = nothing ? (gui->cspot_started ? "Choose a playlist" : "Connecting to Spotify...")
                                       : (snap.artist.empty() ? snap.album : snap.artist);
    label(gui->font_bold, 21, {87, 487}, COL_TEXT, fitText(gui->font_bold, title, 237), false);
    label(gui->log_font, 17, {87, 511}, COL_GREY, fitText(gui->log_font, artist, 166), false);
    label(gui->font_bold, 30, {722, 297}, COL_TEXT, fitText(gui->font_bold, title, 214), false);
    if (links && target("##song", {829, 297}, 214, 34)) goNowAlbum();
    const std::string note = notice(snap);
    if (note.empty()) {
        label(gui->font, 23, {722, 331}, COL_GREY, fitText(gui->font, artist, 214), false);
        if (links && target("##artist", {829, 331}, 214, 32)) goNowArtist();
    } else {
        ImGui::GetWindowDrawList()->AddText(gui->font, 18, {722, 316}, COL_NOTE, note.c_str(),
                                            nullptr, 214);
    }
    if (remoteMode) {
        drawRemoteBar({715, 401}, 229);
        return;
    }
    if (!snap.album.empty() && note.empty()) {
        label(gui->log_font, 17, {722, 365}, COL_GREY, fitText(gui->log_font, snap.album, 214), false);
    }
    const ImVec2 heart(282, 499);
    if (target("##save", heart, 52, 52)) pressHeart(snap);
    label(gui->small_icon_font, 24, heart, likes.has(snap.uri) ? COL_GREENV : COL_TEXT, ICON_FA_HEART);
    if (links) {
        if (target("##album", {773, 415}, 100, 46)) goNowAlbum();
        label(gui->small_icon_font, 21, {735, 415}, COL_GREY, ICON_FA_COMPACT_DISC);
        label(gui->font, 19, {753, 415}, COL_GREY, "Album", false);
        if (target("##credits", {884, 415}, 100, 46)) goNowArtist();
        label(gui->small_icon_font, 21, {847, 415}, COL_GREY, ICON_FA_USER);
        label(gui->font, 19, {865, 415}, COL_GREY, "Artist", false);
    }
}

void PlaybackScreen::pressHeart(const PlayerModel::Snapshot &snap) {
    if (snap.uri.empty()) {
        expanded = false;
        tab = Tab::LIBRARY;
        clearPages(0);
        openPlaylist(0);
    } else {
        like({snap.name, snap.artist, snap.album, snap.uri, 0, snap.durationMs});
    }
}

void PlaybackScreen::drawExpanded(const PlayerModel::Snapshot &snap) {
    const bool nothing = idle(snap);
    const bool links = !nothing && !snap.uri.empty() && snap.uri == nowLinks.uri;
    auto *dl = ImGui::GetWindowDrawList();
    // The cover grows out of the corner, on a page that is there at once: a
    // page fading in showed black first.
    const float in = viewIn.at();
    const ImU32 top = expandedColor.at(Theme::wash(pageTint(snap)));
    const ImU32 base = mixColors(COL_GROUND, top, 0.13f);
    dl->AddRectFilledMultiColor({0, 0}, {960, 544}, top, top, base, base);
    drawArt({between(16, 43, in), between(470, 92, in)}, between(COVER_MINI, COVER_LARGE, in),
            coverArt(snap, &Cover::large), nullptr, 6.0f);
    const int first = dl->VtxBuffer.Size;

    bool close = target("##collapse", {44, 40}, 72, 68);
    label(gui->small_icon_font, 28, {44, 40}, COL_TEXT, ICON_FA_CHEVRON_DOWN);
    label(gui->log_font, 17, {480, 26}, COL_GREY, "NOW PLAYING");
    label(gui->font_bold, 22, {480, 51}, COL_TEXT, fitText(gui->font_bold, snap.album, 540));
    drawTimer({882, 38});

    const std::string title = nothing ? "Nothing playing" : snap.name;
    const std::string artist = nothing ? "Choose a playlist" : snap.artist;
    label(gui->font_bold, 36, {486, 141}, COL_TEXT, fitText(gui->font_bold, title, 304), false);
    bool album = links && (target("##cover", {232, 281}, 382, 382) ||
                           target("##title", {669, 141}, 366, 50));
    swipeSong({41, 90}, {423, 472}, snap);
    bool credits = false;
    const std::string note = notice(snap);
    if (note.empty()) {
        label(gui->font, 25, {486, 191}, COL_GREY, fitText(gui->font, artist, 330), false);
        credits = links && target("##artist", {669, 191}, 366, 50);
    } else {
        dl->AddText(gui->font, 19, {486, 169}, COL_NOTE, note.c_str(), nullptr, 367);
    }
    drawSeek(snap);
    drawTransport(snap);
    if (remoteMode) {
        drawRemoteBar({486, 431}, 414);
    } else {
        const ImVec2 heart(892, 158);
        if (target("##save", heart, 52, 52)) pressHeart(snap);
        label(gui->small_icon_font, 24, heart, likes.has(snap.uri) ? COL_GREENV : COL_TEXT, ICON_FA_HEART);
        auto action = [&](float x, const char *name, const char *icon, Tab next) {
            ImGui::SetCursorPos({x, 425});
            if (pillButton(name, {196, 60}, COL_CARD, COL_TEXT)) {
                expanded = false;
                showExtra(next);
            }
            label(gui->small_icon_font, 24, {x + 47, 455}, COL_TEXT, icon);
        };
        action(486, "     Queue", ICON_FA_LIST, Tab::QUEUE);
        action(704, "     Lyrics", ICON_FA_MICROPHONE, Tab::LYRICS);
    }
    enter(dl, first, in, 26);
    if (close || album || credits) expanded = false;
    if (album) goNowAlbum();
    if (credits) goNowArtist();
}

std::string PlaybackScreen::timerLeft() const {
    if (sleep == Sleep::OFF) return "";
    if (sleep != Sleep::TIME) return "end";
    const uint64_t now = sceKernelGetProcessTimeWide();
    return std::to_string(sleepAtUs > now ? (sleepAtUs - now + 59999999ULL) / 60000000ULL : 0) + " min";
}

void PlaybackScreen::drawTimer(ImVec2 c, ImU32 icon, ImU32 text) {
    const std::string left = timerLeft();
    if (left.empty()) return;
    label(gui->small_icon_font, 18, {c.x - 30, c.y}, icon, ICON_FA_MOON);
    label(gui->log_font, gui->log_font->FontSize, {c.x + 9, c.y}, text, left);
}

void PlaybackScreen::drawRemoteBar(ImVec2 p, float width) {
    auto *dl = ImGui::GetWindowDrawList();
    const bool aero = Theme::aero();
    if (aero) Theme::balloon(dl, p, {p.x + width, p.y + 38}, 1);
    else dl->AddRectFilled(p, {p.x + width, p.y + 38}, COL_CARD, 16);
    label(gui->small_icon_font, 20, {p.x + 17, p.y + 19}, aero ? Theme::GLASS_LIT : COL_GREENV,
          deviceIcon(remote.deviceType));
    label(gui->log_font, aero ? 20 : 17, {p.x + 33, p.y + 19}, aero ? COL_WHITE : COL_GREENV,
          fitText(gui->log_font, remote.deviceName, width - 134), false);
    ImGui::SetCursorPos({p.x + width - 94, p.y + 2});
    ImGui::PushFont(gui->log_font);
    if (pillButton("Play here##connect", {92, 34}, COL_GREENV, COL_ON)) playHere();
    ImGui::PopFont();
}

int PlaybackScreen::scrub(const PlayerModel::Snapshot &snap, float x, float w, float y, float height, bool *held) {
    // A gamepad confirm has no pointer coordinate. Keep its focus on transport.
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    target("##scrub", {x + w / 2, y}, w, height);
    ImGui::PopItemFlag();
    *held = ImGui::IsItemActive() && ImGui::GetIO().MouseDown[0];
    if (*held && snap.durationMs > 0) {
        scrubbing = true;
        scrubFrac = std::clamp((ImGui::GetIO().MousePos.x - x) / w, 0.0f, 1.0f);
    } else if (scrubbing) {
        scrubbing = false;
        int ms = static_cast<int>(scrubFrac * snap.durationMs);
        if (remoteMode) {
            remoteCommand("seek_to", ms);
        } else {
            gui->player.setPosition(ms);
            sendSeek(ms);
        }
    }
    // The clock at the next second, the bar at the next pixel.
    if (running(snap) && !scrubbing) {
        Frames::within(std::max(50, std::min(1000 - snap.positionMs % 1000, static_cast<int>(snap.durationMs / w))));
    }
    return scrubbing ? static_cast<int>(scrubFrac * snap.durationMs) : snap.positionMs;
}

void PlaybackScreen::drawSeek(const PlayerModel::Snapshot &snap) {
    const float y = expanded ? 244 : 523, x = expanded ? 486 : 355, w = expanded ? 414 : 250;
    bool held = false;
    const int ms = scrub(snap, x, w, y, expanded ? 56 : 36, &held);
    const float fraction = snap.durationMs ? std::clamp(static_cast<float>(ms) / snap.durationMs, 0.0f, 1.0f) : 0;
    const float end = x + w * fraction, h = held ? 4 : 2;
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled({x, y - h}, {x + w, y + h}, COL_TRACK, h);
    dl->AddRectFilled({x, y - h}, {end, y + h}, held ? COL_GREENV : COL_TEXT, h);
    if (held) dl->AddCircleFilled({end, y}, 7, COL_TEXT);
    const float timeY = expanded ? y + 26 : y, margin = expanded ? -18 : 30;
    label(gui->log_font, 17, {x - margin, timeY}, COL_GREY, fmtTime(ms));
    label(gui->log_font, 17, {x + w + margin, timeY}, COL_GREY, fmtTime(snap.durationMs));
}

// A finger that swipes the song away, as in Spotify.
void PlaybackScreen::swipeSong(ImVec2 a, ImVec2 b, const PlayerModel::Snapshot &snap) {
    if (idle(snap) || !ImGui::GetCurrentContext()->OpenPopupStack.empty()) return;
    const int way = Input::swiped(a, b);
    if (way != 0) press(way < 0 ? Control::NEXT : Control::PREVIOUS, snap);
}

void PlaybackScreen::press(Control control, const PlayerModel::Snapshot &snap) {
    const bool ready = gui->cspot_started;
    switch (control) {
        case Control::SHUFFLE:
            if (ready && !remoteMode && !snap.loading) toggleShuffle(snap.uri);
            break;
        case Control::PREVIOUS:
            if (ready || remoteMode) previous(snap);
            break;
        case Control::PLAY:
            if (ready || remoteMode) togglePlay(snap);
            break;
        case Control::NEXT:
            if (ready || remoteMode) skipNext();
            break;
        case Control::REPEAT:
            if (!ready || remoteMode) break;
            repeatMode = (repeatMode + 1) % 3;
            sendRepeat(repeatMode);
            break;
    }
}

// The pad lands on Play when the large player opens.
void PlaybackScreen::focusPlay() {
    if (!expanded || !previousPage) return;
    auto *ctx = ImGui::GetCurrentContext();
    // The last touch moved the pointer, unless Square opened this.
    const bool pad = ctx->NavDisableMouseHover || Input::playerShortcut();
    auto *window = ImGui::GetCurrentWindow();
    ImGui::FocusWindow(window);
    ImGui::SetFocusID(ImGui::GetID("##play"), window);
    // ImGui ignores confirm when NavDisableHighlight is set. Arm Play
    // after a tap too, but keep the focus outline for pad input.
    ctx->NavDisableHighlight = false;
    ctx->NavDisableMouseHover = pad;
}

void PlaybackScreen::drawTransport(const PlayerModel::Snapshot &snap) {
    const ImVec2 c = expanded ? ImVec2(693, 347) : ImVec2(480, 482);
    auto control = [&](const char *id, const char *icon, int slot, bool on, Control what) {
        const bool outer = slot == -2 || slot == 2;
        const ImVec2 p(c.x + slot * (expanded ? 94 : 56), c.y);
        const float side = expanded ? 72 : 48;
        const bool hit = target(id, p, side, side);
        const ImU32 color = outer && remoteMode ? COL_DIM : on ? COL_GREENV : outer ? COL_GREY : COL_TEXT;
        label(gui->small_icon_font, expanded ? 35 : 23, p, color, icon);
        if (on) ImGui::GetWindowDrawList()->AddCircleFilled({p.x, p.y + (expanded ? 24 : 17)}, 2, COL_GREENV);
        if (hit) press(what, snap);
    };
    control("##shuffle", ICON_FA_RANDOM, -2, !remoteMode && shuffleOn, Control::SHUFFLE);
    control("##prev", ICON_FA_STEP_BACKWARD, -1, false, Control::PREVIOUS);
    const float play = expanded ? 86 : 48;
    if (target("##play", c, play, play)) press(Control::PLAY, snap);
    const float r = (expanded ? 42 : 21) * (ImGui::IsItemActive() ? 0.92f : 1.0f);
    focusPlay();
    ImGui::GetWindowDrawList()->AddCircleFilled(c, r, COL_TEXT, 40);
    playSign(c, r * 0.46f, snap.paused, COL_GROUND);
    if (waiting(snap)) waitArc(c, play / 2 + 1, COL_GREENV);
    control("##next", ICON_FA_STEP_FORWARD, 1, false, Control::NEXT);
    control("##repeat", ICON_FA_REDO, 2, !remoteMode && repeatMode, Control::REPEAT);
    if (repeatMode == 2 && !remoteMode) {
        const ImVec2 at = ImGui::GetItemRectMax();
        const float half = expanded ? 36 : 24;
        label(gui->font_bold, 16, {at.x - half, at.y - half}, COL_GREENV, "1");
    }
}

// Anchor a line near the center even when a previous one wraps: the one sung,
// or the one a finger or the pad brought there. Drawing the timed window
// directly also keeps long verses from scrolling it. A line picked plays.
void PlaybackScreen::drawTimedLyrics(const PlayerModel::Snapshot &snap, float width) {
    const bool aero = Theme::aero();
    const int count = static_cast<int>(lyrics.lines.size());
    const int active = lyrics.active(snap.positionMs);
    if (running(snap) && active + 1 < count) {
        Frames::within(std::max(16, lyrics.lines[active + 1].startMs - snap.positionMs));
    }
    const float small = aero ? 27 : 28, large = aero ? 36 : 34;
    auto *dl = ImGui::GetWindowDrawList();
    auto *ctx = ImGui::GetCurrentContext();
    auto *window = ImGui::GetCurrentWindow();
    const ImVec2 origin = ImGui::GetCursorScreenPos(), filled = window->DC.CursorMaxPos;
    const float bottom = ImGui::GetWindowPos().y + ImGui::GetWindowHeight();
    const float mid = origin.y + ImGui::GetContentRegionAvail().y * 0.46f;
    const float gap = 16;

    // The next line glides to the middle and grows while the last one shrinks.
    // A seek to a line that was not on screen just shows it.
    const float NOWHERE = -10000;
    if (lyricY.size() != lyrics.lines.size()) {
        lyricY.assign(lyrics.lines.size(), NOWHERE);
        lyricLine = active;
        lyricMiddle = std::max(0, active);
        lyricFrom = 0;
        lyricHeld = false;
        lyricFocus = -1;
        lyricAwayUs = 0;
    }
    bool grows = false;
    if (active != lyricLine) {
        lyricBefore = lyricLine;
        lyricLine = active;
        grows = active >= 0 && lyricY[active] != NOWHERE;
        if (grows) lyricMove.start();
    }
    const float t = grows ? 0.0f : lyricMove.at();

    struct Placed { std::string text; float size, height; };
    auto place = [&](int i) {
        Placed out;
        out.text = displayable(gui->font_bold, lyrics.lines[i].text);
        out.size = i == active ? small + (large - small) * t : i == lyricBefore ? large + (small - large) * t : small;
        // Same line breaks at every size.
        const float wrap = (width - 18) * out.size / large;
        out.height = gui->font_bold->CalcTextSizeA(out.size, FLT_MAX, wrap, out.text.c_str()).y;
        return out;
    };
    auto rest = [&](int i) { return mid - place(i).height / 2; };

    const uint64_t now = sceKernelGetProcessTimeWide();
    const float dragged = Input::scrolled();
    if (dragged != 0) lyricAwayUs = now + LYRICS_AWAY_US;
    const bool away = now < lyricAwayUs;
    if (away) Frames::within(static_cast<int64_t>((lyricAwayUs - now) / 1000) + 1);
    const int middle = away ? lyricMiddle : std::max(0, active);
    if (middle != lyricMiddle || (lyricHeld && !away)) {
        lyricFrom = lyricY[middle] == NOWHERE ? 0 : lyricY[middle] - rest(middle);
        lyricMiddle = middle;
        lyricHeld = false;
        lyricGlide.start();
    }
    float off = lyricFrom * (lyricHeld ? 1 : 1 - lyricGlide.at());
    if (dragged != 0) {
        // Whichever line the finger brings to the middle holds the others.
        off -= dragged;
        while (off != 0) {
            const int next = off > 0 ? lyricMiddle - 1 : lyricMiddle + 1;
            if (next < 0 || next >= count) {
                off = 0;
                break;
            }
            const float step = (place(lyricMiddle).height + place(next).height) / 2 + gap;
            if (std::abs(off) <= step / 2) break;
            off += off > 0 ? -step : step;
            lyricMiddle = next;
        }
        lyricFrom = off;
        lyricHeld = true;
    }

    std::vector<float> tops(lyricY.size(), NOWHERE);
    int pick = -1, focus = -1;
    bool touched = false;
    ImGuiID entry = 0;
    ImRect entryAt;
    auto show = [&](int i, const Placed &line, float y) {
        tops[i] = y;
        if (y < origin.y || y + line.height > bottom) return false;
        ImGui::SetCursorScreenPos({origin.x, y - gap / 2});
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##line", {width, line.height + gap})) pick = i;
        ImGui::PopID();
        const bool pad = ImGui::IsItemFocused() && ctx->NavDisableMouseHover;
        if (pad) focus = i;
        else if (ctx->NavId == window->DC.LastItemId && ctx->ActiveId == 0 && i != lyricMiddle) touched = true;
        if (i == lyricMiddle) {
            entry = window->DC.LastItemId;
            entryAt = window->DC.LastItemRect;
            entryAt.Translate({-window->Pos.x, -window->Pos.y});
        }
        if (pad || ImGui::IsItemActive()) {
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            if (aero) Theme::rowLight(a, b, ImGui::IsItemActive());
            else dl->AddRectFilled(a, b, COL_ROW_HI, 6);
        }
        const float glow = i == active ? t : i == lyricBefore ? 1 - t : 0;
        const ImU32 color = mixColors(COL_GREY, aero ? COL_GREENV : COL_TEXT, glow);
        const float wrap = (width - 18) * line.size / large;
        dl->AddText(gui->font_bold, line.size, {origin.x + 8, y}, color, line.text.c_str(), nullptr, wrap);
        return true;
    };

    const Placed live = place(lyricMiddle);
    const float top = mid - live.height / 2 + off;
    show(lyricMiddle, live, top);
    float y = top + live.height + gap;
    for (int i = lyricMiddle + 1; i < count; ++i) {
        const Placed line = place(i);
        if (!show(i, line, y)) break;
        y += line.height + gap;
    }
    y = top;
    for (int i = lyricMiddle - 1; i >= 0; --i) {
        const Placed line = place(i);
        y -= line.height + gap;
        if (!show(i, line, y)) break;
    }
    lyricY.swap(tops);
    // Nothing here scrolls the page.
    window->DC.CursorMaxPos = filled;

    const bool enters = focus >= 0 && lyricFocus < 0 && focus != lyricMiddle;
    if (entry != 0 && (enters || touched)) {
        // The pad comes in by the line in the middle, not by the closest one
        // nor from the last one a finger touched.
        ImGui::SetFocusID(entry, window);
        window->NavRectRel[ImGuiNavLayer_Main] = entryAt;
        ctx->NavDisableHighlight = !enters;
        ctx->NavDisableMouseHover = enters;
        if (enters) focus = lyricMiddle;
        Frames::within(0);
    } else if (focus >= 0 && focus != lyricFocus && focus != lyricMiddle) {
        // The pad went there: it comes to the middle.
        lyricFrom = lyricY[focus] - rest(focus);
        lyricMiddle = focus;
        lyricHeld = false;
        lyricGlide.start();
        lyricAwayUs = now + LYRICS_AWAY_US;
        Frames::within(0);
    }
    lyricFocus = focus;
    if (pick >= 0) {
        lyricAwayUs = 0;
        playFrom(lyrics.lines[pick].startMs, snap);
        Frames::within(0);
    }
}
