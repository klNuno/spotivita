#pragma once

#include <psp2/appmgr.h>
#include "Picture.h"
#include "Render.h"
#include <ctime>
#include <string>
#include <vector>
#include <utility>

// Older SDKs only declare the system event, not the application event.
#ifndef SCE_APP_MGR_MAX_EVENT_PARM_LENGTH
struct SceAppMgrEvent {
    int event;
    SceUID appId;
    char param[56];
};
#define SCE_APP_EVENT_ON_ACTIVATE 0x10000001
#define SCE_APP_EVENT_ON_DEACTIVATE 0x10000002
#define SCE_APP_EVENT_ON_RESUME 0x10000003
#define SCE_APP_EVENT_REQUEST_QUIT 0x20000001
#endif
static_assert(sizeof(SceAppMgrEvent) == 64);
extern "C" int sceAppMgrReceiveEvent(SceAppMgrEvent *event);
extern "C" SceInt32 sceNotificationUtilBgAppInitialize();

// HTTP Headers
typedef std::vector<std::string> Headers;

// GUI thread: PNG/JPEG file to a new texture.
bool LoadTextureFromFile(const char* filename, vita2d_texture** out_texture, int* out_width, int* out_height);
// PNG or JPEG file contents, at most maxSide pixels a side (any thread). Empty
// when they are neither.
Picture decode_image(const std::string &bytes, int maxSide);
// A whole file, as CliFile saved it. False when it is missing, unreadable or empty.
bool read_file(const std::string &path, std::string *out);
// The files of a directory: all of them, or `name` with what an interrupted
// save of it left (name.old, name.3.tmp).
void remove_files(const std::string &dir, const std::string &name = "");
// Past `keep` files, removes the oldest until half of that is left.
void prune_dir(const char *dir, size_t keep);
bool init_network();
// A Vita left empty for long starts again years back, where no certificate is
// valid yet. This app did not exist before 2026.
inline bool clockIsWrong() { return time(nullptr) < 1767225600; }
constexpr char CLOCK_IS_WRONG[] = "The date of this Vita is wrong. Set it in the console's settings.";
// True when ux0:data/cspot/loopback exists: every listening socket stays on
// 127.0.0.1 and Zeroconf is skipped. Used under Vita3K, where a socket bound to
// all interfaces would raise the Windows firewall prompt on the host.
bool loopback_mode();
// Detached thread through pthread-embedded. Any thread that waits on a
// std::condition_variable must be created this way: pthread_cond_wait checks
// cancellation through the calling thread's pthread record, which a raw
// sceKernelCreateThread thread does not have (NULL write, then a crash).
bool start_pthread(void *(*fn)(void *), void *arg, size_t stack_size);
// False once the console lost the network it had.
bool network_up();
// Same user agent and TLS checks as download(), for a curl handle made
// elsewhere (the dealer websocket).
void curl_apply_tls(void *curlHandle);
// *status (optional) receives the HTTP status, or 0 when the transfer itself
// failed (DNS, TLS, timeout).
int download(const char *url, uint8_t **return_buffer, const char *method = "GET",
             std::string post_data = "", Headers headers = {}, long *status = nullptr);
// GET over a PERSISTENT, reused curl handle (keep-alive). A burst of playlist
// name lookups all hit the same host (spclient), so reusing one connection
// means a single DNS resolve + TLS handshake instead of one per request. The
// Vita's resolver chokes on rapid getaddrinfo bursts and the socket churn
// starves the Mercury link into a crash; one reused connection avoids it.
// With a body it POSTs it as contentType (protobuf requests such as the
// collection pages).
int spclient_get(const char *url, const std::string &bearer, uint8_t **return_buffer,
                 long *status = nullptr, const char *accept = nullptr,
                 const std::string *body = nullptr, const char *contentType = nullptr);
// Where this page sends a browser. Empty when it does not answer.
std::string redirect_of(const char *url);
// An image, over connections of their own (any thread).
int image_get(const char *url, uint8_t **return_buffer);
std::string cover_art_path(const std::string &url);
