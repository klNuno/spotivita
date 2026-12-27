#include "PlaybackScreen.h"

#include <psp2/kernel/processmgr.h>
#include <imgui_vita2d/imgui_internal.h>
#include <algorithm>
#include <cfloat>
#include <string>
#include <vector>
#include "Font.h"
#include "Frames.h"
#include "Gui.h"
#include "Theme.h"
#include "Widgets.h"

namespace {
// The two layouts use screen pixels in the fixed 960 x 544 root window.
// Only the page between the controls scrolls.
bool target(const char *id, ImVec2 c, float width, float height) {
    ImGui::SetCursorPos({c.x - width / 2, c.y - height / 2});
    bool hit = ImGui::InvisibleButton(id, {width, height});
    if (ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavDisableMouseHover) {
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                            COL_GREENV, 10, ImDrawCornerFlags_All, 2);
    }
    return hit;
}

void label(ImFont *font, float size, ImVec2 p, ImU32 color, const std::string &text, bool center = true) {
    if (center) p.x -= font->CalcTextSizeA(size, FLT_MAX, 0, text.c_str()).x / 2;
    p.y -= size / 2;
    auto *dl = ImGui::GetWindowDrawList();
    if (Theme::aero()) {
        dl->AddText(font, size, {p.x, p.y + 2}, IM_COL32(0, 15, 59, 210), text.c_str());
    }
    dl->AddText(font, size, p, color, text.c_str());
}

// A shorter silence is not worth a spinner.
constexpr int DRY_MS = 400;
// Longer than any song takes to start on a link that works.
constexpr int WAIT_TOLD_MS = 3000;

bool waiting(const PlayerModel::Snapshot &snap) { return snap.loading || snap.waitedMs > DRY_MS; }

// A song playing turns the Aero disc and moves the clock.
bool running(const PlayerModel::Snapshot &snap) { return !snap.paused && !waiting(snap) && snap.durationMs > 0; }

// What takes the place of the artist's name: why there is no sound.
std::string notice(const PlayerModel::Snapshot &snap) {
    if (!snap.issue.empty()) return snap.issue;
    return snap.waitedMs > WAIT_TOLD_MS ? "Waiting for the network..." : "";
}

void playGlyph(ImVec2 c, bool paused, bool aqua, bool large) {
    auto *dl = ImGui::GetWindowDrawList();
    float r = large ? 42 : 21;
    if (ImGui::IsItemActive()) r *= 0.92f;
    if (aqua) Theme::bubble(c, r, true);
    else dl->AddCircleFilled(c, r, COL_WHITE, 40);
    ImU32 color = aqua ? COL_WHITE : IM_COL32(0, 0, 0, 255);
    float h = r * 0.46f;
    if (paused) {
        dl->AddTriangleFilled({c.x - h * 0.62f, c.y - h}, {c.x + h, c.y}, {c.x - h * 0.62f, c.y + h}, color);
    } else {
        for (float dx : {-0.68f, 0.19f}) {
            dl->AddRectFilled({c.x + h * dx, c.y - h}, {c.x + h * (dx + 0.49f), c.y + h}, color, 1);
        }
    }
}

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
        return home || tab == Tab::QUEUE ? IM_COL32(36, 67, 87, 255) : COL_DARK;
    }
    if (top->kind != Page::LIST) {
        auto found = artists.find(top->uri);
        const ImU32 tint = found == artists.end() ? 0 : thumbs.tint(found->second.info.imageUrl, 160);
        return tint ? tint : COL_DARK;
    }
    if (openIndex < 0 || openIndex >= static_cast<int>(playlists.size())) return COL_DARK;
    const Playlist &list = playlists[openIndex];
    if (!list.imageUrl.empty()) {
        const ImU32 tint = thumbs.tint(list.imageUrl, 160);
        return tint ? tint : COL_DARK;
    }
    if (list.uri == nowLinks.album.uri) return pageTint(snap);
    return mixColors(COL_DARK, openIndex == 0 ? COL_LIKED : COL_BLANK, 0.5f);
}

