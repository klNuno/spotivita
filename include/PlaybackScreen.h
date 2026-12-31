#pragma once

#include <imgui_vita2d/imgui.h>
#include "Render.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "Frames.h"
#include "Screen.h"
#include "PlayerModel.h"
#include "Lyrics.h"
#include "Picture.h"
#include "ConnectWatch.h"
#include "RemotePresses.h"
#include "Catalog.h"
#include "Equalizer.h"
#include "Headphones.h"
#include "Likes.h"
#include "Thumbs.h"
#include "SongCovers.h"
#include "TrackLists.h"
#include "Widgets.h"

enum class LoadState { NONE, LOADING, LOADED, FAILED };

// Track orders of the sort menu, in menu order.
enum TrackSort { SORT_CUSTOM, SORT_TITLE, SORT_ARTIST, SORT_ALBUM, SORT_ADDED, SORT_DURATION,
                 SORT_COUNT };

// A track list: a library playlist, Liked Songs, or an album or playlist
// opened from search or an artist page (external: kept for this run only).
struct Playlist {
    std::string name;
    std::string uri;      // spotify:playlist:<id>, spotify:album:<id>, or LIKED_SONGS_URI
    int folder = -1;      // index into folders, -1 = library root
    int length = 0;       // track count from the rootlist, 0 if unknown
    std::vector<TrackRow> tracks;
    LoadState tracksState = LoadState::NONE;
    bool fresh = false;   // track list fetched from Spotify this run
    int sort = SORT_CUSTOM;
    bool sortDesc = false;
    std::string filter;   // matched on title, artist and album
    bool external = false;
    // Header of an external list: cover, "Album, 2001" or "By Spotify", and
    // the album's artists.
    std::string imageUrl;
    std::string subtitle;
    std::vector<Link> artists;
    // Whether imageUrl is settled. Spotify sends the pictures people chose;
    // the others are made of the covers of the first songs (Mosaic.h).
    struct {
        bool known = false, own = false, asking = false;
        uint64_t askedAtUs = 0, retryAtUs = 0;
        int failures = 0;
        int waitedMs = 0;     // until it was known
    } picture;
};

// A folder of the Spotify library: the rootlist brackets its playlists with
// spotify:start-group:<id>:<name> and spotify:end-group:<id>.
struct Folder {
    std::string id;
    std::string name;
    int parent = -1;      // -1 = library root
};

// One library row, in rootlist order.
struct LibraryEntry {
    bool isFolder;
    int index;            // into folders or playlists
};

// Metadata of the track another device plays (the cluster carries only its
// URI when the device is a Spotify Connect speaker).
struct RemoteTrack {
    std::string uri, name, artist, album, imageUrl;
    int durationMs = 0;
    bool settled = false;    // the answer came, whatever it says
    int failures = 0;
    uint64_t retryAtUs = 0;  // 0: not after a failure
};

// A page opened over the library or the search results; back pops it.
struct Page {
    enum Kind { LIST, ARTIST, SECTION };
    Kind kind = LIST;
    std::string uri;      // the list, or the artist
    int section = 0;      // SECTION: the ArtistSection shown whole
};

struct ArtistView {
    ArtistInfo info;
    LoadState state = LoadState::NONE;
    bool loadingMore[AS_COUNT] = {};
    bool paged[AS_COUNT] = {};   // the section came from its own query
};

// A track's album and artists: the track menu, and the links of the track
// the now-playing pane shows.
struct TrackLinks {
    std::string uri, name, artist;
    Link album;
    std::vector<Link> artists;
    LoadState state = LoadState::NONE;
    int durationMs = 0;
    int queueRow = -1;    // its place in the queue when it is to come
};

// Everything here runs on the GUI thread. Network work is posted to
// gui->net and its results come back as closures drained between frames, so no
// member is ever touched by two threads.
class PlaybackScreen: public Screen {
 public:
    explicit PlaybackScreen(GUI *gui);
    ~PlaybackScreen();
    void draw() override;
    std::string debugState() override;
    bool debugCommand(const std::string &cmd, const std::string &arg) override;

