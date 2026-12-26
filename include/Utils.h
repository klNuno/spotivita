#pragma once

#include <psp2/appmgr.h>
#include "Picture.h"
#include "Render.h"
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
// A whole file. False when it is missing, unreadable or empty.
bool read_file(const std::string &path, std::string *out);
// Past `keep` files, removes the oldest until half of that is left.
void prune_dir(const char *dir, size_t keep);
bool init_network();
// Synchronous boot-stage marker: appends a line to ux0:data/cspot/stage.txt with
// sceIo (open/write/close) so the trail survives a hang/GPU-wedge, unlike the
// buffered text logger. Used to pin down where startup blocks on-device.
void dbg_mark(const char *s);
// True when ux0:data/cspot/loopback exists: every listening socket stays on
// 127.0.0.1 and Zeroconf is skipped. Used under Vita3K, where a socket bound to
// all interfaces would raise the Windows firewall prompt on the host.
bool loopback_mode();
// Detached thread through pthread-embedded. Any thread that waits on a
// std::condition_variable must be created this way: pthread_cond_wait checks
// cancellation through the calling thread's pthread record, which a raw
// sceKernelCreateThread thread does not have (NULL write, then a crash).
bool start_pthread(void *(*fn)(void *), void *arg, size_t stack_size);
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
// An image over the image worker's own persistent handle (image worker only).
int image_get(const char *url, uint8_t **return_buffer);
bool cache_cover_art(const std::string &url, const uint8_t *buffer, uint32_t length);
std::string cover_art_path(const std::string &url);
