// Spotivita entry point: boot, the Spotify login and the cspot thread that
// plays. Three ways to log in: credentials saved by an earlier login, a phone
// picking "Spotivita" in its Spotify Connect list (Zeroconf), or a code typed
// on spotify.com/pair (src/Pairing.cpp).

#include <psp2/appmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/net/netctl.h>
#include <psp2/power.h>

#include <netinet/in.h>

#include <curl/curl.h>

#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>  // NOLINT
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <ConfigJSON.h>
#include <cJSON.h>
#include <HttpServer.h>
#include <Logger.h>
#include <MercuryManagerSupport.h>
#include <Packet.h>
#include <Session.h>
#include <SpircController.h>
#include <ZeroconfAuthenticator.h>

#include "API.h"
#include "CliFile.h"
#include "Config.h"
#include "DevKit.h"
#include "DeviceId.h"
#include "Gui.h"
#include "GuiUtils.h"
#include "Login5.h"
#include "Pairing.h"
#include "PlaybackScreen.h"
#include "Threads.h"
#include "Utils.h"
#include "VitaAudioSink.h"

void spotivita_ap_accepted();             // ApResolve.cpp

// cspot and the patches read the settings through this (ConfigJSON.h).
std::shared_ptr<ConfigJSON> configMan;

namespace {

std::shared_ptr<CliFile> file;
std::shared_ptr<MercuryManager> mercuryManager;
std::shared_ptr<SpircController> spircController;
// Credentials of the login in progress or done (cspot thread once started).
std::shared_ptr<LoginBlob> blob;
std::shared_ptr<VitaAudioSink> player_sink;

// One login at a time: Zeroconf and the pairing code can both hand over
// credentials, and the Zeroconf server keeps answering after a login.
std::atomic<bool> login_running{false};
std::atomic<bool> login_from_code{false};
std::atomic<bool> zeroconf_started{false};

// Player commands from the GUI (play/pause, next, prev, seek). SpircController
// is not thread-safe and the cspot thread drives it through updateQueue, so the
// GUI queues closures here and the cspot thread runs them between updates.
std::mutex cspot_cmd_mutex;
std::deque<std::function<void()>> cspot_cmds;

void queue_cspot(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> g(cspot_cmd_mutex);
        if (cspot_cmds.size() >= 32) return;
        cspot_cmds.push_back(std::move(fn));
    }
    // The cspot thread sleeps in updateQueue: a tap must not wait for it.
    std::shared_ptr<MercuryManager> m = mercuryManager;
    if (m != nullptr) m->wake();
}

void run_cspot_cmds() {
    std::deque<std::function<void()>> cmds;
    {
        std::lock_guard<std::mutex> g(cspot_cmd_mutex);
        cmds.swap(cspot_cmds);
    }
    for (auto &c : cmds) {
        c();
    }
}

// ---------------------------------------------------------------------------
// System events
// ---------------------------------------------------------------------------

// sceAppMgrReceiveEvent does not wait. This often, the app draws again as soon
// as it comes back to the front.
constexpr SceUInt APP_EVENT_POLL_US = 200 * 1000;
// Auto suspend starts at one minute at the shortest.
constexpr uint64_t POWER_TICK_US = 10 * 1000 * 1000;
constexpr uint64_t LOG_FLUSH_US = 2 * 1000 * 1000;
// A song that waits this long for a network that is gone no longer keeps the
// console awake: one stayed up three hours. What is loaded plays to its end.
constexpr uint64_t OFFLINE_AWAKE_US = 10ULL * 60 * 1000 * 1000;
// What the power callback says of a console that wakes. With a song in the
// background, a real one says APP_RESUMING alone.
constexpr int APP_BACK = SCE_POWER_CB_APP_RESUME | SCE_POWER_CB_APP_RESUMING;
constexpr int POWER_RESUMED = SCE_POWER_CB_SYSTEM_RESUME | SCE_POWER_CB_AFTER_SYSTEM_RESUME | APP_BACK;

struct Power {
    GUI *gui;
    bool resumed;   // the links were not looked at since
};
// On the events thread, while it sleeps between two turns.
int power_changed(int, int, int flags, void *arg) {
    Power *power = static_cast<Power *>(arg);
    CSPOT_LOG(info, "Power: 0x%08X", flags);
    if (flags & POWER_RESUMED) {
        power->resumed = true;
        power->gui->screenOff.set(false);
    }
    return 0;
}

