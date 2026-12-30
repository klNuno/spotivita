#include "DevKit.h"

// Standard headers stay outside the #ifdef: cpplint does not look inside it.
#include <atomic>
#include <cctype>
#include <condition_variable>  // NOLINT
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>  // NOLINT
#include <string>
#include <utility>
#include <vector>

#ifdef SPOTIVITA_DEVKIT

#include <psp2/appmgr.h>
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/power.h>
#include <psp2/registrymgr.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <sstream>
#include <Logger.h>
#include "Gui.h"
#include "GuiUtils.h"
#include "Input.h"
#include "Perf.h"
#include "Threads.h"
#include "Utils.h"

bool devkit_drop_link(bool writeOnly);   // main.cpp

namespace DevKit {
namespace {

const int PORT = 2138;
// Idle time before a silent client is dropped (a 3 MB eboot upload never
// stalls this long between packets).
const int CLIENT_TIMEOUT_S = 20;
// The client that is a file: a test without a network.
const int SCRIPT = -2;
const char SCRIPT_FILE[] = "ux0:data/cspot/script.txt";
const char SCRIPT_ANSWERS[] = "ux0:data/cspot/script.out";

// A request that must run on the GUI thread; the server thread waits for it.
struct GuiCall {
    std::function<std::string()> fn;
    std::string result;
    bool done = false;
};

std::mutex g_mutex;
std::condition_variable g_cv;
std::deque<std::shared_ptr<GuiCall>> g_calls;
GUI *g_gui = nullptr;
std::deque<std::string> g_script;   // the lines to come, for its own thread

std::string callOnGui(std::function<std::string()> fn) {
    auto call = std::make_shared<GuiCall>();
    call->fn = std::move(fn);
    std::unique_lock<std::mutex> lk(g_mutex);
    g_calls.push_back(call);
    // The GUI loop pumps at least every 100 ms, even when idle or paused.
    if (!g_cv.wait_for(lk, std::chrono::seconds(5), [&] { return call->done; })) {
        return "ERR gui thread did not answer";
    }
    return call->result;
}

bool writeFile(const char *path, int how, const void *data, size_t len) {
    const SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | how, 0666);
    if (fd < 0) return false;
    const bool ok = sceIoWrite(fd, data, len) == static_cast<int>(len);
    sceIoClose(fd);
    return ok;
}

bool sendAll(int fd, const void *data, size_t len) {
    if (fd == SCRIPT) return writeFile(SCRIPT_ANSWERS, SCE_O_APPEND, data, len);
    const char *p = static_cast<const char *>(data);
    while (len > 0) {
        int n = send(fd, p, len, 0);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

bool sendText(int fd, const std::string &s) {
    return sendAll(fd, s.data(), s.size());
}

bool sendBlob(int fd, const std::string &blob) {
    std::string head = "OK " + std::to_string(blob.size()) + "\n";
    return sendText(fd, head) && sendAll(fd, blob.data(), blob.size());
}

// The next command of the script, after its waits. The answers name it.
bool scriptLine(std::string *line) {
    while (!g_script.empty()) {
        *line = g_script.front();
        g_script.pop_front();
        if (line->compare(0, 5, "wait ") != 0) return sendText(SCRIPT, "> " + *line + "\n");
        sceKernelDelayThread(atoi(line->c_str() + 5) * 1000);
    }
    return false;
}

bool recvLine(int fd, std::string *line) {
    if (fd == SCRIPT) return scriptLine(line);
    line->clear();
    char c;
    while (true) {
        int n = recv(fd, &c, 1, 0);
        if (n <= 0) return false;
        if (c == '\n') break;
        if (c != '\r') line->push_back(c);
        if (line->size() > 4096) return false;
    }
    return true;
}

bool recvAll(int fd, char *buf, size_t len) {
    while (len > 0) {
        int n = recv(fd, buf, len, 0);
        if (n <= 0) return false;
        buf += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

bool readFile(const std::string &path, std::string *out) {
    SceUID fd = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
    if (fd < 0) return false;
    out->clear();
    char buf[16384];
    int n;
    while ((n = sceIoRead(fd, buf, sizeof(buf))) > 0) {
        out->append(buf, static_cast<size_t>(n));
    }
    sceIoClose(fd);
    return true;
}

// Displayed framebuffer -> 24-bit BMP. Reads what is on screen right now from
// any thread, without touching the GPU. Returns false on an all-black frame:
// Vita3K renders on the host and never writes the guest framebuffer back.
bool screenshot(std::string *bmp) {
    SceDisplayFrameBuf fb;
    memset(&fb, 0, sizeof(fb));
    fb.size = sizeof(fb);
    if (sceDisplayGetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0 || fb.base == NULL) {
        return false;
    }
    const int w = static_cast<int>(fb.width), h = static_cast<int>(fb.height);
    const int rowBytes = (w * 3 + 3) & ~3;
    const uint32_t dataSize = static_cast<uint32_t>(rowBytes * h);
    const uint32_t fileSize = 54 + dataSize;
    bmp->assign(fileSize, '\0');
    uint8_t *o = reinterpret_cast<uint8_t *>(&(*bmp)[0]);
    auto put32 = [&](int at, uint32_t v) { memcpy(o + at, &v, 4); };
    auto put16 = [&](int at, uint16_t v) { memcpy(o + at, &v, 2); };
    o[0] = 'B'; o[1] = 'M';
    put32(2, fileSize);
    put32(10, 54);
    put32(14, 40);
    put32(18, static_cast<uint32_t>(w));
    put32(22, static_cast<uint32_t>(h));
    put16(26, 1);
    put16(28, 24);
    put32(34, dataSize);
    const uint32_t *src = static_cast<const uint32_t *>(fb.base);
    uint32_t any = 0;
    for (int y = 0; y < h; y++) {
        const uint32_t *row = src + static_cast<size_t>(h - 1 - y) * fb.pitch;
        uint8_t *dst = o + 54 + static_cast<size_t>(y) * rowBytes;
        for (int x = 0; x < w; x++) {
            uint32_t px = row[x];            // A8B8G8R8: R in the low byte
            any |= px & 0xFFFFFF;
            dst[x * 3 + 0] = (px >> 16) & 0xFF;
            dst[x * 3 + 1] = (px >> 8) & 0xFF;
            dst[x * 3 + 2] = px & 0xFF;
        }
    }
    return any != 0;
}

uint32_t buttonMask(const std::string &names) {
    static const struct { const char *name; uint32_t mask; } kButtons[] = {
        {"cross", SCE_CTRL_CROSS}, {"circle", SCE_CTRL_CIRCLE},
        {"square", SCE_CTRL_SQUARE}, {"triangle", SCE_CTRL_TRIANGLE},
        {"up", SCE_CTRL_UP}, {"down", SCE_CTRL_DOWN},
        {"left", SCE_CTRL_LEFT}, {"right", SCE_CTRL_RIGHT},
        {"l", SCE_CTRL_LTRIGGER}, {"r", SCE_CTRL_RTRIGGER},
        {"start", SCE_CTRL_START}, {"select", SCE_CTRL_SELECT},
    };
    uint32_t mask = 0;
    std::stringstream ss(names);
    std::string part;
    while (std::getline(ss, part, '+')) {
        for (const auto &b : kButtons) {
            if (part == b.name) mask |= b.mask;
        }
    }
    return mask;
}

std::atomic<int> g_kickMs{0};

// One byte to the router now and then, to the port that drops what it gets:
// does sending keep the console's radio from sleeping through what it receives?
void *kickMain(void *) {
    Threads::enter("devkit");
    SceNetCtlInfo info{};
    sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_DEFAULT_ROUTE, &info);
    sockaddr_in router{};
    router.sin_family = AF_INET;
    router.sin_port = htons(9);
    router.sin_addr.s_addr = inet_addr(info.default_route);
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    while (g_kickMs > 0) {
        sendto(fd, "", 1, 0, reinterpret_cast<sockaddr *>(&router), sizeof(router));
        sceKernelDelayThread(g_kickMs * 1000);
    }
    close(fd);
    g_kickMs = -1;
    return nullptr;
}

// wifi: the link and the console's settings about it. wifi kick MS (0: off).
std::string wifi(const std::string &sub, int value) {
    if (sub == "kick") {
        const bool running = g_kickMs > 0;
        g_kickMs = value;
        if (value > 0 && !running) start_pthread(kickMain, nullptr, 0x4000);
        return "OK\n";
    }
    if (sub == "using") return "OK " + std::to_string(scePowerSetUsingWireless(value ? SCE_TRUE : SCE_FALSE)) + "\n";
    std::string out = "OK {";
    auto info = [&out](const char *name, int code) {
        SceNetCtlInfo i{};
        const int err = sceNetCtlInetGetInfo(code, &i);
        out += std::string("\"") + name + "\":" + std::to_string(err < 0 ? err : static_cast<int>(i.channel)) + ",";
    };
    info("rssi_dbm", SCE_NETCTL_INFO_GET_RSSI_DBM);
    info("rssi_percent", SCE_NETCTL_INFO_GET_RSSI_PERCENTAGE);
    info("channel", SCE_NETCTL_INFO_GET_CHANNEL);
    for (const char *name : {"wifi_power_save", "wlan_power_save", "power_save", "wifi_flag"}) {
        for (const char *place : {"/CONFIG/NET", "/CONFIG/NET/", "/CONFIG/POWER_SAVING", "/CONFIG/SYSTEM"}) {
            int found = 0;
            const int err = sceRegMgrGetKeyInt(place, name, &found);
            if (err >= 0) out += std::string("\"") + place + " " + name + "\":" + std::to_string(found) + ",";
        }
    }
    return out + "\"using\":" + std::to_string(scePowerGetUsingWireless()) + "}\n";
}

// dns NAME [TIMEOUT RETRY]: what a lookup says and how long it takes, with the
// limits the console's resolver gets (0 0: its own, those of gethostbyname).
std::string dns(const std::string &name, int timeout, int retry) {
    const int id = sceNetResolverCreate("devkit", nullptr, 0);
    if (id < 0) return "ERR " + std::to_string(id) + "\n";
    SceNetInAddr address{};
    const uint64_t from = sceKernelGetProcessTimeWide();
    const int found = sceNetResolverStartNtoa(id, name.c_str(), &address, timeout, retry, 0);
    const uint64_t took = sceKernelGetProcessTimeWide() - from;
    sceNetResolverDestroy(id);
    struct in_addr ip;
    ip.s_addr = address.s_addr;
    return "OK {\"found\":" + std::to_string(found) + ",\"ms\":" + std::to_string(took / 1000) +
           ",\"address\":\"" + inet_ntoa(ip) + "\"}\n";
}

// One client connection: commands until it closes. Returns false to stop.
void serve(int fd) {
    std::string line;
    while (recvLine(fd, &line)) {
        std::stringstream in(line);
        std::string cmd;
        in >> cmd;
        if (cmd == "ping") {
            sendText(fd, "OK pong\n");
        } else if (cmd == "netdrop") {
            std::string side;
            in >> side;
            sendText(fd, devkit_drop_link(side == "write") ? "OK\n"
                                                         : "ERR no AP link (not logged in or reconnecting)\n");
        } else if (cmd == "state") {
            std::string s = callOnGui([] { return g_gui->debugState(); });
            sendText(fd, "OK " + s + "\n");
        } else if (cmd == "perf") {
            std::string s = callOnGui([] { return Perf::report(); });
            sendText(fd, "OK " + s + "\n");
        } else if (cmd == "dns") {
            std::string name;
            int timeout = 0, retry = 0;
            in >> name >> timeout >> retry;
            sendText(fd, dns(name, timeout, retry));
        } else if (cmd == "wifi") {
            std::string sub;
            int value = 0;
            in >> sub >> value;
            sendText(fd, wifi(sub, value));
        } else if (cmd == "tap") {
            int x = 0, y = 0;
            in >> x >> y;
            Input::inject_tap(x, y);
            sendText(fd, "OK\n");
        } else if (cmd == "swipe") {
            int x1 = 0, y1 = 0, x2 = 0, y2 = 0, frames = 12;
            in >> x1 >> y1 >> x2 >> y2;
            if (!(in >> frames)) frames = 12;
            Input::inject_swipe(x1, y1, x2, y2, frames);
            sendText(fd, "OK\n");
        } else if (cmd == "rear") {
            in >> std::ws;
            std::vector<Input::RearStroke> strokes;
            Input::RearStroke s;
            if (isalpha(in.peek())) {
                std::string mode;
                in >> mode;
                const RearMode set = mode == "off" ? RearMode::Off
                                                   : mode == "gestures" ? RearMode::Gestures : RearMode::Scroll;
                sendText(fd, callOnGui([set] {
                    Input::setRearTouch(set);
                    return std::string("OK\n");
                }));
                continue;
            }
            while (in >> s.x1 >> s.y1 >> s.x2 >> s.y2 >> s.from >> s.ms) strokes.push_back(s);
            sendText(fd, callOnGui([strokes] {
                return std::string(Input::inject_rear(strokes) ? "OK\n"
                                                               : "ERR the rear panel is off, or no finger given\n");
            }));
        } else if (cmd == "press") {
            std::string names;
            in >> names;
            uint32_t mask = buttonMask(names);
            if (mask == 0) {
                sendText(fd, "ERR unknown button\n");
            } else {
                Input::inject_buttons(mask);
                sendText(fd, "OK\n");
            }
        } else if (cmd == "ui") {
            std::string sub, arg;
            in >> sub;
            std::getline(in, arg);
            if (!arg.empty() && arg[0] == ' ') arg.erase(0, 1);
            std::string r = callOnGui([sub, arg] {
                return g_gui->debugCommand(sub, arg) ? std::string("OK\n")
                                                     : std::string("ERR unknown ui command\n");
            });
            sendText(fd, r);
        } else if (cmd == "shot") {
            std::string bmp;
            if (screenshot(&bmp)) {
                sendBlob(fd, bmp);
            } else {
                sendText(fd, "ERR framebuffer unreadable or blank (under Vita3K use vita3k.ps1 shot)\n");
            }
        } else if (cmd == "log") {
            size_t bytes = 8192;
            in >> bytes;
            sendBlob(fd, log_tail(bytes));
        } else if (cmd == "get") {
            std::string path, data;
            in >> path;
            if (readFile(path, &data)) {
                sendBlob(fd, data);
            } else {
                sendText(fd, "ERR cannot read\n");
            }
        } else if (cmd == "put") {
            std::string path;
            size_t len = 0;
            in >> path >> len;
            if (path.empty() || len == 0 || len > 64 * 1024 * 1024) {
                sendText(fd, "ERR usage: put PATH LEN\n");
                return;
            }
            std::vector<char> buf(len);
            if (!recvAll(fd, buf.data(), len)) {
                return;
            }
            // Write beside the target, then swap, so a dropped transfer never
            // leaves a truncated eboot.bin behind.
            std::string tmp = path + ".part";
            SceUID out = sceIoOpen(tmp.c_str(), SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
            bool ok = out >= 0 && sceIoWrite(out, buf.data(), len) == static_cast<int>(len);
            if (out >= 0) sceIoClose(out);
            if (ok) {
                sceIoRemove(path.c_str());
                ok = sceIoRename(tmp.c_str(), path.c_str()) >= 0;
            }
            sendText(fd, ok ? "OK\n" : "ERR write failed\n");
        } else if (cmd == "relaunch") {
            sendText(fd, "OK\n");
            flush_logger();
            sceAppMgrLoadExec("app0:eboot.bin", NULL, NULL);
        } else if (cmd == "spclient") {
            // spclient <path> [<content-type> <len>]: the app's own token on
            // SPCLIENT_BASE + path, run on the network worker (the curl handle
            // is not shared across threads). The body follows the line; the
            // raw response comes back as a blob with the status in front.
            std::string path, ctype;
            size_t len = 0;
            in >> path >> ctype >> len;
            std::string body;
            if (len > 0 && len <= 1024 * 1024) {
                body.resize(len);
                if (!recvAll(fd, &body[0], len)) break;
            }
            if (path.empty() || path[0] != '/') {
                sendText(fd, "ERR path must start with /\n");
                continue;
            }
            auto res = std::make_shared<ApiResult>();
            auto done = std::make_shared<bool>(false);
            g_gui->net.post([path, ctype, body, res, done] {
                // "{user}" stands for the signed-in username; the path
                // "/pathfinder" posts the body to the web player's GraphQL.
                std::string p = path;
                size_t at = p.find("{user}");
                if (at != std::string::npos) p.replace(at, 6, g_gui->api.user());
                ApiResult r = p == "/pathfinder"
                    ? g_gui->api.pathfinder(body)
                    : g_gui->api.raw(p, body.empty() ? nullptr : &body,
                                     ctype.empty() ? nullptr : ctype.c_str());
                std::lock_guard<std::mutex> lk(g_mutex);
                *res = r;
                *done = true;
                g_cv.notify_all();
            }, true);
            std::unique_lock<std::mutex> lk(g_mutex);
            if (!g_cv.wait_for(lk, std::chrono::seconds(60), [&] { return *done; })) {
                sendText(fd, "ERR timeout\n");
                continue;
            }
            std::string blob = std::to_string(res->status) + "\n" + res->body;
            lk.unlock();
            sendBlob(fd, blob);
        } else if (cmd == "quit") {
            sendText(fd, "OK\n");
            if (fd == SCRIPT && !g_script.empty()) {   // the next launch goes on with it
                std::string rest;
                for (const auto &next : g_script) rest += next + "\n";
                writeFile(SCRIPT_FILE, SCE_O_TRUNC, rest.data(), rest.size());
                g_script.clear();
            }
            g_gui->isRunning = false;
        } else if (!cmd.empty()) {
            sendText(fd, "ERR unknown command\n");
        }
    }
}

void *serverMain(void *) {
    Threads::enter("devkit");
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0) {
        CSPOT_LOG(error, "devkit: socket failed");
        return nullptr;
    }
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    addr.sin_addr.s_addr = htonl(loopback_mode() ? INADDR_LOOPBACK : INADDR_ANY);
    if (bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0 ||
        listen(listener, 2) < 0) {
        CSPOT_LOG(error, "devkit: cannot listen on %d", PORT);
        close(listener);
        return nullptr;
    }
    CSPOT_LOG(info, "devkit: listening on port %d", PORT);
    // Blocking accept loop: vitasdk's select() never reports a listening
    // socket readable (same trap as bell's HTTPServer, see patch/bell).
    while (true) {
        // Real out-parameters: Vita3K's accept() writes them unconditionally
        // and a NULL here crashed the whole emulator on the first connection.
        sockaddr_in peer;
        socklen_t peerLen = sizeof(peer);
        int fd = accept(listener, reinterpret_cast<sockaddr *>(&peer), &peerLen);
        if (fd < 0) {
            sceKernelDelayThread(100000);
            continue;
        }
        // One client at a time: a peer that vanished without closing (Wi-Fi
        // asleep, PC gone) held the server in recv forever, and every later
        // connection queued behind it and timed out.
        struct timeval to;
        to.tv_sec = CLIENT_TIMEOUT_S;
        to.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof(to));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &to, sizeof(to));
        serve(fd);
        close(fd);
    }
    return nullptr;
}

void *scriptMain(void *) {
    Threads::enter("script");
    std::string text, line;
    if (!readFile(SCRIPT_FILE, &text)) return nullptr;
    sceIoRemove(SCRIPT_FILE);   // a crash must not come back at each launch
    std::stringstream lines(text);
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) g_script.push_back(line);
    }
    CSPOT_LOG(info, "devkit: %u lines of script", static_cast<unsigned>(g_script.size()));
    serve(SCRIPT);
    CSPOT_LOG(info, "devkit: end of the script");
    return nullptr;
}

}  // namespace

void start(GUI *gui) {
    g_gui = gui;
    SceIoStat st;
    if (sceIoGetstat(SCRIPT_FILE, &st) >= 0) start_pthread(scriptMain, nullptr, 0x10000);
    // A pthread: its callOnGui waits on a std::condition_variable.
    start_pthread(serverMain, nullptr, 0x10000);
}

bool pump(GUI *) {
    std::deque<std::shared_ptr<GuiCall>> calls;
    {
        std::lock_guard<std::mutex> g(g_mutex);
        calls.swap(g_calls);
    }
    for (auto &c : calls) {
        std::string r = c->fn();
        std::lock_guard<std::mutex> g(g_mutex);
        c->result = r;
        c->done = true;
    }
    if (!calls.empty()) {
        g_cv.notify_all();
    }
    return !calls.empty();
}

}  // namespace DevKit

#else

namespace DevKit {
void start(GUI *) {}
bool pump(GUI *) { return false; }
}  // namespace DevKit

#endif
