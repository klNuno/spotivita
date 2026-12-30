// Spotify Connect (Zeroconf) login, from cspot's src/ZeroconfAuthenticator.cpp
// (GPL-3.0-or-later, feelfreelinux, alufers and contributors) at the pinned
// submodule commit. Spotivita adds the mDNS responder below (no dns_sd on the
// Vita), the per-install deviceId from src/DeviceId.cpp and checks on the
// addUser request, whose reply says when it is not taken. The /spotify_info
// reply is cspot's, so phones see the same device as before.

#include "ZeroconfAuthenticator.h"
#include "ConfigJSON.h"
#include "ConstantParameters.h"
#include "JSONObject.h"
#include "Logger.h"

// The phone derives the blob key from the deviceID served below: it must be the
// one that the login uses, deviceId of src/DeviceId.cpp.

#ifdef VITA
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <vector>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include "MdnsPacket.h"

namespace Threads { void enter(const char *name); }

// ----------------------------------------------------------------------------
// Minimal mDNS responder for the PS Vita.
//
// vitasdk ships no Bonjour / dns_sd, so a thread of its own announces the
// Spotify Connect service (_spotify-connect._tcp: PTR + SRV + TXT + A) and
// answers the phones that ask for it, while the login screen waits.
// MdnsPacket.h says what to answer and how often.
// ----------------------------------------------------------------------------
namespace {

void put_name(std::vector<uint8_t>& b, const std::string& name) {
    size_t start = 0;
    while (start < name.size()) {
        size_t dot = name.find('.', start);
        if (dot == std::string::npos) dot = name.size();
        size_t len = dot - start;
        b.push_back(static_cast<uint8_t>(len));
        for (size_t i = start; i < dot; i++) b.push_back(static_cast<uint8_t>(name[i]));
        start = dot + 1;
    }
    b.push_back(0);
}

std::vector<uint8_t> build_announcement(const std::string& instanceLabel,
                                        const std::string& host,
                                        uint16_t port,
                                        const uint8_t ip[4]) {
    const std::string svc = "_spotify-connect._tcp.local";
    const std::string inst = instanceLabel + "." + svc;

    std::vector<uint8_t> b;
    auto u16 = [&](uint16_t v) { b.push_back(v >> 8); b.push_back(v & 0xff); };
    auto u32 = [&](uint32_t v) {
        b.push_back((v >> 24) & 0xff); b.push_back((v >> 16) & 0xff);
        b.push_back((v >> 8) & 0xff);  b.push_back(v & 0xff);
    };

    // header: response + authoritative, 4 answers
    u16(0); u16(0x8400); u16(0); u16(4); u16(0); u16(0);

    // PTR  _spotify-connect._tcp.local -> instance
    put_name(b, svc); u16(12); u16(0x0001); u32(4500);
    { std::vector<uint8_t> rd; put_name(rd, inst);
      u16(static_cast<uint16_t>(rd.size())); b.insert(b.end(), rd.begin(), rd.end()); }

    // SRV  instance -> host:port (cache-flush bit set)
    put_name(b, inst); u16(33); u16(0x8001); u32(120);
    { std::vector<uint8_t> rd;
      auto p16 = [&](uint16_t v) { rd.push_back(v >> 8); rd.push_back(v & 0xff); };
      p16(0); p16(0); p16(port); put_name(rd, host);
      u16(static_cast<uint16_t>(rd.size())); b.insert(b.end(), rd.begin(), rd.end()); }

    // TXT  instance
    put_name(b, inst); u16(16); u16(0x8001); u32(4500);
    { std::vector<uint8_t> rd;
      auto add = [&](const std::string& s) {
          rd.push_back(static_cast<uint8_t>(s.size()));
          rd.insert(rd.end(), s.begin(), s.end());
      };
      add("VERSION=1.0"); add("CPath=/spotify_info"); add("Stack=SP");
      u16(static_cast<uint16_t>(rd.size())); b.insert(b.end(), rd.begin(), rd.end()); }

    // A  host -> ip
    put_name(b, host); u16(1); u16(0x8001); u32(120);
    u16(4);
    b.push_back(ip[0]); b.push_back(ip[1]); b.push_back(ip[2]); b.push_back(ip[3]);

    return b;
}

bool get_local_ip(uint8_t out[4]) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;
    struct sockaddr_in dst; memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;
    dst.sin_port = htons(53);
    dst.sin_addr.s_addr = inet_addr("8.8.8.8");
    bool ok = false;
    if (connect(s, reinterpret_cast<sockaddr*>(&dst), sizeof dst) == 0) {
        struct sockaddr_in local; socklen_t len = sizeof local;
        if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
            memcpy(out, &local.sin_addr.s_addr, 4);
            ok = true;
        }
    }
    close(s);
    return ok;
}