// Quit ends the GUI loop; leaving and coming back to the app pauses and
// resumes drawing. The power tick keeps the console awake while it plays and
// while a login code waits for the phone. Paused, the console may sleep.
int app_events_main(SceSize, void *argp) {
    Threads::enter("events");
    GUI *gui = *static_cast<GUI **>(argp);
    uint64_t tickAt = 0, flushAt = 0, heardAt = 0;
    Power power{gui, false};
    const SceUID callback = sceKernelCreateCallback("power", 0, power_changed, &power);
    if (callback < 0 || scePowerRegisterCallback(callback) < 0) CSPOT_LOG(error, "No power callback");
    while (gui->isRunning) {
        SceAppMgrEvent ev;
        // No pending event leaves ev untouched: only act on a real one. Several
        // wait together after a sleep.
        while (memset(&ev, 0, sizeof(ev)), sceAppMgrReceiveEvent(&ev) >= 0 && ev.event != 0) {
            if (ev.event == SCE_APP_EVENT_REQUEST_QUIT) {
                gui->isRunning = false;
            } else if (ev.event == SCE_APP_EVENT_ON_DEACTIVATE) {
                gui->paused = true;
            } else if (ev.event == SCE_APP_EVENT_ON_ACTIVATE) {
                gui->paused = false;
                gui->screenOff.set(false);
            } else if (ev.event == SCE_APP_EVENT_ON_RESUME) {
                power.resumed = true;
                gui->screenOff.set(false);
            }
        }
        if (!gui->isRunning) break;
        // The access points hung up on a console that slept, and no packet will
        // ever say so. A link that still answers stays, with its song.
        const bool online = network_up();
        if (!online) power.resumed = true;
        if (power.resumed && online) {
            power.resumed = false;
            if (gui->cspot_started) queue_cspot([] { mercuryManager->checkLink(); });
            gui->connect.kick();
        }
        uint64_t now = sceKernelGetProcessTimeWide();
        if (online || gui->player.waitedMs() == 0) heardAt = now;
#ifdef SPOTIVITA_DEVKIT
        const bool awake = true;   // a console asleep answers no test
#else
        const bool awake = !gui->cspot_started || (gui->player.playing() && now - heardAt < OFFLINE_AWAKE_US);
#endif
        if (now >= tickAt && awake) {
            sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
            tickAt = now + POWER_TICK_US;
        }
        if (now >= flushAt) {
            flush_logger();   // writes nothing when nothing was logged
            flushAt = now + LOG_FLUSH_US;
        }
        sceKernelDelayThreadCB(APP_EVENT_POLL_US);
    }
    if (callback >= 0) {
        scePowerUnregisterCallback(callback);
        sceKernelDeleteCallback(callback);
    }
    return 0;
}

void start_app_events_thread(GUI *gui) {
    int id = sceKernelCreateThread("watchdog", (SceKernelThreadEntry)app_events_main, 0x10000100, 0x4000, 0, 0,
                                   NULL);
    sceKernelStartThread(id, sizeof(GUI *), &gui);
}

// ---------------------------------------------------------------------------
// Login
// ---------------------------------------------------------------------------

void start_cspot_thread(GUI *gui);

// Hands credentials to the cspot thread unless a login already runs. The
// cspot thread saves them once Spotify accepts them, so later boots log in
// alone.
bool begin_login(GUI *gui, std::shared_ptr<LoginBlob> credentials, bool fromCode) {
    bool idle = false;
    if (!login_running.compare_exchange_strong(idle, true)) {
        CSPOT_LOG(info, "Login already running, %s credentials ignored", fromCode ? "code" : "Zeroconf");
        return false;
    }
    blob = std::move(credentials);
    login_from_code = fromCode;
    if (!fromCode) {
        pairing::controller().cancel();
    }
    // Once in, the phone finds the console through Spotify.
    spotivita_advertise(false);
    gui->set_screen(gui->playback_screen);
    start_cspot_thread(gui);
    return true;
}

