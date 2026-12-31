// PlaybackScreen, the queue: its page, and the songs that move in it or leave it.
#include "PlaybackScreen.h"

#include <imgui_vita2d/imgui_internal.h>

#include <algorithm>
#include <string>
#include "Font.h"
#include "Frames.h"
#include "Gui.h"
#include "Input.h"
#include "PlayQueue.h"
#include "Theme.h"
#include "Widgets.h"

namespace {
constexpr float MORE_W = 40, HANDLE_W = 44;
// A finger this close to an end of the page scrolls it, in pixels, faster and faster.
constexpr float EDGE = 50, EDGE_SPEED = 900;

void drawHandle(ImVec2 center, ImU32 color) {
    for (float dy : {-6.0f, 0.0f, 6.0f}) {
        ImGui::GetWindowDrawList()->AddRectFilled({center.x - 9, center.y + dy - 1}, {center.x + 9, center.y + dy + 1},
                                                  color, 1);
    }
}
}  // namespace

bool PlaybackScreen::toCome(int row) const {
    return row > static_cast<int>(queueAt) && row < static_cast<int>(queueUris.size());
}

void PlaybackScreen::carrySong(int row) {
    if (!toCome(row) || carry.asked) return;
    carry = {};
    carry.from = carry.to = row;
    carry.uri = queueUris[row];
    carry.sent = queueSent;
    carry.focus = !ImGui::GetCurrentContext()->NavDisableHighlight;
}

// To `to`, or out of the queue. The player holds a part of it and knows what
// plays already: it says where the song went.
void PlaybackScreen::editQueue(int from, int to) {
    if (!toCome(from) || carry.asked) return;
    const int next = static_cast<int>(queueNext), first = static_cast<int>(queueFrom);
    const int held = from < next ? from - first : -1, wanted = to >= 0 && to < next ? to - first : -1;
    if (held < 0 && wanted < 0) {
        carry = {};
        queueEdited(from, to);
        return;
    }
    if (carry.from < 0) carry.from = carry.to = from;
    carry.finger = false;
    carry.asked = true;
    const std::string uri = queueUris[from];
    gui->editQueueCallback(uri, held, wanted, [this, uri, from, to, wanted, sent = queueSent](int index) {
        gui->net.deliver([this, uri, from, to, wanted, sent, index] {
            carry = {};
            if (sent != queueSent) return;   // another list took its place
            // Songs added or taken out meanwhile moved the others.
            const size_t now = closest(queueUris, uri, from);
            if (index < 0 || now == queueUris.size()) gui->toast("The queue moved on. Try again.");
            else queueEdited(static_cast<int>(now), std::min(wanted < 0 ? to : static_cast<int>(queueFrom) + index,
                                                             static_cast<int>(queueUris.size()) - 1));
        });
    });
}

void PlaybackScreen::queueEdited(int from, int to) {
    const int next = static_cast<int>(queueNext);
    if (to < 0) {
        if (!originalOrder.empty()) {
            const size_t at = closest(originalOrder, queueUris[from], from);
            if (at < originalOrder.size()) originalOrder.erase(originalOrder.begin() + static_cast<std::ptrdiff_t>(at));
        }
        queueUris.erase(queueUris.begin() + from);
    } else {
        moveSong(&queueUris, from, to);
    }
    if (from < next && (to < 0 || to >= next)) queueNext--;
    else if (from >= next && to >= 0 && to < next) queueNext++;
    nextCoverAfter.clear();   // another song may come next
}

// The song carried follows the finger, or the pad.
void PlaybackScreen::moveCarried(ImVec2 top, float step) {
    if (carry.from < 0 || carry.asked) return;
    if (carry.sent != queueSent || !toCome(carry.from) || queueUris[carry.from] != carry.uri) {
        carry = {};   // it plays, or it is not there any more
        return;
    }
    auto *window = ImGui::GetCurrentWindow();
    auto *ctx = ImGui::GetCurrentContext();
    const float upper = window->InnerRect.Min.y, lower = window->InnerRect.Max.y;
    const int before = carry.to;
    if (carry.finger) {
        const ImGuiIO &io = ImGui::GetIO();
        if (!io.MouseDown[0]) return;
        const float y = io.MousePos.y;
        carry.to = static_cast<int>((y - carry.grab + LIST_ROW_H / 2 - top.y) / step);
        const float past = y < upper + EDGE ? y - upper - EDGE : y > lower - EDGE ? y - lower + EDGE : 0;
        if (past != 0) {
            const float by = std::clamp(past / EDGE, -1.0f, 1.0f) * EDGE_SPEED * std::min(io.DeltaTime, 0.05f);
            ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + by, 0.0f, ImGui::GetScrollMaxY()));
            Frames::within(Frames::ANIMATION_MS);
        }
    } else if (ctx->NavMoveRequest) {
        carry.to += ctx->NavMoveDir == ImGuiDir_Down ? 1 : ctx->NavMoveDir == ImGuiDir_Up ? -1 : 0;
        ImGui::NavMoveRequestCancel();
    }
    carry.to = std::clamp(carry.to, static_cast<int>(queueAt) + 1, static_cast<int>(queueUris.size()) - 1);
    if (carry.to == before) return;
    Frames::within(0);
    if (carry.finger) return;
    carry.focus = true;
    const float y = top.y + step * static_cast<float>(carry.to), end = y + LIST_ROW_H;
    if (y < upper) ImGui::SetScrollY(ImGui::GetScrollY() + y - upper);
    else if (end > lower) ImGui::SetScrollY(ImGui::GetScrollY() + end - lower);
}

