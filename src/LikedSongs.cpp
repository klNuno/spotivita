// PlaybackScreen, the hearts: which songs are in Liked Songs, those added and
// taken out here.
#include "PlaybackScreen.h"

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <Logger.h>

#include <ctime>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "API.h"
#include "Gui.h"
#include "ScreenUtil.h"
#include "Utils.h"

namespace {
constexpr uint64_t RETRY_US = 60000000;
constexpr uint64_t EXIT_US = 2000000;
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

void PlaybackScreen::like(TrackRow song) {
    if (!startsWith(song.uri, SPOTIFY_TRACK_HEADER)) return;
    if (!likes.known()) {
        gui->toast(webApi == WebApi::REFUSED ? "Spotify refused to show your library." :
                   !network_up() ? "Your Liked Songs come with the Wi-Fi." :
                   "Your Liked Songs are still on their way.");
        return;
    }
    const bool on = !likes.has(song.uri);
    gui->toast(on ? "Added to Liked Songs." : "Removed from Liked Songs.");
    song.addedMs = static_cast<int64_t>(time(nullptr)) * 1000;
    if (likes.press(song, on)) sendLike(song, on);
}

// Not on the thread of the lists: it may be reading thousands of titles.
void PlaybackScreen::sendLike(const TrackRow &song, bool on) {
    likesLeaving++;
    gui->images.post([this, song, on] {
        bool ok = false;
#ifdef SPOTIVITA_DEVKIT
        ok = likesAccepted;
#endif
        if (!ok) {
            const ApiResult answer = gui->api.set_liked({song.uri, song.addedMs}, on);
            ok = answer.ok();
            CSPOT_LOG(info, "Liked Songs: a song %s, HTTP %ld", on ? "in" : "out", answer.status);
        }
        likesLeaving--;
        gui->images.deliver([this, song, on, ok] { likeAnswered(song, on, ok); });
    }, true);
}

void PlaybackScreen::finishLikes() {
    const uint64_t until = sceKernelGetProcessTimeWide() + EXIT_US;
    while (likesLeaving > 0 && sceKernelGetProcessTimeWide() < until) sceKernelDelayThread(10000);
}

void PlaybackScreen::likeAnswered(const TrackRow &song, bool on, bool ok) {
    const auto outcome = likes.answer(song.uri, ok, sceKernelGetProcessTimeWide());
    if (outcome == Likes::Outcome::AGAIN) sendLike(song, !on);
    if (outcome == Likes::Outcome::FAILED) {
        gui->toast(on ? "No answer: this song was not added." : "No answer: this song was not removed.");
    }
    if (!ok) return;
    Playlist &list = playlists[0];
    if (list.fresh || !list.tracks.empty()) {
        Likes::change(&list.tracks, {song}, on);
        if (openIndex == 0) viewDirty = true;
    }
    gui->net.post([song, on] {
        std::vector<TrackRow> rows = loadTrackCache(LIKED_SONGS_URI);
        if (Likes::change(&rows, {song}, on)) saveTrackCache(LIKED_SONGS_URI, rows);
    });
}