// Zeroconf login: the Vita answers mDNS and serves /spotify_info; a phone that
// picks "Spotivita" posts an encrypted blob of stored credentials (authType
// STORED_SPOTIFY_CREDENTIALS, still accepted by the access point).
void *zeroconf_main(void *arg) {
    constexpr uint16_t PORT = 2137;
    Threads::enter("zeroconf");
    GUI *gui = static_cast<GUI *>(arg);
    ZeroconfAuthenticator phone([gui](std::shared_ptr<LoginBlob> b) { return begin_login(gui, std::move(b), false); });
    // The harness plays the phone (tools/vita3k/access_point.py): nobody else sees it.
    if (!loopback_mode()) phone.announce(PORT);
    run_http_server(loopback_mode() ? INADDR_LOOPBACK : INADDR_ANY, PORT,
                    [&phone](HttpRequest &request) { return phone.answer(request); });
    return nullptr;
}

void start_zeroconf_thread(GUI *gui) {
    if (zeroconf_started.exchange(true)) {
        spotivita_advertise(true);   // back from a login that failed
        return;
    }
    // 128 KB: the Zeroconf handshake runs a DH exchange and AES on this stack.
    if (!start_pthread(zeroconf_main, gui, 0x20000)) {
        CSPOT_LOG(error, "Could not start the Zeroconf thread");
        zeroconf_started = false;
    }
}

// spotify.com/pair over curl, with the bundled CA store (download()).
pairing::HttpReply https_post_form(const std::string &url, const std::string &form) {
    pairing::HttpReply reply;
    uint8_t *buf = nullptr;
    long status = 0;
    int len = download(url.c_str(), &buf, "POST", form, {"Content-Type: application/x-www-form-urlencoded"},
                       &status);
    reply.status = status;
    if (buf != nullptr) {
        reply.body.assign(reinterpret_cast<const char *>(buf), len > 0 ? static_cast<size_t>(len) : 0);
        free(buf);
    }
    return reply;
}

void *pairing_thread_main(void *arg) {
    Threads::enter("pairing");
    std::unique_ptr<std::function<void()>> job(static_cast<std::function<void()> *>(arg));
    (*job)();
    return nullptr;
}

bool spawn_pairing_thread(std::function<void()> job) {
    auto *heap = new std::function<void()>(std::move(job));
    // Same stack as the net worker: curl and mbed TLS handshake on it.
    if (start_pthread(pairing_thread_main, heap, 0x80000)) return true;
    delete heap;
    return false;
}

// The code login. In loopback mode (Vita3K harness) it gets the offline
// transport: a test code that is never approved and no request to Spotify.
void setup_pairing(GUI *gui) {
    pairing::Platform p;
    p.offline = loopback_mode();
    p.post = pairing::select_transport(p.offline, https_post_form);
    p.now_ms = [] { return static_cast<uint64_t>(sceKernelGetProcessTimeWide() / 1000); };
    p.sleep_ms = [](uint32_t ms) { sceKernelDelayThread(ms * 1000); };
    p.spawn = spawn_pairing_thread;
    p.client_id = CLIENT_ID_ANDROID;
    p.scope = PAIRING_SCOPE;
    p.on_token = [gui](const std::string &token, int) {
        auto b = std::make_shared<LoginBlob>();
        b->authType = pairing::kAuthSpotifyToken;
        b->authData.assign(token.begin(), token.end());
        if (!begin_login(gui, b, true)) {
            pairing::controller().cancel();
        }
    };
    pairing::controller().configure(std::move(p));
}

// The reusable credentials of the access point's welcome packet. They replace
// whatever logged in, for reconnects, login5 and authBlob.json: login5 refuses
// the ones a phone hands over (error 1, seen on a Vita 2026-12-27). nullptr when
// the packet has none.
std::shared_ptr<LoginBlob> keep_reusable(Session *session, const std::vector<uint8_t> &welcome) {
    pairing::StoredCredentials creds;
    if (!pairing::parse_ap_welcome(welcome, &creds)) return nullptr;
    auto stored = std::make_shared<LoginBlob>();
    stored->username = creds.username;
    stored->authType = creds.auth_type;
    stored->authData = creds.auth_data;
    // MercuryManager logs in again with this after a reconnect.
    session->authBlob = stored;
    CSPOT_LOG(info, "Login accepted, reusable credentials received");
    return stored;
}