    // Called by the GUI loop between frames: starts a cover fetch when the
    // track changed.
    void tick();
    // The part of tick() that also runs while the app is in the background:
    // the next part of a long queue, the sleep timer.
    void tickPlayback();
    // Before the app closes: a heart just pressed gets a moment to reach Spotify.
    void finishLikes();

 private:
    enum class Tab { LIBRARY, SEARCH, LOG, SETTINGS, QUEUE, LYRICS, SAVED, EQUALIZER };
    // Settings and the pages it opens.
    static bool inSettings(Tab t) { return t == Tab::SETTINGS || t == Tab::LOG || t == Tab::EQUALIZER; }
#ifdef SPOTIVITA_DEVKIT
    void seedCatalog();
    bool seedShowcase(size_t now);
#endif
    void drawExtras(const PlayerModel::Snapshot &snap, float width);
    void showExtra(Tab next);
    // Liked Songs, for the hearts (LikedSongs.cpp).
    void loadLikes();
    void readLikes();
    // The list asked for at `began`, brought up to date with the hearts pressed
    // since. True if it was not.
    bool likesArrived(std::vector<TrackRow> *rows, std::vector<std::string> uris, uint64_t began);
    void keepLiked();
    void like(const TrackRow &song);
    void sayLikesWait();
    void pressLikes(const std::vector<TrackRow> &songs, bool on);
    void sendLikes(const std::vector<TrackRow> &songs, bool on);
    void likesAnswered(const std::vector<TrackRow> &songs, bool on, bool ok);
    Likes likes;
    struct LikedPages {
        std::string next;
        std::vector<ListItem> items;
        uint64_t began = 0;
    };
    std::shared_ptr<LikedPages> likedPages;   // on their way, one page after another
    bool likesRead = false;        // from Spotify, in this run
    bool likedLacked = false;      // the file of Liked Songs lacks a heart
    std::atomic<int> likesLeaving{0};   // requests on their way
    uint64_t likesRetryAtUs = 0;
#ifdef SPOTIVITA_DEVKIT
    std::atomic<bool> likesAccepted{false};   // as if Spotify had answered yes
#endif
    // The songs an earlier version kept on this Vita.
    void drawSaved(const PlayerModel::Snapshot &snap, float width);
    void dropSaved(const std::vector<TrackRow> &songs);
    // Home: what was played last, here or elsewhere (Home.cpp). A name for those
    // the library lacks.
    struct HomeItem {
        std::string uri;
        uint32_t at = 0;
        std::string name, imageUrl, subtitle;
        bool nameless = false;     // Spotify does not know it
    };
    static constexpr char HOME_FILE[] = "ux0:data/cspot/home.tsv";
    static CatalogItem itemOf(const HomeItem &item);
    void loadHome();
    void refreshHome();
    void nameHome();
    void playedLast(const std::vector<Played> &lists);
    void rememberPlayed(const std::string &context);
    void keepHome();
    std::vector<HomeItem> recent;
    bool homeBusy = false;
    uint64_t homeAtUs = 0;         // of the next look at what was played
    uint64_t homeNamesAtUs = 0;    // of the next try at the names
    void drawTimedLyrics(const PlayerModel::Snapshot &snap, float width);
    void loadLyrics(const std::string &uri);
    std::vector<TrackRow> saved;
    struct SongInfo {
        std::string name, artist;
        int durationMs = 0;
        std::string imageUrl;
    };
    std::map<std::string, SongInfo> queueNames;
    bool homeTiles = true;
    ImGuiID previousPage = 0;
    bool expanded = false;
    Tab returnTab = Tab::LIBRARY;
    Lyrics lyrics;
    std::string lyricsUri;
    LoadState lyricsState = LoadState::NONE;
    long lyricsStatus = 0;

