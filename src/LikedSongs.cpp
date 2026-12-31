// PlaybackScreen, the hearts: which songs are in Liked Songs, those added and
// taken out here, and the list an earlier version kept on this Vita.
#include "PlaybackScreen.h"

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <Logger.h>

#include <algorithm>
#include <ctime>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "API.h"
#include "Font.h"
#include "Gui.h"
#include "ScreenUtil.h"
#include "Utils.h"
#include "Widgets.h"

namespace {
constexpr uint64_t RETRY_US = 60000000;
constexpr uint64_t EXIT_US = 2000000;
// Songs in one request.
constexpr size_t AT_ONCE = 50;
}  // namespace

// The memory card knows the list of the last run. Not on the thread of the
// lists, which the library waits for.
void PlaybackScreen::loadLikes() {
    gui->images.post([this] {
        gui->images.deliver([this, uris = Likes::sorted(loadTrackCache(LIKED_SONGS_URI))]() mutable {
            if (!uris.empty() && !likes.known()) likes.set(std::move(uris));
        });
    });
}

// Once per run, page by page, when nobody waits for something else.
void PlaybackScreen::readLikes() {
    if (likesRead || libraryState != LoadState::LOADED || namesLeft > 0 || local.loading || !gui->api.has_token() ||
        gui->net.busy() || sceKernelGetProcessTimeWide() < likesRetryAtUs || !network_up()) return;
    if (!likedPages) {
        likedPages = std::make_shared<LikedPages>();
        likedPages->began = sceKernelGetProcessTimeWide();
    }
    gui->net.post([this, pages = likedPages] {
        const ApiResult page = gui->api.get_liked_page(pages->next, SPOTIFY_LIKED_PAGE);
        if (!page.ok()) {
            CSPOT_LOG(error, "Liked Songs: HTTP %ld", page.status);
            gui->net.deliver([this] {
                likedPages.reset();
                likesRetryAtUs = sceKernelGetProcessTimeWide() + RETRY_US;
            });
            return;
        }
        const std::string next = parseLikedPage(page.body, &pages->items);
        const bool more = !next.empty() && next != pages->next && pages->items.size() < SPOTIFY_LIKED_LIMIT;
        pages->next = next;
        if (more) return;
        const std::vector<TrackRow> before = loadTrackCache(LIKED_SONGS_URI);
        std::vector<TrackRow> rows = rowsFromItems(pages->items, before);
        const bool changed = !sameRows(rows, before);
        gui->net.deliver([this, pages, changed, uris = Likes::sorted(rows), rows = std::move(rows)]() mutable {
            if (pages != likedPages) return;   // whoever opened the list was faster
            likedPages.reset();
            likedLacked |= likesArrived(&rows, std::move(uris), pages->began);
            Playlist &list = playlists[0];
            if (list.tracksState == LoadState::LOADING) return;
            list.tracks = std::move(rows);
            list.tracksState = LoadState::NONE;   // its titles may be missing
            list.fresh = true;
            if (openIndex == 0) viewDirty = true;
            likedLacked |= changed;
            keepLiked();
        });
    });
}

bool PlaybackScreen::likesArrived(std::vector<TrackRow> *rows, std::vector<std::string> uris, uint64_t began) {
    const bool lacked = likes.correct(rows, began);
    likes.set(std::move(uris));
    likesRead = true;
    return lacked;
}

void PlaybackScreen::keepLiked() {
    if (!likedLacked) return;
    likedLacked = false;
    gui->net.post([rows = playlists[0].tracks] { saveTrackCache(LIKED_SONGS_URI, rows); });
}

void PlaybackScreen::sayLikesWait() {
    gui->toast(webApi == WebApi::REFUSED ? "Spotify refused to show your library." :
               !network_up() ? "Your Liked Songs come with the Wi-Fi." : "Your Liked Songs are still on their way.");
}

void PlaybackScreen::like(const TrackRow &song) {
    if (!startsWith(song.uri, SPOTIFY_TRACK_HEADER)) return;
    if (!likes.known()) {
        sayLikesWait();
        return;
    }
    const bool on = !likes.has(song.uri);
    gui->toast(on ? "Added to Liked Songs." : "Removed from Liked Songs.");
    pressLikes({song}, on);
}

// The first one ends up on top.
void PlaybackScreen::pressLikes(const std::vector<TrackRow> &songs, bool on) {
    const int64_t now = time(nullptr);
    std::vector<TrackRow> leave;
    for (size_t i = 0; i < songs.size(); i++) {
        TrackRow song = songs[i];
        song.addedMs = (now - static_cast<int64_t>(i)) * 1000;
        if (likes.press(song, on)) leave.push_back(std::move(song));
    }
    while (!leave.empty()) {
        const auto from = leave.end() - static_cast<std::ptrdiff_t>(std::min(leave.size(), AT_ONCE));
        sendLikes({from, leave.end()}, on);
        leave.erase(from, leave.end());
    }
}