// AP login with a spotify.com/pair access token. The welcome packet carries
// reusable stored credentials: they replace the token, so reconnects, login5
// and authBlob.json use them, and the one-hour token is never saved. Returns
// nullptr when the AP declined.
std::shared_ptr<LoginBlob> login_with_token(Session *session, const LoginBlob &tokenBlob) {
    std::string token(tokenBlob.authData.begin(), tokenBlob.authData.end());
    std::vector<uint8_t> request = pairing::build_token_login(token, deviceId, informationString, versionString);
    session->shanConn->sendPacket(LOGIN_REQUEST_COMMAND, request);
    std::unique_ptr<Packet> reply = session->shanConn->recvPacket();
    if (!reply) {
        throw std::runtime_error("no reply to the login request");
    }
    if (reply->command != AUTH_SUCCESSFUL_COMMAND) {
        CSPOT_LOG(error, "Code login declined by the access point (0x%02x)", reply->command);
        if (spotivita::refusalMayPass(reply->command, reply->data)) throw std::runtime_error("another access point");
        return nullptr;
    }
    spotivita_ap_accepted();
    std::shared_ptr<LoginBlob> stored = keep_reusable(session, reply->data);
    if (stored == nullptr) CSPOT_LOG(error, "Code login: no reusable credentials in the welcome packet");
    return stored;
}