    void drawExpanded(const PlayerModel::Snapshot& snap);
    void pressHeart(const PlayerModel::Snapshot& snap);
    void drawDesktop(const PlayerModel::Snapshot& snap);
    void drawAero(const PlayerModel::Snapshot& snap);
    void drawAeroSong(const PlayerModel::Snapshot& snap, float open);
    void drawAeroNote(const std::string &note, ImVec2 at, float width);
    void drawDock(const PlayerModel::Snapshot& snap);
    void drawSong(const PlayerModel::Snapshot& snap);
    void drawSeek(const PlayerModel::Snapshot& snap);
    // Follows a finger along a seek bar, and seeks where it lifts. Returns the
    // position to show.
    int scrub(const PlayerModel::Snapshot& snap, float x, float w, float y, float height, bool *held);
    enum class Control { SHUFFLE, PREVIOUS, PLAY, NEXT, REPEAT };
    void press(Control control, const PlayerModel::Snapshot& snap);
    void swipeSong(ImVec2 a, ImVec2 b, const PlayerModel::Snapshot& snap);
    void focusPlay();
    std::string timerLeft() const;
    void drawTimer(ImVec2 center, ImU32 icon = COL_GREENV, ImU32 text = COL_TEXT);
    void navigate(Tab next);
    void drawTransport(const PlayerModel::Snapshot& snap);
    void drawBrowse(const PlayerModel::Snapshot& snap);
    void drawLibrary(const PlayerModel::Snapshot& snap, float avail);
    void drawPlaylist(const PlayerModel::Snapshot& snap, float avail);
    void drawSearch(const PlayerModel::Snapshot& snap, float avail);
    void drawLog(float avail);
    bool drawBackHeader(const std::string &title, float avail);
    void drawSettings(float avail);
    void drawSleepTimer(float avail);
    void drawEqualizer(float avail);
    void drawBand(int band, int8_t *level, float width);
    void setBands(const Equalizer::Levels &levels);
    void keepBands();
    int heldBand = -1;             // the one that follows a finger
    uint64_t keepBandsAtUs = 0;    // when the bands go to the card
    void drawPlaylistActions(Playlist &pl, const PlayerModel::Snapshot& snap, float avail);
    void drawFastScroll(const Playlist &pl, float y0, float step);
    void drawListHeader(Playlist *list, const PlayerModel::Snapshot &snap, float avail);
    void drawSearchAll(const std::string &playing, float avail);
    void drawSearchKind(int kind, const std::string &playing, float avail);
    void drawArtist(const std::string &uri, const std::string &playing, float avail);
    void drawSection(const std::string &uri, int section, const std::string &playing, float avail);
    // A search or artist-page row with its cover; tracks get a menu button.
    // True when the row itself was tapped.
    bool drawItem(const CatalogItem &it, const std::string &id, float width, bool current);
    // The three-dot button at the end of a track row.
    bool moreButton(const std::string &id);
    void drawTrackMenu();
    // Debug server: the catalog part of the state (JSON members, no braces)
    // and its commands.
    std::string browseState();
    bool browseCommand(const std::string &cmd, const std::string &arg);

    // Previous restarts the track past its first seconds, like Spotify.
    void previous(const PlayerModel::Snapshot& snap);
    void togglePlay(const PlayerModel::Snapshot& snap);
    void skipNext();
    // Pops the page shown, then leaves the open folder. False at the top.
    bool goBack();

    // Navigation. Library and Search each keep a stack of pages; the other
    // tabs open pages in the library.
    std::vector<Page> *pageStack();
    const Page *topPage();
    void pushPage(const Page &page);
    void clearPages(int which);
    // Points openIndex at the list the top page shows and starts what the
    // page still needs to load.
    void syncOpen();
    void openList(const std::string &uri, const std::string &name = "",
                  const std::string &imageUrl = "", const std::string &subtitle = "");
    void openArtist(const std::string &uri);
    void openSection(const std::string &artistUri, int section);
    void openItem(const CatalogItem &it);
    void openTrackMenu(const std::string &uri, const std::string &name, const std::string &artist,
                       int durationMs, const Link &album, const std::vector<Link> &links);
    void addToQueue(const TrackLinks &song);
    void askQueue(const std::string &uri, const SongInfo &info);
    // The player put it at `index` of the tracks last sent, see addToQueueCallback.
    void queueTook(const std::string &uri, const SongInfo &info, int index);
    void drawQueue(const PlayerModel::Snapshot &snap, float width);
    bool drawQueued(int place, int i, const PlayerModel::Snapshot &snap, float width);
    // Whether the song at this place of the queue is still to come.
    bool toCome(int row) const;
    void carrySong(int row);
    void moveCarried(ImVec2 top, float step);
    // Moves a song to come to another place, or takes it out when to is -1.
    void editQueue(int from, int to);
    void queueEdited(int from, int to);
    // A song on its way to another place. The queue changes where it lands.
    struct Carry {
        int from = -1, to = -1;    // places in the queue, -1: none
        std::string uri;
        unsigned sent = 0;         // queueSent when it left
        bool finger = false;       // it follows one, held by its handle
        bool held = false;         // still, this frame
        float grab = 0;            // where on the row
        bool asked = false;        // it landed: the player has to agree
        bool focus = false;        // the D-pad goes with it
    } carry;
    void goNowAlbum();
    void goNowArtist();