// The song `i` of the queue, at `place` on the page. True when it was tapped.
bool PlaybackScreen::drawQueued(int place, int i, const PlayerModel::Snapshot &snap, float width) {
    const std::string uri = queueUris[i];
    auto it = queueNames.find(uri);
    const SongInfo song = it != queueNames.end() ? it->second : SongInfo();
    const std::string name = song.name.empty() ? "Track " + std::to_string(i + 1) : song.name;
    const bool current = uri == snap.uri && (!inQueue() || i == static_cast<int>(queueAt));
    const bool carried = i == carry.from;
    const Art art = current && !remoteMode ? coverArt(snap, &Cover::mini) : songArt(uri, song.imageUrl);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (carried) {
        ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + width, p.y + LIST_ROW_H}, COL_CARD, 6);
    }
    ImGui::PushID(place);
    const bool tapped = listRow("##item", name, song.artist.empty() ? " " : song.artist, width - MORE_W - HANDLE_W,
                                current ? COL_GREENV : COL_TEXT, gui->log_font, &art, gui->small_icon_font,
                                song.durationMs > 0 ? fmtTime(song.durationMs) : "");
    bool focused = ImGui::IsItemFocused();
    if (carried && carry.focus) {
        // The D-pad stays on the song it moves.
        auto *window = ImGui::GetCurrentWindow();
        ImRect at = window->DC.LastItemRect;
        at.Translate({-window->Pos.x, -window->Pos.y});
        ImGui::SetFocusID(window->DC.LastItemId, window);
        window->NavRectRel[ImGuiNavLayer_Main] = at;
        ImGui::GetCurrentContext()->NavDisableHighlight = false;
        carry.focus = false;
    }
    ImGui::SameLine(0, 0);
    const bool more = moreButton("");
    focused |= ImGui::IsItemFocused();
    ImGui::PopID();
    if ((focused || more) && carry.from < 0) {
        auto open = [this, i, uri, name, song] {
            openTrackMenu(uri, name, song.artist, song.durationMs, Link(), {});
            menu.queueRow = toCome(i) ? i : -1;
        };
        if (more) open();
        if (focused) focusedMenu = open;
    }
    ImGui::SameLine(0, 0);
    if (!toCome(i)) {
        ImGui::Dummy({HANDLE_W, LIST_ROW_H});
        return tapped;
    }
    // Only for a finger: the pad moves a song from its menu.
    ImGui::PushID(i);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    ImGui::InvisibleButton("##handle", {HANDLE_W, LIST_ROW_H});
    ImGui::PopItemFlag();
    ImGui::PopID();
    if (ImGui::IsItemActivated() && !carry.asked) {
        carrySong(i);
        Input::keep_touch();
        carry.finger = true;
        carry.focus = false;
        carry.grab = ImGui::GetIO().MousePos.y - p.y;
    }
    if (carry.finger && i == carry.from) carry.held = ImGui::IsItemActive() && ImGui::GetIO().MouseDown[0];
    drawHandle({p.x + width - HANDLE_W / 2, p.y + LIST_ROW_H / 2}, carried ? COL_TEXT : COL_GREY);
    return tapped;
}

void PlaybackScreen::drawQueue(const PlayerModel::Snapshot &snap, float width) {
    const int count = static_cast<int>(queueUris.size());
    if (count == 0) {
        greyText("Start a playlist on this Vita to see the queue.");
        return;
    }
    const float step = LIST_ROW_H + ImGui::GetStyle().ItemSpacing.y;
    ImGui::PushFont(gui->log_font);
    greyText(carry.from >= 0 && !carry.finger && !carry.asked
                 ? "Tap its new place, or bring it there with up and down."
                 : std::to_string(count) + (count == 1 ? " song" : " songs") + " on this Vita");
    ImGui::PopFont();
    const ImVec2 top = ImGui::GetCursorScreenPos();
    moveCarried(top, step);
    const int from = carry.from, to = carry.to;
    const bool floats = carry.finger;
    carry.held = false;
    int pick = -1;
    ImGuiListClipper clipper;
    clipper.Begin(count, step);
    while (clipper.Step()) {
        for (int place = clipper.DisplayStart; place < clipper.DisplayEnd; ++place) {
            const int i = from < 0 ? place : songAt(place, from, to);
            if (floats && i == from) ImGui::Dummy({width, LIST_ROW_H});
            else if (drawQueued(place, i, snap, width)) pick = place;
        }
    }
    if (floats && carry.from == from) {
        // Under the finger, over the others.
        const ImVec2 end = ImGui::GetCursorScreenPos();
        const float first = top.y + step * static_cast<float>(queueAt + 1);
        const float last = top.y + step * static_cast<float>(count - 1);
        const float y = std::clamp(ImGui::GetIO().MousePos.y - carry.grab, first, last);
        ImGui::SetCursorScreenPos({top.x, ImGui::GetIO().MouseDown[0] ? y : top.y + step * static_cast<float>(to)});
        drawQueued(to, from, snap, width);
        ImGui::SetCursorScreenPos(end);
        if (!carry.held) editQueue(from, to);
        return;
    }
    if (pick < 0 || carry.asked) return;
    if (from >= 0) {
        const int place = std::max(pick, static_cast<int>(queueAt) + 1);
        carry.to = place;
        editQueue(from, place);
    } else if (gui->cspot_started) {
        sendWindow(pick);
    }
}