// Connects to an access point and logs in with `blob`. Returns the session
// once Spotify accepted it; nullptr when it declined or the app quits.
std::unique_ptr<Session> connect_and_login(GUI *gui) {
    // Without network (Wi-Fi off, console just woke up) the connection throws:
    // uncaught, that aborted the whole app. Retry until it comes back.
    for (int failures = 0; gui->isRunning; failures++) {
        while (gui->isRunning && !network_up()) sceKernelDelayThread(200 * 1000);
        // A first failure is often one access point: the next try takes another.
        const int pauseS = failures < 2 ? 1 : 5;
        try {
            auto session = std::make_unique<Session>();
            session->connectWithRandomAp();
            if (blob->authType == pairing::kAuthSpotifyToken) {
                std::shared_ptr<LoginBlob> stored = login_with_token(session.get(), *blob);
                if (stored == nullptr) return nullptr;
                blob = stored;
                return session;
            }
            const std::vector<uint8_t> welcome = session->authenticate(blob);
            if (welcome.empty()) return nullptr;
            std::shared_ptr<LoginBlob> stored = keep_reusable(session.get(), welcome);
            if (stored != nullptr) {
                blob = stored;
            } else {
                CSPOT_LOG(error, "No reusable credentials in the welcome packet, keeping the ones used");
            }
            return session;
        } catch (const std::exception &e) {
            CSPOT_LOG(error, "Spotify login failed (%s), retrying in %d s", e.what(), pauseS);
        } catch (...) {
            CSPOT_LOG(error, "Spotify login failed, retrying in %d s", pauseS);
        }
        sceKernelDelayThread(pauseS * 1000 * 1000);
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Player
// ---------------------------------------------------------------------------

// Feeds the shared PlayerModel; the GUI thread observes it (no casts into the
// screen, no direct cspot coupling). get_if avoids a throwing variant access
// if an event ever carries an unexpected payload type.
void wire_player_events(GUI *gui, const std::shared_ptr<VitaAudioSink> &audioSink) {
    // The sink ring holds about 1.5 s of PCM: stop it at once on pause and
    // drop it on skip or seek, or the old audio keeps playing that long.
    spircController->flushAudio = [audioSink]() { audioSink->flush(); };
    spircController->finishAudio = [audioSink]() { audioSink->finish(); };
    spircController->outputLatencyMs = [audioSink]() { return audioSink->bufferedMs(); };
    spircController->positionDecoded = [gui, audioSink](uint32_t ms) {
        gui->player.syncPosition(static_cast<int>(ms), static_cast<int>(audioSink->bufferedMs()));
    };
    gui->player.setDecoderClock(true);

    spircController->playbackIssue = [gui](const spotivita::PlaybackIssue &issue) {
        gui->player.setIssue(issue.message, issue.stopped);
    };
    spircController->externalQueue = [gui]() { gui->externalQueue = true; };
    spircController->setEventHandler([gui, audioSink](CSpotEvent &event) {
        if (event.eventType == CSpotEventType::TRACK_INFO) {
            if (auto t = std::get_if<TrackInfo>(&event.data)) {
                std::string id = spotify_hex_to_base62(t->gid);
                gui->player.setTrack(t->name, t->album, t->artist, t->imageUrl, t->duration,
                                     id.empty() ? std::string() : "spotify:track:" + id,
                                     spircController->currentIndex());
            }
        } else if (event.eventType == CSpotEventType::PLAY_PAUSE) {
            if (auto p = std::get_if<bool>(&event.data)) {
                audioSink->setPaused(*p);
                gui->player.setPaused(*p);
            }
        } else if (event.eventType == CSpotEventType::SEEK) {
            if (auto p = std::get_if<int>(&event.data)) {
                gui->player.setPosition(*p);
            }
        } else if (event.eventType == CSpotEventType::LOAD) {
            if (auto position = std::get_if<int>(&event.data)) gui->player.setPosition(*position);
            gui->player.setLoading(true);
        } else if (event.eventType == CSpotEventType::PLAYBACK_START) {
            if (auto position = std::get_if<int>(&event.data)) gui->player.setPosition(*position);
            gui->player.setLoading(false);
        } else if (event.eventType == CSpotEventType::VOLUME) {
            if (auto p = std::get_if<int>(&event.data)) {
                gui->player.setVolume(*p);
            }
        }
    });
}

// Control cspot from the GUI, through the command queue.
void wire_gui_controls(GUI *gui) {
    gui->nextCallback = []() { queue_cspot([] { spircController->nextSong(); }); };
    gui->prevCallback = []() { queue_cspot([] { spircController->prevSong(); }); };
    gui->playToggleCallback = []() { queue_cspot([] { spircController->playToggle(); }); };
    gui->pauseCallback = []() { queue_cspot([] { spircController->setPause(true); }); };
    gui->yieldCallback = []() { queue_cspot([] { spircController->yieldPlayback(); }); };
    gui->playTracksCallback = [](const std::vector<std::string> &uris, const std::string &context, uint32_t index,
                                 spotivita::QueueWindow window, bool shuffled, bool reorder) {
        queue_cspot([uris, context, index, window, shuffled, reorder] {
            spircController->playTracks(uris, context, index, window, shuffled, reorder);
        });
    };
    gui->addToQueueCallback = [](const std::string &uri, const std::function<void(int)> &added) {
        queue_cspot([uri, added] { added(spircController->addToQueue(uri)); });
    };
    gui->editQueueCallback = [](const std::string &uri, int from, int to, const std::function<void(int)> &done) {
        queue_cspot([uri, from, to, done] { done(spircController->editQueue(uri, from, to)); });
    };
    gui->endOfListCallback = []() { queue_cspot([] { spircController->endOfList(); }); };
    spircController->queueEnded = [gui]() { gui->queueEnded = true; };
    spircController->queueFinished = [gui]() { gui->queueFinished = true; };
    gui->seekCallback = [](int ms) { queue_cspot([ms] { spircController->seek(static_cast<uint32_t>(ms)); }); };
    gui->playFromCallback = [](int ms) {
        queue_cspot([ms] { spircController->playFrom(static_cast<uint32_t>(ms)); });
    };
    gui->shuffleCallback = [](bool on) { queue_cspot([on] { spircController->setShuffle(on); }); };
    gui->repeatCallback = [](int mode) { queue_cspot([mode] { spircController->setRepeat(mode); }); };

    mercuryManager->reconnectedCallback = []() {
        // Let the receiver read chunk headers immediately. Subscribing
        // takes the callback lock, which a track waiting for one can hold.
        mercuryManager->runLater(0, [] {
            spircController->subscribe();
            spircController->reloadAfterReconnect();
        }, spircController.get());
    };
    mercuryManager->loginRefused = []() {
        mercuryManager->runLater(0, [] { spircController->signOut(); }, spircController.get());
    };
}

// Spotify retired the keymaster Mercury token endpoint (it now answers
// {"code":4,"errorDescription":"Invalid request"} for stored-credential
// sessions), so the Web API token comes from login5 and the stored credentials.
// The net worker mints it, and again when it expires (one hour): PlaybackScreen
// asks for the first one and tries again after a failure. The cspot thread
// stays free to answer the phone meanwhile.
void wire_web_api(GUI *gui) {
    std::shared_ptr<LoginBlob> creds = blob;
    gui->api.set_user(creds->username);  // needed for the spclient rootlist URL
    if (loopback_mode()) {
        // The offline harness has a local access point and no login5.
        gui->api.set_refresher([](int *, bool *refused) {
            *refused = true;
            return std::string();
        });
        return;
    }
    gui->api.set_refresher([creds](int *expiresIn, bool *refused) {
        return login5_get_access_token(CLIENT_ID_ANDROID, DEVICE_ID, USER_AGENT, creds->username, creds->authData,
                                       expiresIn, refused);
    });
}

constexpr uint32_t CSPOT_MAX_WAIT_MS = 250;

// Runs cspot until the app quits.
void run_player(GUI *gui, std::unique_ptr<Session> session) {
    // The credentials work: keep them for the next boots. A pairing token was
    // swapped for stored credentials in login_with_token, so none lands here.
    if (blob->authType != pairing::kAuthSpotifyToken) {
        file->writeFile(CREDENTIALS_FILE_NAME, blob->toJson());
    }

    auto audioSink = std::make_shared<VitaAudioSink>();
    player_sink = audioSink;

    mercuryManager = std::make_shared<MercuryManager>(std::move(session));
    mercuryManager->networkUp = network_up;
    mercuryManager->startTask();
    while (!mercuryManager->isRunning) {
        sceKernelDelayThread(10000);
    }

    spircController = std::make_shared<SpircController>(mercuryManager, blob->username, audioSink);
    wire_player_events(gui, audioSink);
    wire_gui_controls(gui);
    wire_web_api(gui);

    // Everything is wired: only now is it safe to let the UI call it.
    // (cspot_started=true with unassigned std::functions = bad_function_call
    // crash if the user taps a transport button.)
    gui->cspot_started = true;
    // From the queue: the interface may have moved a band just before.
    queue_cspot([] { player_sink->equalize(configMan->equalizer); });

    // Starts listening to what the account's other devices play; it waits for
    // the token on its own.
    gui->connect.start();

    while (gui->isRunning) {
        // updateQueue dispatches Mercury packets to spirc/track callbacks,
        // some of which send Mercury packets back. A send on a blipped AP
        // link throws std::runtime_error; with no guard here it unwinds out
        // of the cspot thread -> std::terminate -> abort (the crash seen in
        // the coredump: _kill_r / __verbose_terminate_handler on "cspot").
        // Heavy spclient traffic makes the blip likelier. Contain it: the
        // separate recv (runTask) thread owns reconnection and rebuilds the
        // session on its own, so here we just drop the failed dispatch.
        try {
            run_cspot_cmds();
            // Sleeps until a packet, a GUI command (queue_cspot) or a runLater
            // call is due; the limit only bounds the wait for isRunning.
            mercuryManager->updateQueue(CSPOT_MAX_WAIT_MS);
        } catch (const std::exception &e) {
            CSPOT_LOG(error, "updateQueue exception contained: %s", e.what());
        } catch (...) {
            CSPOT_LOG(error, "updateQueue exception contained (unknown)");
        }
    }

    spircController->disconnect();
}

void *cspot_main(void *arg) {
    Threads::enter("cspot");
    // Each thread has a seed of its own. This one shuffles for the other devices.
    srand(static_cast<unsigned>(sceKernelGetProcessTimeWide()));
    GUI *gui = static_cast<GUI *>(arg);
    CSPOT_LOG(info, "Creating player");

    std::unique_ptr<Session> session = connect_and_login(gui);
    if (session != nullptr && gui->isRunning) {
        run_player(gui, std::move(session));
    }

    // Login finished: Spotify declined the credentials (a stale saved blob, a
    // refused code), or the app is shutting down. Back to the login screen,
    // with Zeroconf running so the user can log in again.
    bool fromCode = login_from_code.load();
    gui->set_screen(gui->login_screen);
    login_running = false;
    if (gui->isRunning) {
        if (fromCode) {
            pairing::controller().fail("Spotify refused this login. Get a new code.");
        }
        start_zeroconf_thread(gui);
    }
    return nullptr;
}

void start_cspot_thread(GUI *gui) {
    // 256 KB: session auth (DH, Shannon), login5 over curl/mbed TLS and the
    // hashcash solver all run on this thread; 64 KB was one deep call away
    // from a silent stack overflow. A pthread, because pause and flush notify
    // the condition variables of the audio queue from here.
    if (!start_pthread(cspot_main, gui, 0x40000)) {
        CSPOT_LOG(error, "Could not start the cspot thread");
        login_running = false;
    }
}

// ---------------------------------------------------------------------------
// Boot
// ---------------------------------------------------------------------------

// Settings shared with cspot (ux0:data/cspot/config.json) and the audio
// quality picker.
void load_config(GUI *gui) {
    file = std::make_shared<CliFile>();
    configMan = std::make_shared<ConfigJSON>(CONFIG_FILE_NAME, file);
    if (!configMan->load()) {
        CSPOT_LOG(error, "Config error");
    }
    configMan->deviceName = DEVICE_NAME;
    // No volume control in the app: play at full and let the console's
    // buttons set the level. A lower value saved by an older build (or a
    // phone over Connect) would otherwise stick with no way to raise it here.
    configMan->volume = UINT16_MAX;
    {
        // cspot defaults to 160 kb/s; ours is 320 until the user picks another
        // quality in Settings, which saves "bitrate".
        std::string cfg;
        file->readFile(CONFIG_FILE_NAME, cfg);
        if (cfg.find("\"bitrate\"") == std::string::npos) {
            configMan->format = AudioFormat_OGG_VORBIS_320;
        }
    }
    gui->quality_kbps = configMan->format == AudioFormat_OGG_VORBIS_96    ? 96
                        : configMan->format == AudioFormat_OGG_VORBIS_160 ? 160
                                                                         : 320;
    gui->qualityCallback = [gui](int kbps) {
        gui->quality_kbps = kbps;
        // SpotifyTrack reads the format on the cspot thread: change it there
        // once that thread runs. It applies from the next track on.
        auto apply = [kbps] {
            configMan->format = kbps == 96    ? AudioFormat_OGG_VORBIS_96
                                : kbps == 160 ? AudioFormat_OGG_VORBIS_160
                                              : AudioFormat_OGG_VORBIS_320;
            configMan->save();
        };
        if (gui->cspot_started) {
            queue_cspot([apply] {
                apply();
                spircController->prepareNextAgain();
            });
        } else {
            apply();
        }
    };
    gui->level_loudness = configMan->levelLoudness.load();
    gui->loudnessCallback = [gui](bool on) {
        gui->level_loudness = on;
        // Heard at once; saved on the cspot thread, which saves the volume.
        configMan->levelLoudness = on;
        if (gui->cspot_started) {
            queue_cspot([] { configMan->save(); });
        } else {
            configMan->save();
        }
    };
    gui->equalizer = configMan->equalizer;
    gui->equalizerCallback = [gui](const Equalizer::Levels &levels, bool keep) {
        gui->equalizer = levels;
        // Heard at once, on every step of a finger: none of them may fill the queue.
        if (gui->cspot_started) player_sink->equalize(levels);
        if (!keep) return;
        auto save = [levels] {
            configMan->equalizer = levels;
            configMan->save();
        };
        if (gui->cspot_started) {
            queue_cspot(save);
        } else {
            save();
        }
    };
}

// The credentials an earlier login saved, or nullptr.
std::shared_ptr<LoginBlob> load_saved_login() {
    std::string json;
    file->readFile(CREDENTIALS_FILE_NAME, json);
    if (json.empty()) return nullptr;

    // Validate BEFORE LoginBlob::loadJson: that submodule code does
    // std::string(cJSON_GetStringValue(...)) with no null checks, so a
    // truncated/foreign authBlob.json (the file is shared with the old
    // CSpot install) segfaults at boot, before the first frame.
    bool valid = false;
    if (cJSON *root = cJSON_Parse(json.c_str())) {
        cJSON *u = cJSON_GetObjectItemCaseSensitive(root, "username");
        cJSON *a = cJSON_GetObjectItemCaseSensitive(root, "authData");
        cJSON *t = cJSON_GetObjectItemCaseSensitive(root, "authType");
        valid = cJSON_IsString(u) && u->valuestring != NULL && cJSON_IsString(a) && a->valuestring != NULL &&
                cJSON_IsNumber(t);
        cJSON_Delete(root);
    }
    if (!valid) {
        CSPOT_LOG(error, "authBlob.json invalid, falling back to Zeroconf");
        return nullptr;
    }
    auto saved = std::make_shared<LoginBlob>();
    saved->loadJson(json);
    // authType 0 == AUTHENTICATION_USER_PASS is dead: Spotify removed it in
    // 2024, so a legacy cached blob always gets AUTH_DECLINED. A token (3)
    // only lasts an hour and is never saved by this app. Zeroconf and code
    // logins save stored credentials (1).
    if (saved->authType == pairing::kAuthUserPass || saved->authType == pairing::kAuthSpotifyToken) {
        CSPOT_LOG(info, "Ignoring saved credentials of type %d (no longer accepted)", saved->authType);
        return nullptr;
    }
    return saved;
}

}  // namespace

// CSPOT_LOG (patch/Logger.h): a line of the on-screen log and of the log file.
void write_log(char level, const char *file, int line, const char *format, ...) {
    const char *folder = strrchr(file, '/');
    const char *name = folder ? folder + 1 : file;
    char msg[768];
    va_list args;
    va_start(args, format);
    vsnprintf(msg, sizeof(msg), format, args);
    va_end(args);
    const unsigned ms = static_cast<unsigned>(sceKernelGetProcessTimeWide() / 1000);
    // One call per line: three separate calls interleaved between threads.
    print_to_menu("%c %u.%03u %s:%d: %s\n", toupper(level), ms / 1000, ms % 1000, name, line, msg);
}

// patch/ApResolve.cpp asks this on every connection to the access point. In
// devkit builds ux0:data/cspot/ap_override names one ("host:port"): a name
// that does not resolve plays a network loss, at login and on reconnects.
std::string spotivita_ap_override() {
    std::string ap;
#ifdef SPOTIVITA_DEVKIT
    if (std::FILE *in = std::fopen("ux0:data/cspot/ap_override", "r")) {
        char line[128];
        if (std::fgets(line, sizeof line, in) != nullptr) ap = line;
        std::fclose(in);
    }
    while (!ap.empty() && isspace(static_cast<unsigned char>(ap.back()))) ap.pop_back();
#endif
    return ap;
}

#ifdef SPOTIVITA_DEVKIT
// DevKit "netdrop": cuts the AP link as a Wi-Fi loss would.
bool devkit_drop_link(bool writeOnly) {
    std::shared_ptr<MercuryManager> m = mercuryManager;
    return m != nullptr && m->isRunning && m->dropLink(writeOnly);
}
#endif

// The library's own prints the exception, in a mangler of 100 KB, to a console
// that shows nothing. The crash dump names the place all the same.
void __gnu_cxx::__verbose_terminate_handler() { abort(); }

int main(void) {
    // Create the data dir before opening the log file, otherwise init_logger's
    // fopen fails on a fresh install (the dir does not exist yet).
    sceIoMkdir("ux0:data/cspot", 0777);
    sceIoMkdir("ux0:data/cspot/cache", 0777);

    sceIoRemove("ux0:data/cspot/stage.txt");   // left by versions up to 0.1.1

    init_logger();
    // Before any thread that talks to Spotify: cspot reads it from then on.
    device_id_init();
    CSPOT_LOG(info, "boot: started");

    Threads::enter("interface");
    GUI gui;
    gui.clock.update(true, sceKernelGetProcessTimeWide());

    if (!init_network()) CSPOT_LOG(error, "Network initialization failed");
    // MUST run before any thread touches curl: curl_easy_init's lazy global
    // init is not thread-safe, and at boot the login5 fetch (cspot thread) and
    // the first playlist fetch (GUI thread) can race it, corrupting libcurl /
    // mbed TLS global state.
    curl_global_init(CURL_GLOBAL_ALL);
    CSPOT_LOG(info, "boot: network");

    start_app_events_thread(&gui);

    load_config(&gui);
    setup_pairing(&gui);
    CSPOT_LOG(info, "boot: settings");

    gui.init();
    DevKit::start(&gui);
    CSPOT_LOG(info, "boot: interface");

    std::shared_ptr<LoginBlob> saved = load_saved_login();
    if (saved != nullptr) {
        begin_login(&gui, saved, false);
    } else {
        // The login screen: Zeroconf from a phone, or a spotify.com/pair code.
        blob = std::make_shared<LoginBlob>();
        gui.set_screen(gui.login_screen);
        start_zeroconf_thread(&gui);
    }
    gui.start();  // returns when the watchdog sets isRunning=false (quit/logout)

    // Do NOT gracefully join the worker threads here. On shutdown the cspot
    // thread runs spircController->disconnect() (a blocking network write); if
    // we tore the net stack down first (term_network) or the AP link is slow,
    // that call hangs forever, so sceKernelWaitThreadEnd(cspot_id) never
    // returns. The process then never reaches exitProcess, keeps holding the
    // GXM display, and the LiveArea shell can't reclaim it -> the console menu
    // degrades and freezes after "closing" the app. sceKernelExitProcess
    // terminates every thread and releases GXM, the audio port, and the net
    // stack, so just flush the log and exit immediately.
    flush_logger();
    sceKernelExitProcess(0);  // DO NOT REMOVE: kernel reaps all threads/handles
    return 0;
}