    // Swaps in a fresh library, keeping loaded tracks and the open view.
    void setLibrary(std::vector<Folder> f, std::vector<Playlist> p,
                    std::vector<LibraryEntry> o);

    // Network actions (post jobs to the worker).
    void save(const char *path, std::string data);
    void loadLibrary();
    void openPlaylist(int index);
    // Fetches the track list and the missing titles of playlists[index].
    void ensureTracks(int index);
    void cancelTrackLoads();
    // Drops the oldest external lists no page shows once there are too many.
    void pruneExternal();
    void startSearch(const std::string& query);
    void loadSearch(int kind, int offset);
    void activateSearch(int kind, size_t index);
    void loadArtist(const std::string &uri);
    // The whole section from its own query (the overview has the first ten),
    // or its next page.
    void loadReleases(const std::string &uri, int section);
    void fetchLinks(const std::string &uri);
    void fetchCover(const std::string& url);
    void prepareNextCover();

    // Open playlist: view = its rows after filter and sort.
    void buildView();
    void setSort(int mode);
    // Plays the view from row (SIZE_MAX: first row, or a random one when
    // shuffling). Shuffle plays the whole list in random order.
    void playView(size_t row, bool shuffle);
    // Plays the tracks among items from items[index], the same way.
    void playItems(const std::vector<CatalogItem> &items, size_t index, const std::string &context,
                   bool shuffle);
    void playUris(std::vector<std::string> uris, size_t row, bool shuffle, const std::string &context);
    // Plays queueUris[start] from a window of QUEUE_MAX tracks around it; the
    // rest follows through continueQueue().
    void sendWindow(size_t start, bool reorder = false);
    void continueQueue();
    // Whether queueUris[queueAt] is the song playing.
    bool inQueue() const { return queueAt < queueUris.size() && queueUris[queueAt] == local.uri; }
    void locateCurrent(const PlayerModel::Snapshot& snap);
    // Spotify Connect. Only one device of the account plays: the one started
    // last wins and the other pauses. While another device is active and this
    // one is not playing, its track fills the now-playing pane and the
    // transport drives it.
    void tickConnect(const PlayerModel::Snapshot& local);
    bool otherActive() const;
    bool remoteShown(const PlayerModel::Snapshot& local) const;
    PlayerModel::Snapshot remoteSnapshot() const;
    void remoteCommand(const std::string &endpoint, int64_t valueMs = -1);
    void fetchRemoteTrack(const std::string &uri);
    void playHere();
    void drawRemoteBar(ImVec2 origin, float width);
    void sendSeek(int ms);
    // Plays the song shown from there, on the device that has it.
    void playFrom(int ms, const PlayerModel::Snapshot &snap);
    void lookAtHeadphones();
    void toggleShuffle(const std::string &uri);
    void sendRepeat(int mode);
    void reportPlayerError(long status);