const char SERVICE[] = "_spotify-connect._tcp.local";

uint16_t g_port = 0;
char g_instance[64] = {0};
std::atomic<bool> g_advertise{false};
std::atomic<bool> g_running{false};

// A socket that hears the questions sent to the mDNS group, or -1.
int open_mdns_socket() {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
    struct sockaddr_in here; memset(&here, 0, sizeof here);
    here.sin_family = AF_INET;
    here.sin_port = htons(5353);
    here.sin_addr.s_addr = htonl(INADDR_ANY);
    struct ip_mreq group; memset(&group, 0, sizeof group);
    group.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
    group.imr_interface.s_addr = htonl(INADDR_ANY);
    if (bind(s, reinterpret_cast<sockaddr*>(&here), sizeof here) < 0 ||
        setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &group, sizeof group) < 0) {
        close(s);
        return -1;
    }
    int ttl = 255;   // what mDNS asks for
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    // Do not hear ourselves.
    int loop = 0;
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof loop);
    return s;
}

// Announces and answers until the login, or until the address changes.
void serve_mdns(int s, const uint8_t ip[4]) {
    struct sockaddr_in group; memset(&group, 0, sizeof group);
    group.sin_family = AF_INET;
    group.sin_port = htons(5353);
    group.sin_addr.s_addr = inet_addr("224.0.0.251");
    const auto packet = build_announcement(g_instance, "cspot-vita.local", g_port, ip);
    auto send = [&] {
        sendto(s, packet.data(), packet.size(), 0, reinterpret_cast<sockaddr*>(&group), sizeof group);
    };

    mdns::Pace pace;
    uint8_t buf[1500];
    while (g_advertise) {
        const uint64_t now = sceKernelGetProcessTimeWide();
        if (pace.announce(now)) {
            uint8_t current[4];
            if (!get_local_ip(current) || memcmp(current, ip, sizeof current) != 0) return;
            send();
        }
        // Up to two seconds: a login must not wait long for this thread to stop.
        const uint64_t wait = std::min<uint64_t>(pace.wait(now) + 1000, 2000000);
        struct timeval limit;
        limit.tv_sec = wait / 1000000;
        limit.tv_usec = wait % 1000000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
        struct sockaddr_in from; socklen_t length = sizeof from;
        const int n = recvfrom(s, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &length);
        // Not a wait that ended: a socket that lost its network fails at once.
        if (n < 0 && errno != EAGAIN && errno != ETIMEDOUT) sceKernelDelayThread(200000);
        if (n > 0 && mdns::asks_for(buf, static_cast<size_t>(n), SERVICE) &&
            pace.answer(sceKernelGetProcessTimeWide())) {
            send();
        }
    }
}

// std::thread throws std::system_error on vitasdk (the libstdc++ gthread layer
// is not active), so this runs on a SceKernel thread.
int mdns_thread(SceSize, void*) {
    Threads::enter("mdns");
    do {
        while (g_advertise) {
            uint8_t ip[4];
            int s = get_local_ip(ip) ? open_mdns_socket() : -1;
            if (s < 0) {   // no Wi-Fi yet
                sceKernelDelayThread(1000000);
                continue;
            }
            CSPOT_LOG(info, "mdns: advertising _spotify-connect._tcp on port %d", static_cast<int>(g_port));
            serve_mdns(s, ip);
            close(s);
        }
        g_running = false;
        // Asked for again while this thread was leaving.
    } while (g_advertise && !g_running.exchange(true));
    return sceKernelExitDeleteThread(0);
}

}  // namespace