// Not on the thread of the lists: it may be reading thousands of titles.
void PlaybackScreen::sendLikes(const std::vector<TrackRow> &songs, bool on) {
    likesLeaving++;
    gui->images.post([this, songs, on] {
        std::vector<ListItem> items;
        for (const auto &song : songs) items.push_back({song.uri, song.addedMs});
        bool ok = false;
#ifdef SPOTIVITA_DEVKIT
        ok = likesAccepted;
#endif
        if (!ok) {
            const ApiResult answer = gui->api.set_liked(items, on);
            ok = answer.ok();
            CSPOT_LOG(info, "Liked Songs: %d songs %s, HTTP %ld", static_cast<int>(items.size()), on ? "in" : "out",
                      answer.status);
        }
        likesLeaving--;
        gui->images.deliver([this, songs, on, ok] { likesAnswered(songs, on, ok); });
    }, true);
}

void PlaybackScreen::finishLikes() {
    const uint64_t until = sceKernelGetProcessTimeWide() + EXIT_US;
    while (likesLeaving > 0 && sceKernelGetProcessTimeWide() < until) sceKernelDelayThread(10000);
}

void PlaybackScreen::likesAnswered(const std::vector<TrackRow> &songs, bool on, bool ok) {
    const uint64_t now = sceKernelGetProcessTimeWide();
    std::vector<TrackRow> again, done;
    size_t failed = 0;
    for (const auto &song : songs) {
        const auto outcome = likes.answer(song.uri, ok, now);
        if (outcome == Likes::Outcome::AGAIN) again.push_back(song);
        if (outcome == Likes::Outcome::FAILED) failed++;
        if (outcome == Likes::Outcome::DONE) done.push_back(song);
    }
    if (!again.empty()) sendLikes(again, !on);
    if (failed > 0) {
        gui->toast(std::string(failed > 1 ? "No answer: these songs were not " : "No answer: this song was not ") +
                   (on ? "added." : "removed."));
    }
    if (!ok) return;
    Playlist &list = playlists[0];
    if (list.fresh || !list.tracks.empty()) {
        Likes::change(&list.tracks, songs, on);
        if (openIndex == 0) viewDirty = true;
    }
    gui->net.post([songs, on] {
        std::vector<TrackRow> rows = loadTrackCache(LIKED_SONGS_URI);
        if (Likes::change(&rows, songs, on)) saveTrackCache(LIKED_SONGS_URI, rows);
    });
    if (on) dropSaved(done);
}

void PlaybackScreen::dropSaved(const std::vector<TrackRow> &songs) {
    const size_t before = saved.size();
    saved.erase(std::remove_if(saved.begin(), saved.end(), [&songs](const TrackRow &row) {
        return std::any_of(songs.begin(), songs.end(), [&row](const TrackRow &s) { return s.uri == row.uri; });
    }), saved.end());
    if (saved.size() == before) return;
    save(SAVED_FILE, trackTable(saved));
    if (saved.empty() && tab == Tab::SAVED) goBack();
}

void PlaybackScreen::drawSaved(const PlayerModel::Snapshot &snap, float width) {
    if (saved.empty()) {
        greyText("The heart adds a song to Liked Songs, on your account.");
        return;
    }
    ImGui::PushFont(gui->log_font);
    greyText("On this Vita alone. The heart now adds to Liked Songs, on your account.");
    ImGui::PopFont();
    const bool all = wideButton("Add them all to Liked Songs", width);
    int pick = -1, out = -1;
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(saved.size()), LIST_ROW_H + ImGui::GetStyle().ItemSpacing.y);
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const TrackRow &row = saved[i];
            const bool current = row.uri == snap.uri;
            const Art art = current && !remoteMode ? coverArt(snap, &Cover::mini) : songArt(row.uri, "");
            ImGui::PushID(i);
            if (listRow("##item", row.name.empty() ? "Song" : row.name, row.artist.empty() ? " " : row.artist,
                        width - 60, current ? COL_GREENV : COL_TEXT, gui->log_font, &art, gui->small_icon_font,
                        row.durationMs > 0 ? fmtTime(row.durationMs) : "")) pick = i;
            ImGui::SameLine();
            ImGui::PushFont(gui->small_icon_font);
            if (iconButton(ICON_FA_TIMES "##remove", {48, LIST_ROW_H}, COL_GREY, COL_CLEAR)) out = i;
            ImGui::PopFont();
            ImGui::PopID();
        }
    }
    // Only what the account says it has leaves this list: the memory card
    // tells of an earlier run, and a request may still fail.
    if (all && !likesRead) {
        sayLikesWait();
    } else if (all) {
        std::vector<TrackRow> there, others;
        for (const auto &row : saved) {
            if (!likes.has(row.uri)) others.push_back(row);
            else if (likes.settled(row.uri)) there.push_back(row);
        }
        gui->toast(there.size() == saved.size() ? "They are in Liked Songs already." : "Adding them to Liked Songs.");
        pressLikes(others, true);
        dropSaved(there);
    } else if (out >= 0) {
        dropSaved({saved[out]});
    } else if (pick >= 0 && gui->cspot_started) {
        std::vector<std::string> uris;
        queueNames.clear();
        for (const auto &row : saved) {
            uris.push_back(row.uri);
            queueNames[row.uri] = {row.name, row.artist, row.durationMs, ""};
        }
        playUris(std::move(uris), pick, false, "");
    }
}