    // Cover art, one texture per size it is drawn at: the expanded player, the
    // now-playing pane or the Aero disc, and the mini player or a row.
    static constexpr int COVER_LARGE = 378, COVER_PANE = 214, COVER_MINI = 58;
    struct Cover {
        vita2d_texture *large = nullptr, *pane = nullptr, *mini = nullptr;
        ImU32 tint = 0;            // behind the expanded player and the lyrics
    };
    struct CoverImages {
        Picture large, pane, mini;
        Color tint;
    };
    static CoverImages coverImages(const std::string &file);
    static Cover upload(const CoverImages &images);
    static void release(Cover *old);
    // The cover of the track shown, at one of its sizes.
    Art coverArt(const PlayerModel::Snapshot &snap, vita2d_texture *Cover::*size) const;
    // The song shown may have a cover this console does not know yet.
    bool coverUnknown() const;
    // Any other picture, no bigger than side pixels. waitedMs: already spent
    // on finding out its address.
    Art pictureArt(const std::string &url, int side, Blank blank, int waitedMs = 0);
    Art songArt(const std::string &uri, const std::string &url);
    Art listArt(Playlist *list, int side);
    void askPicture(Playlist *list);
    SongCovers songCovers;
    // Colour of the cover of the track shown; the last one while it loads.
    ImU32 pageTint(const PlayerModel::Snapshot &snap) const;
    // Colour at the top of the page shown, COL_DARK for none.
    ImU32 headerTint(const PlayerModel::Snapshot &snap);
    Cover cover;
    Cover oldCover;   // of the song before, until the next one has faded in over it
    static constexpr int COVER_HOLD_MS = 400;
    bool coverLoaded = false;
    std::string coverUrl;          // url of the cover shown or being fetched
    std::string coverOf;           // uri of its track
    std::string nextCoverAfter;    // uri of the track whose successor has its cover
    uint64_t coverAskedAtUs = 0, coverChangedAtUs = 0, coverRetryAtUs = 0;
    int coverFailures = 0;
    ImU32 lastTint = 0;
    Frames::Transition coverIn{260};

    // Changes of view fade in and rise a little, without delaying a tap: the
    // touch targets are in place from the first frame.
    Frames::Transition viewIn{180}, pageIn{140};
    bool viewExpanded = false;
    FadingColor headerColor, expandedColor;
    float pageScroll = 0.0f;       // of the page shown, in the last frame

    // Timed lyrics: the line sung glides to the middle from where it was.
    Frames::Transition lyricMove{280};
    int lyricLine = -1;            // active line, and the one before it
    int lyricBefore = -1;
    float lyricFrom = 0.0f;        // how far below the middle its line came from
    std::vector<float> lyricY;     // top of each line in the last frame
    // A finger or the pad moves them away from the line sung, for a while.
    Frames::Transition lyricGlide{280};
    int lyricMiddle = 0;           // the line in the middle
    bool lyricHeld = false;        // lyricFrom away from it, and it stays there
    int lyricFocus = -1;           // the one the pad is on
    uint64_t lyricAwayUs = 0;      // until then

    // Library. playlists[0] is always Liked Songs; external lists follow the
    // library's.
    std::vector<Playlist> playlists;
    std::vector<Folder> folders;
    std::vector<LibraryEntry> order;
    LoadState libraryState = LoadState::NONE;
    std::string libraryError;
    bool libraryRefreshed = false;  // the cached library was refreshed this run
    bool libraryUnsaved = false;    // pictures found since the last save
    // The Web API token, asked for once cspot runs and again after a failure.
    void signInWebApi();
    enum class WebApi { WAITING, ASKING, FAILED, REFUSED };
    WebApi webApi = WebApi::WAITING;
    int webApiFailures = 0;
    uint64_t webApiRetryAtUs = 0;
    int namesLeft = 0;             // names still being resolved (spinner)
    int openFolder = -1;           // folder shown by the library, -1 = root
    int openIndex = -1;            // list the top page shows, else -1 (syncOpen)
    // Page stacks: 0 over the library's folder view, 1 over the search results.
    std::vector<Page> pages[2];
    std::map<std::string, ArtistView> artists;
    ThumbCache thumbs;
    // Bumped to cancel an in-flight job: a job compares its captured value with
    // the live one before each request and before delivering.
    std::atomic<int> libraryGen{0};
    std::atomic<int> tracksGen{0};