void PlaybackScreen::drawDesktop(const PlayerModel::Snapshot &snap) {
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled({8, 8}, {187, 116}, COL_DARK, 9);
    dl->AddRectFilled({8, 124}, {187, 452}, COL_DARK, 9);
    dl->AddRectFilled({195, 8}, {699, 452}, COL_DARK, 9);
    dl->AddRectFilled({707, 8}, {952, 452}, COL_DARK, 9);

    // The page wears its cover's colour, and loses it as it scrolls away.
    const float gone = std::min(1.0f, pageScroll / 180.0f);
    const ImU32 tint = mixColors(headerColor.at(headerTint(snap)), COL_DARK, gone);
    if (tint != COL_DARK) {
        dl->PushClipRect({195, 8}, {699, 19}, true);
        dl->AddRectFilled({195, 8}, {699, 40}, tint, 9);
        dl->PopClipRect();
        dl->AddRectFilledMultiColor({195, 19}, {699, 248}, tint, tint, COL_DARK, COL_DARK);
    }
    auto link = [&](const char *name, const char *icon, float y, Tab next) {
        bool hit = target(name, {97, y}, 166, 48);
        bool home = icon && next == Tab::LIBRARY;
        bool atHome = homeTiles && !topPage() && openFolder < 0;
        bool active = tab == next && (next != Tab::LIBRARY || home == atHome);
        ImU32 color = active || ImGui::IsItemActive() ? COL_WHITE : COL_GREY;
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
        label(gui->font, 19, {70, y}, COL_WHITE, fitText(gui->font, name, 126), false);
        return hit;
    };
    if (shortcut(0, "Liked Songs", listArt(&playlists[0], 96))) {
        tab = Tab::LIBRARY;
        clearPages(0);
        openPlaylist(0);
    }
    if (shortcut(1, "Saved on Vita", iconArt(ICON_FA_HEART, IM_COL32(0, 68, 51, 255), COL_GREENV))) {
        navigate(Tab::SAVED);
    }
    int slot = 2;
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

    label(gui->font_bold, 22, {722, 34}, COL_WHITE, "Now playing", false);
    drawTimer({901, 34});
    drawSong(snap);
    drawTransport(snap);
    drawSeek(snap);
    if (target("##mini", {132, 499}, 238, 74)) expanded = true;
    auto action = [&](float x, const char *name, const char *icon, Tab next) {
        bool hit = target(name, {x, 499}, 70, 67);
        bool active = tab == next || (tab == Tab::LOG && next == Tab::SETTINGS);
        ImU32 color = active ? COL_GREENV : ImGui::IsItemActive() ? COL_WHITE : COL_GREY;
        label(gui->small_icon_font, 25, {x, 487}, color, icon);
        label(gui->log_font, 17, {x, 515}, color, name);
        if (hit) navigate(next);
    };
    action(753, "Lyrics", ICON_FA_MICROPHONE, Tab::LYRICS);
    action(831, "Queue", ICON_FA_LIST, Tab::QUEUE);
    action(909, "Settings", ICON_FA_COG, Tab::SETTINGS);
}