void spotivita_advertise(bool on) {
    g_advertise = on;
    if (!on || g_port == 0 || g_running.exchange(true)) return;
    int id = sceKernelCreateThread("mdns", mdns_thread, 0x10000100, 0x4000, 0, 0, NULL);
    if (id < 0 || sceKernelStartThread(id, 0, NULL) < 0) {
        CSPOT_LOG(error, "mdns: could not start");
        g_running = false;
    }
}

void ZeroconfAuthenticator::announce(uint16_t port) {
    g_port = port;
    strncpy(g_instance, configMan->deviceName.c_str(), sizeof(g_instance) - 1);
    spotivita_advertise(true);
}
#endif  // VITA

ZeroconfAuthenticator::ZeroconfAuthenticator(authCallback callback) : gotBlobCallback(std::move(callback)) {
    crypto.dhInit();
}

// Spotivita: upstream answered OK to a login before it looked at it.
std::string ZeroconfAuthenticator::answer(HttpRequest &request) {
    if (request.path != "/spotify_info") return "";
    if (request.method == "GET") {
        CSPOT_LOG(info, "A phone asks what this is");
        return buildJsonInfo();
    }
    if (request.method != "POST") return "";
    CSPOT_LOG(info, "A phone sends a login");
    const bool taken = handleAddUser(request.fields);
    JSONObject obj;
    obj["status"] = taken ? 101 : 202;
    obj["spotifyError"] = 0;
    obj["statusString"] = taken ? "ERROR-OK" : "ERROR-LOGIN-FAILED";
    return obj.toString();
}

bool ZeroconfAuthenticator::handleAddUser(std::map<std::string, std::string>& queryData)
{
    auto username = queryData["userName"];
    auto blobString = queryData["blob"];
    auto clientKeyString = queryData["clientKey"];

    auto clientKeyBytes = crypto.base64Decode(clientKeyString);
    auto blobBytes = crypto.base64Decode(blobString);

    // Spotivita: a DH public key takes at most 96 bytes (fewer with leading
    // zeros dropped). LoginBlob checks the rest.
    if (clientKeyBytes.empty() || clientKeyBytes.size() > 96) {
        CSPOT_LOG(error, "Zeroconf: malformed addUser request ignored");
        return false;
    }

    // Generated secret based on earlier generated DH
    auto secretKey = crypto.dhCalculateShared(clientKeyBytes);

    auto loginBlob = std::make_shared<LoginBlob>();

    std::string deviceIdStr = deviceId;

    return loginBlob->loadZeroconf(blobBytes, secretKey, deviceIdStr, username) && gotBlobCallback(loginBlob);
}

std::string ZeroconfAuthenticator::buildJsonInfo()
{
    // Encode publicKey into base64
    auto encodedKey = crypto.base64Encode(crypto.publicKey);

    JSONObject obj;
    obj["status"] = 101;
    obj["statusString"] = "OK";
    obj["version"] = protocolVersion;
    obj["spotifyError"] = 0;
    obj["libraryVersion"] = swVersion;
    obj["accountReq"] = "PREMIUM";
    obj["brandDisplayName"] = brandName;
    obj["modelDisplayName"] = configMan->deviceName.c_str();
    obj["voiceSupport"] = "NO";
    obj["availability"] = "";
    obj["productID"] = 0;
    obj["tokenType"] = "default";
    obj["groupStatus"] = "NONE";
    obj["resolverVersion"] = "0";
    // The client the phone's credentials are for: login5 is asked with the same
    // one (CLIENT_ID_ANDROID, include/Config.h).
    obj["clientID"] = "65b708073fc0480ea92a077233ca87bd";
    obj["scope"] = "streaming,client-authorization-universal";
    obj["activeUser"] = "";
    obj["deviceID"] = deviceId;
    obj["remoteName"] = configMan->deviceName.c_str();
    obj["publicKey"] = encodedKey;
    obj["deviceType"] = "SPEAKER";
    return obj.toString();
}