    // Open playlist view (indices into its tracks) and what it was built from.
    std::vector<uint32_t> view;
    int viewOf = -1;
    bool viewDirty = true;
    int viewMissing = 0;           // rows still without a title
    int64_t viewTotalMs = 0;
    int scrollToRow = -1;          // view row to center on the next frame
    bool fastScroll = false;       // the open list shows the fast-scroll thumb
    float thumbGrab = 0.0f;        // finger offset inside the thumb
    bool popupOpen = false;        // circle closes the menu, not the page
    float lastScrollY = 0.0f;      // of the open list, for the debug state

    // Sort choices per playlist URI, saved in ux0:data/cspot/sorts.json.
    std::map<std::string, std::pair<int, bool>> sortPrefs;

    // The list playing, in play order. cspot holds a window of it; the rest
    // is sent as each window ends.
    std::string queueContext;
    std::vector<std::string> queueUris, originalOrder;
    size_t queueNext = 0;          // first index not sent to cspot yet
    size_t queueFrom = 0;          // the first one of the window it holds
    unsigned queueSent = 0;        // windows sent so far
    size_t queueAt = 0;            // where the song playing is, see inQueue()
    unsigned queueHeard = 0;       // it was found for this start
    unsigned int shuffleSeed = 1;  // rand_r state: cspot's thread uses rand()

    // Last cluster from ConnectWatch (a tap on the remote transport edits it
    // until the next one) and the metadata of the track it names.
    ConnectState remote;
    unsigned connectVersion = 0;
    // This Vita's player, brought up to date before each frame.
    PlayerModel::Snapshot local;
    RemoteTrack remoteTrack;
    RemotePresses presses;         // for the other device, on their way
    bool remoteMode = false;       // the pane shows the other device this frame
    // Who started playing last, in process time: another device (a cluster
    // named it active and playing) or this Vita (its player left pause).
    std::string otherPlayingId;
    uint64_t remoteStartUs = 0;
    uint64_t localStartUs = 0;
    bool localWasPlaying = false;
    uint64_t handledRemoteStart = 0;   // takeover already paused this Vita
    uint64_t handledLocalStart = 0;    // the other device was already paused

    int volumeTold = -1;
    HeadphoneWatch headphones;
    int audioDevices = 0;
    uint64_t headphonesAtUs = 0;   // of the last look
    // Sleep timer: pause at sleepAtUs (process time), when the track named
    // sleepTrack ends, or with the last song of the list, whatever repeat says.
    enum class Sleep { OFF, TIME, SONG, LIST };
    bool sleepWhen(Sleep what, int minutes = 0);
    Sleep sleep = Sleep::OFF;
    uint64_t sleepAtUs = 0;
    std::string sleepTrack;

    // Search: four categories, each fetched and paged on its own.
    std::string searchQuery;
    ItemList searchLists[SEARCH_KINDS];
    LoadState searchStates[SEARCH_KINDS] = {};
    bool searchMore[SEARCH_KINDS] = {};   // a next page is loading
    int searchChip = -1;           // -1 = every category, else a SearchKind
    std::atomic<int> searchGen{0};

    // Track menu, and the links of the track the now-playing pane shows.
    TrackLinks menu;
    bool menuRequested = false;
    TrackLinks nowLinks;
    int nowPending = 0;            // 1 open its album, 2 its artist, once the links arrive
    // Triangle opens the menu of the focused track row (set while drawing).
    std::function<void()> focusedMenu;

    // The last release on GitHub, looked for once by itself, when Settings
    // opens, and when asked there.
    LoadState newestState = LoadState::NONE;
    std::string newest;
    bool newerOut = false;         // `newest` is above this version
    bool newerTold = false;
    bool releaseAsked = false;     // by itself
    void findNewest();
    void learnNewest(const std::string &version);
    void watchReleases();
    void drawReleaseButton(ImVec2 topRight);

    // Log view: copied from the logger only when it changed.
    std::string logCopy;
    unsigned logVersion = ~0u;

    Tab tab = Tab::LIBRARY;

    // Optimistic local mirrors of shuffle/repeat (set through the Web API;
    // Spotify routes the change back to this device via spirc).
    bool shuffleOn = false;
    int repeatMode = 0;            // 0 off, 1 context, 2 track

    // Scrubber / volume drag state (commit on release).
    bool scrubbing = false;
    float scrubFrac = 0.0f;
};