void PlaybackScreen::drawAero(const PlayerModel::Snapshot &snap) {
    drawSong(snap);
    drawSeek(snap);
    drawTransport(snap);
    drawTimer({356, 34});
    if (target("##expand", {40, 326}, 56, 56)) expanded = true;
    Theme::bubble({40, 326}, 24, false);
    label(gui->small_icon_font, 20, {40, 326}, COL_WHITE, ICON_FA_EXPAND);
    auto action = [&](float x, const char *name, const char *icon, Tab next) {
        bool active = tab == next || (tab == Tab::LOG && next == Tab::SETTINGS) ||
                      (tab == Tab::SAVED && next == Tab::LIBRARY);
        bool hit = target(name, {x, 60}, 84, 98);
        float radius = ImGui::IsItemActive() ? 28 : active ? 36 : 32;
        Theme::bubble({x, 47}, radius, active);
        label(gui->small_icon_font, 30, {x, 48}, COL_WHITE, icon);
        label(gui->font_bold, 20, {x, 96}, active ? COL_GREENV : COL_WHITE, name);
        if (hit) navigate(next);
    };
    action(480, "Library", ICON_FA_MUSIC, Tab::LIBRARY);
    action(582, "Search", ICON_FA_SEARCH, Tab::SEARCH);
    action(684, "Queue", ICON_FA_LIST, Tab::QUEUE);
    action(786, "Lyrics", ICON_FA_MICROPHONE, Tab::LYRICS);
    action(888, "Settings", ICON_FA_COG, Tab::SETTINGS);
    if (tab != Tab::LYRICS || !lyrics.timed || lyricsState != LoadState::LOADED) {
        Theme::glass({420, 119}, {948, 533});
    }
}

void PlaybackScreen::drawSong(const PlayerModel::Snapshot &snap) {
    const bool aqua = Theme::aero();
    const bool idle = snap.durationMs == 0 && snap.artist.empty();
    const bool links = !idle && !snap.uri.empty() && snap.uri == nowLinks.uri;
    const ImVec2 center = aqua ? ImVec2(210, 156) : ImVec2(829, 163);
    if (aqua) {
        if (running(snap)) Frames::within(Frames::ANIMATION_MS);
        Theme::record(center, 140, coverArt(snap, &Cover::pane), snap.positionMs);
    } else {
        drawArt({722, 56}, COVER_PANE, coverArt(snap, &Cover::pane), nullptr, 6.0f);
        drawArt({16, 470}, COVER_MINI, coverArt(snap, &Cover::mini), nullptr, 6.0f);
    }
    float side = aqua ? 280 : 214;
    if (links && target("##cover", center, side, side)) goNowAlbum();

    std::string title = idle ? "Nothing playing" : snap.name;
    std::string artist = idle ? (gui->cspot_started ? "Choose a playlist" : "Connecting to Spotify...")
                              : (snap.artist.empty() ? snap.album : snap.artist);
    if (!aqua) {
        label(gui->font_bold, 21, {87, 487}, COL_WHITE, fitText(gui->font_bold, title, 237), false);
        label(gui->log_font, 17, {87, 511}, COL_GREY, fitText(gui->log_font, artist, 166), false);
    }
    const float x = aqua ? 210 : 722;
    const float y = aqua ? 318 : 297;
    const float width = aqua ? 282 : 214;
    const float middle = aqua ? x : x + width / 2;
    label(gui->font_bold, 30, {x, y}, COL_WHITE, fitText(gui->font_bold, title, width), aqua);
    if (links && target("##song", {middle, y}, width, 34)) goNowAlbum();
    const std::string note = notice(snap);
    if (note.empty()) {
        label(gui->font, 23, {x, y + 34}, aqua ? COL_WHITE : COL_GREY, fitText(gui->font, artist, width), aqua);
        if (links && target("##artist", {middle, y + 34}, width, 32)) goNowArtist();
    } else {
        auto *dl = ImGui::GetWindowDrawList();
        ImVec2 at(middle - width / 2, y + 19);
        if (aqua) {
            dl->AddRectFilled({56, y + 17}, {364, y + 61}, IM_COL32(7, 23, 70, 210), 12);
            const ImVec2 size = gui->font->CalcTextSizeA(18, FLT_MAX, width, note.c_str());
            at = {middle - size.x / 2, y + 39 - size.y / 2};
        }
        dl->AddText(gui->font, 18, at, IM_COL32(255, 212, 127, 255), note.c_str(), nullptr, width);
    }
    if (remoteMode) {
        if (aqua) drawRemoteBar({16, 505}, 388);
        else drawRemoteBar({715, 401}, 229);
        return;
    }
    if (!aqua && !snap.album.empty() && note.empty()) {
        label(gui->log_font, 17, {722, 365}, COL_GREY, fitText(gui->log_font, snap.album, 214), false);
    }
    drawSave(snap, aqua ? ImVec2(380, 326) : ImVec2(282, 499));
    if (links && !aqua) {
        if (target("##album", {773, 415}, 100, 46)) goNowAlbum();
        label(gui->small_icon_font, 21, {735, 415}, COL_GREY, ICON_FA_COMPACT_DISC);
        label(gui->font, 19, {753, 415}, COL_GREY, "Album", false);
        if (target("##credits", {884, 415}, 100, 46)) goNowArtist();
        label(gui->small_icon_font, 21, {847, 415}, COL_GREY, ICON_FA_USER);
        label(gui->font, 19, {865, 415}, COL_GREY, "Artist", false);
    }
}

void PlaybackScreen::drawSave(const PlayerModel::Snapshot &snap, ImVec2 heart) {
    bool save = target("##save", heart, 52, 52);
    bool savedHere = isSaved(snap.uri);
    if (Theme::aero()) Theme::bubble(heart, 24, savedHere);
    label(gui->small_icon_font, 24, heart, !Theme::aero() && savedHere ? COL_GREENV : COL_WHITE, ICON_FA_HEART);
    if (!save) return;
    if (snap.uri.empty()) {
        expanded = false;
        showExtra(Tab::SAVED);
    } else {
        toggleSaved({snap.name, snap.artist, snap.album, snap.uri, 0, snap.durationMs});
    }
}

void PlaybackScreen::drawExpanded(const PlayerModel::Snapshot &snap) {
    const bool aqua = Theme::aero();
    const bool idle = snap.durationMs == 0 && snap.artist.empty();
    const bool links = !idle && !snap.uri.empty() && snap.uri == nowLinks.uri;
    auto *dl = ImGui::GetWindowDrawList();
    if (aqua) {
        if (running(snap)) Frames::within(Frames::ANIMATION_MS);
        Theme::record({232, 281}, 188, coverArt(snap, &Cover::large), snap.positionMs);
    } else {
        const ImU32 top = expandedColor.at(pageTint(snap));
        const ImU32 base = mixColors(IM_COL32(0, 0, 0, 255), top, 0.13f);
        dl->AddRectFilledMultiColor({0, 0}, {960, 544}, top, top, base, base);
        drawArt({43, 92}, COVER_LARGE, coverArt(snap, &Cover::large), nullptr, 6.0f);
    }
    bool close = target("##collapse", {44, 40}, 72, 68);
    if (aqua) Theme::bubble({44, 40}, 29, false);
    label(gui->small_icon_font, 28, {44, 40}, COL_WHITE, ICON_FA_CHEVRON_DOWN);
    label(gui->log_font, 17, {480, 26}, COL_GREY, "NOW PLAYING");
    label(gui->font_bold, 22, {480, 51}, COL_WHITE, fitText(gui->font_bold, snap.album, 540));
    drawTimer({882, 38});

    std::string title = idle ? "Nothing playing" : snap.name;
    std::string artist = idle ? "Choose a playlist" : snap.artist;
    label(gui->font_bold, 36, {486, 141}, COL_WHITE, fitText(gui->font_bold, title, 304), false);
    bool album = links && (target("##cover", {232, 281}, 382, 382) ||
                           target("##title", {669, 141}, 366, 50));
    bool credits = false;
    const std::string note = notice(snap);
    if (note.empty()) {
        label(gui->font, 25, {486, 191}, aqua ? COL_WHITE : COL_GREY, fitText(gui->font, artist, 330), false);
        credits = links && target("##artist", {669, 191}, 366, 50);
    } else {
        dl->AddText(gui->font, 19, {486, 169}, IM_COL32(255, 216, 140, 255), note.c_str(), nullptr, 367);
    }
    drawSeek(snap);
    drawTransport(snap);
    if (remoteMode) {
        drawRemoteBar({486, 431}, 414);
    } else {
        drawSave(snap, {892, 158});
        auto action = [&](float x, const char *name, const char *icon, Tab next) {
            ImGui::SetCursorPos({x, 425});
            if (pillButton(name, {196, 60}, COL_CARD, COL_WHITE)) {
                expanded = false;
                showExtra(next);
            }
            label(gui->small_icon_font, 24, {x + 47, 455}, COL_WHITE, icon);
        };
        action(486, "     Queue", ICON_FA_LIST, Tab::QUEUE);
        action(704, "     Lyrics", ICON_FA_MICROPHONE, Tab::LYRICS);
    }
    if (close || album || credits) expanded = false;
    if (album) goNowAlbum();
    if (credits) goNowArtist();
}

void PlaybackScreen::drawTimer(ImVec2 c) {
    if (!sleepAtUs && !sleepEndOfTrack) return;
    std::string left = "end";
    if (sleepAtUs) {
        uint64_t now = sceKernelGetProcessTimeWide();
        left = std::to_string(sleepAtUs > now ? (sleepAtUs - now + 59999999ULL) / 60000000ULL : 0) + " min";
    }
    label(gui->small_icon_font, 18, {c.x - 30, c.y}, COL_GREENV, ICON_FA_MOON);
    label(gui->log_font, 17, {c.x + 9, c.y}, COL_WHITE, left);
}

void PlaybackScreen::drawRemoteBar(ImVec2 p, float width) {
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, {p.x + width, p.y + 38}, COL_CARD, 16);
    const auto &type = remote.deviceType;
    const char *icon = type == "SMARTPHONE" ? ICON_FA_MOBILE_ALT :
                       type == "TABLET" ? ICON_FA_TABLET_ALT :
                       type == "COMPUTER" || type == "CHROMEBOOK" ? ICON_FA_LAPTOP :
                       type == "TV" || type == "STB" || type == "CAST_VIDEO" ? ICON_FA_TV :
                       type == "GAME_CONSOLE" ? ICON_FA_GAMEPAD :
                       type == "AUTOMOBILE" ? ICON_FA_CAR :
                       type == "SPEAKER" || type == "CAST_AUDIO" || type == "AUDIO_DONGLE" ?
                       ICON_FA_VOLUME_UP : ICON_FA_BROADCAST_TOWER;
    label(gui->small_icon_font, 20, {p.x + 17, p.y + 19}, COL_GREENV, icon);
    label(gui->log_font, 17, {p.x + 33, p.y + 19}, COL_GREENV,
          fitText(gui->log_font, remote.deviceName, width - 134), false);
    ImGui::SetCursorPos({p.x + width - 94, p.y + 2});
    ImGui::PushFont(gui->log_font);
    if (pillButton("Play here##connect", {92, 34}, COL_GREENV, COL_DARK)) playHere();
    ImGui::PopFont();
}

void PlaybackScreen::drawSeek(const PlayerModel::Snapshot &snap) {
    const bool aqua = Theme::aero();
    const float y = expanded ? 244 : aqua ? 394 : 523;
    const float x = expanded ? 486 : aqua ? 69 : 355;
    const float w = expanded ? 414 : aqua ? 282 : 250;
    // A gamepad confirm has no pointer coordinate. Keep its focus on transport.
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    target("##scrub", {x + w / 2, y}, w, expanded ? 56 : aqua ? 42 : 36);
    ImGui::PopItemFlag();
    bool held = ImGui::IsItemActive() && ImGui::GetIO().MouseDown[0];
    if (held && snap.durationMs > 0) {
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
    auto *dl = ImGui::GetWindowDrawList();
    int ms = scrubbing ? static_cast<int>(scrubFrac * snap.durationMs) : snap.positionMs;
    float fraction = snap.durationMs ? std::clamp(static_cast<float>(ms) / snap.durationMs, 0.0f, 1.0f) : 0;
    float end = x + w * fraction;
    float h = aqua || held ? 4 : 2;
    if (aqua) dl->AddRectFilled({x - 3, y - 6}, {x + w + 3, y + 6}, IM_COL32(0, 40, 100, 203), 6);
    dl->AddRectFilled({x, y - h}, {x + w, y + h}, COL_TRACK, h);
    dl->AddRectFilled({x, y - h}, {end, y + h}, aqua || held ? COL_GREENV : COL_WHITE, h);
    if (aqua) {
        Theme::bubble({end, y}, held ? 14 : 11, true);
    } else if (held) {
        dl->AddCircleFilled({end, y}, 7, COL_WHITE);
    }
    float timeY = expanded ? y + 26 : y;
    float margin = expanded ? -18 : 30;
    label(gui->log_font, 17, {x - margin, timeY}, aqua ? COL_WHITE : COL_GREY, fmtTime(ms));
    label(gui->log_font, 17, {x + w + margin, timeY}, aqua ? COL_WHITE : COL_GREY, fmtTime(snap.durationMs));
}

void PlaybackScreen::drawTransport(const PlayerModel::Snapshot &snap) {
    const bool aqua = Theme::aero();
    const bool ready = gui->cspot_started;
    const bool large = expanded || aqua;
    const ImVec2 c = expanded ? ImVec2(693, 347) : aqua ? ImVec2(210, 461) : ImVec2(480, 482);
    auto control = [&](const char *id, const char *icon, int slot, bool on) {
        bool outer = slot == -2 || slot == 2;
        float offset = expanded ? 94 : aqua ? (outer ? 79 : 92) : 56;
        ImVec2 p(c.x + slot * offset, c.y);
        float side = expanded ? 72 : aqua && !outer ? 62 : 48;
        bool hit = target(id, p, side, side);
        ImU32 color = on ? COL_GREENV : outer ? COL_GREY : COL_WHITE;
        if (aqua) {
            Theme::bubble(p, side / 2 - (ImGui::IsItemActive() ? 4 : 1), on);
            color = COL_WHITE;
        }
        if (outer && remoteMode) color = COL_DIM;
        label(gui->small_icon_font, expanded ? 35 : aqua && !outer ? 29 : 23, p, color, icon);
        if (on && !aqua) ImGui::GetWindowDrawList()->AddCircleFilled({p.x, p.y + (large ? 24 : 17)}, 2, COL_GREENV);
        return hit;
    };
    if (control("##shuffle", ICON_FA_RANDOM, -2, !remoteMode && shuffleOn) &&
        ready && !remoteMode && !snap.loading) toggleShuffle(snap.uri);
    if (control("##prev", ICON_FA_STEP_BACKWARD, -1, false) && (ready || remoteMode)) previous(snap);
    float play = large ? 86 : 48;
    if (target("##play", c, play, play) && (ready || remoteMode)) togglePlay(snap);
    if (expanded && previousPage) {
        auto *ctx = ImGui::GetCurrentContext();
        bool pad = !ctx->NavDisableHighlight;
        auto *window = ImGui::GetCurrentWindow();
        ImGui::FocusWindow(window);
        ImGui::SetFocusID(ImGui::GetID("##play"), window);
        // ImGui ignores confirm when NavDisableHighlight is set. Arm Play
        // after a tap too, but keep the focus outline for pad input.
        ctx->NavDisableHighlight = false;
        ctx->NavDisableMouseHover = pad;
    }
    playGlyph(c, snap.paused, aqua, large);
    if (waiting(snap)) {
        Frames::within(Frames::ANIMATION_MS);
        float t = static_cast<float>(ImGui::GetTime()) * 6;
        auto *dl = ImGui::GetWindowDrawList();
        dl->PathArcTo(c, play / 2 + 1, t, t + 4.2f, 32);
        dl->PathStroke(COL_GREENV, false, 3);
    }
    if (control("##next", ICON_FA_STEP_FORWARD, 1, false) && (ready || remoteMode)) skipNext();
    if (control("##repeat", ICON_FA_REDO, 2, !remoteMode && repeatMode) && ready && !remoteMode) {
        repeatMode = (repeatMode + 1) % 3;
        sendRepeat(repeatMode);
    }
    if (repeatMode == 2 && !remoteMode) {
        ImVec2 r = ImGui::GetItemRectMax();
        float half = expanded ? 36 : 24;
        label(gui->font_bold, 16, {r.x - half, r.y - half}, aqua ? COL_WHITE : COL_GREENV, "1");
    }
}

// Anchor the live line near the center even when a previous line wraps.
// Drawing the timed window directly also keeps long verses from scrolling it.
void PlaybackScreen::drawTimedLyrics(const PlayerModel::Snapshot &snap, float width) {
    const bool aqua = Theme::aero();
    const int count = static_cast<int>(lyrics.lines.size());
    const int active = lyrics.active(snap.positionMs);
    if (running(snap) && active + 1 < count) {
        Frames::within(std::max(16, lyrics.lines[active + 1].startMs - snap.positionMs));
    }
    const float small = 28, large = aqua ? 39 : 34;
    auto *dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float bottom = ImGui::GetWindowPos().y + ImGui::GetWindowHeight();
    const float mid = origin.y + ImGui::GetContentRegionAvail().y * 0.46f;
    const float gap = aqua ? 20 : 16;

    // The next line glides to the middle and grows while the last one shrinks.
    // A seek to a line that was not on screen just shows it.
    const float NOWHERE = -10000;
    if (lyricY.size() != lyrics.lines.size()) {
        lyricY.assign(lyrics.lines.size(), NOWHERE);
        lyricLine = active;
    }
    bool moved = false;
    if (active != lyricLine) {
        lyricBefore = lyricLine;
        lyricLine = active;
        moved = active >= 0 && lyricY[active] != NOWHERE;
        if (moved) lyricMove.start();
    }
    const float t = moved ? 0.0f : lyricMove.at();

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
    std::vector<float> tops(lyricY.size(), NOWHERE);
    auto show = [&](int i, const Placed &line, float y) {
        tops[i] = y;
        if (y < origin.y || y + line.height > bottom) return false;
        const float glow = i == active ? t : i == lyricBefore ? 1 - t : 0;
        const ImU32 color = mixColors(aqua ? IM_COL32(213, 242, 255, 215) : COL_GREY,
                                      aqua ? COL_GREENV : COL_WHITE, glow);
        const float wrap = (width - 18) * line.size / large;
        if (aqua) dl->AddText(gui->font_bold, line.size, {origin.x + 9, y + 2}, IM_COL32(0, 10, 52, 220),
                              line.text.c_str(), nullptr, wrap);
        dl->AddText(gui->font_bold, line.size, {origin.x + 8, y}, color, line.text.c_str(), nullptr, wrap);
        return true;
    };

    const int anchor = std::max(0, active);
    const Placed live = place(anchor);
    float top = mid - live.height / 2;
    if (moved) lyricFrom = lyricY[active] - top;
    if (t < 1) top += lyricFrom * (1 - t);
    show(anchor, live, top);
    float y = top + live.height + gap;
    for (int i = anchor + 1; i < count; ++i) {
        const Placed line = place(i);
        if (!show(i, line, y)) break;
        y += line.height + gap;
    }
    y = top;
    for (int i = anchor - 1; i >= 0; --i) {
        const Placed line = place(i);
        y -= line.height + gap;
        if (!show(i, line, y)) break;
    }
    lyricY.swap(tops);
}
