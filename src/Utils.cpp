#include "Utils.h"
#include <psp2/kernel/sysmem.h>
#include <stdio.h>
#include <curl/curl.h>
#include <mbedtls/ssl.h>
#include <jpeglib.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <psp2/io/dirent.h>
#include <psp2/io/stat.h>
#include <psp2/io/fcntl.h>
#include <pthread.h>
#include <algorithm>
#include <atomic>
#include <csetjmp>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <cstring>
#include <ctime>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <Logger.h>
#include "CliFile.h"
#include "Config.h"
#include "HttpRetry.h"

bool loopback_mode() {
    static int cached = -1;
    if (cached < 0) {
        SceIoStat st;
        cached = sceIoGetstat("ux0:data/cspot/loopback", &st) >= 0 ? 1 : 0;
    }
    return cached == 1;
}

#define STB_IMAGE_IMPLEMENTATION
#include "image/stb_image.h"


std::string cover_art_path(const std::string &url) {
    auto part = url.substr(url.find_last_of('/') + 1);
    auto end = part.find_first_of("?#");
    if (end != std::string::npos) part.resize(end);
    if (part.empty() || part == "." || part == ".." || part.find_first_of(":\\") != std::string::npos) return {};
    return "ux0:data/cspot/cache/" + part;
}

namespace {
std::mutex networkLock;   // the roots and the idle sessions

// The root certificates, decoded once. curl decodes all of them again for each
// connection, and keeps that copy for as long as the connection stays open.
// Several threads may read them: mbed TLS locks each key on its own.
mbedtls_x509_crt *trustedRoots() {
    static mbedtls_x509_crt roots;
    static bool ready = false;
    std::lock_guard<std::mutex> guard(networkLock);
    if (!ready) {
        mbedtls_x509_crt_init(&roots);
        ready = mbedtls_x509_crt_parse_file(&roots, TLS_CA_BUNDLE) >= 0;
        if (!ready) mbedtls_x509_crt_free(&roots);
    }
    return ready ? &roots : nullptr;
}

CURLcode useTrustedRoots(CURL *, void *config, void *) {
    auto *roots = trustedRoots();
    if (!roots) return CURLE_SSL_CACERT_BADFILE;
    mbedtls_ssl_conf_ca_chain(static_cast<mbedtls_ssl_config *>(config), roots, nullptr);
    return CURLE_OK;
}

// A curl handle and when it last answered. It keeps its connections and TLS
// sessions, so the next request to the same host skips the handshake.
struct Session {
    CURL *handle = nullptr;
    time_t answeredAt = 0;   // wall clock: it runs while the console sleeps

    // After a sleep or a change of Wi-Fi a connection can be dead without curl
    // seeing it, and the request would wait for its whole timeout.
    void prepare(time_t maxIdleS) {
        const time_t idle = time(nullptr) - answeredAt;
        if (idle < 0 || idle > maxIdleS) close();
        if (!handle) handle = curl_easy_init();
    }

    void close() {
        curl_easy_cleanup(handle);
        handle = nullptr;
    }
};
constexpr time_t MAX_IDLE_S = 60;
// A command to another device is never sent twice: it only trusts a connection
// that just answered.
constexpr time_t MAX_COMMAND_IDLE_S = 10;

// Handles shared by the threads that make the same kind of request.
class SessionPool {
 public:
    Session take() {
        std::lock_guard<std::mutex> guard(lock_);
        if (idle_.empty()) return {};
        Session session = idle_.back();
        idle_.pop_back();
        return session;
    }
    void give(const Session &session) {
        if (!session.handle) return;
        std::lock_guard<std::mutex> guard(lock_);
        idle_.push_back(session);
    }

 private:
    std::mutex lock_;
    std::vector<Session> idle_;
};
SessionPool apiSessions;
SessionPool imageSessions;   // the covers' hosts keep their connections

// The TLS sessions of every handle: a new connection to a known host skips the
// certificates, also after Session::close(). Connections stay with their handle.
CURLSH *sharedTls() {
    static std::mutex locks[CURL_LOCK_DATA_LAST];
    static CURLSH *share = [] {
        CURLSH *made = curl_share_init();
        curl_lock_function lock = [](CURL *, curl_lock_data data, curl_lock_access, void *) { locks[data].lock(); };
        curl_unlock_function unlock = [](CURL *, curl_lock_data data, void *) { locks[data].unlock(); };
        curl_share_setopt(made, CURLSHOPT_LOCKFUNC, lock);
        curl_share_setopt(made, CURLSHOPT_UNLOCKFUNC, unlock);
        curl_share_setopt(made, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
        return made;
    }();
    return share;
}
}  // namespace

// A state the console never reported is not trusted: the emulator has none.
bool network_up() {
    static std::atomic<bool> seen{false};
    int state = SCE_NETCTL_STATE_DISCONNECTED;
    const bool up = sceNetCtlInetGetState(&state) >= 0 && state == SCE_NETCTL_STATE_CONNECTED;
    if (up) seen = true;
    return up || !seen;
}

void curl_apply_tls(void *handle) {
    CURL *h = static_cast<CURL *>(handle);
    curl_easy_setopt(h, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(h, CURLOPT_CAINFO, nullptr);
    curl_easy_setopt(h, CURLOPT_SSL_CTX_FUNCTION, useTrustedRoots);
    curl_easy_setopt(h, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(h, CURLOPT_SHARE, sharedTls());
}

namespace {
struct Response {
    uint8_t *data = nullptr;
    size_t size = 0;
    ~Response() { free(data); }

    static size_t receive(char *src, size_t width, size_t count, void *context) {
        auto &out = *static_cast<Response *>(context);
        constexpr size_t limit = 8U << 20;
        if (!width || count > (limit - out.size) / width) return 0;
        size_t n = count * width;
        auto *space = static_cast<uint8_t *>(realloc(out.data, out.size + n + 1));
        if (!space) return 0;
        out.data = space;
        memcpy(space + out.size, src, n);
        out.size += n;
        space[out.size] = 0;
        return n;
    }
};

// Reset the options, keeping connections alive for a worker's next request.
// Never log a URL, header or response body. All three can contain credentials.
int requestOnce(Session *session, time_t maxIdleS, const char *url, uint8_t **bytes, long *status,
                curl_off_t *retryAfterS, const Headers &headers, const char *method, const std::string *body,
                bool requireOK, bool compressed) {
    *bytes = nullptr;
    *status = 0;
    session->prepare(maxIdleS);
    CURL *handle = session->handle;
    if (!handle) return 0;
    Response response;
    curl_easy_reset(handle);
    curl_apply_tls(handle);
    curl_easy_setopt(handle, CURLOPT_URL, url);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(handle, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, Response::receive);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(handle, CURLOPT_CUSTOMREQUEST, method);
    if (compressed) curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "gzip");
    if (body) {
        // Binary protobuf POSTs and empty PUTs both need the explicit length.
        curl_easy_setopt(handle, CURLOPT_POSTFIELDS, body->data());
        curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE, static_cast<long>(body->size()));
    }
    curl_slist *fields = nullptr;
    for (const auto &header : headers) {
        auto *tail = curl_slist_append(fields, header.c_str());
        if (!tail) {
            curl_slist_free_all(fields);
            return 0;
        }
        fields = tail;
    }
    curl_easy_setopt(handle, CURLOPT_HTTPHEADER, fields);
    auto result = curl_easy_perform(handle);
    curl_slist_free_all(fields);
    if (result != CURLE_OK) {
        CSPOT_LOG(error, "Transfer failed: %s", curl_easy_strerror(result));
        session->close();
        return 0;
    }
    session->answeredAt = time(nullptr);
    long code = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_getinfo(handle, CURLINFO_RETRY_AFTER, retryAfterS);
#ifdef SPOTIVITA_DEVKIT
    // The host alone: the rest of a URL can hold a name or a token.
    double name = 0, tcp = 0, tls = 0, first = 0, all = 0;
    curl_easy_getinfo(handle, CURLINFO_NAMELOOKUP_TIME, &name);
    curl_easy_getinfo(handle, CURLINFO_CONNECT_TIME, &tcp);
    curl_easy_getinfo(handle, CURLINFO_APPCONNECT_TIME, &tls);
    curl_easy_getinfo(handle, CURLINFO_STARTTRANSFER_TIME, &first);
    curl_easy_getinfo(handle, CURLINFO_TOTAL_TIME, &all);
    curl_off_t received = 0;
    curl_easy_getinfo(handle, CURLINFO_SIZE_DOWNLOAD_T, &received);
    const std::string address(url);
    const size_t host = address.find("//") + 2;
    CSPOT_LOG(info, "http %ld %s %u B (%d received): name %d, tcp %d, tls %d, first %d, end %d ms", code,
              address.substr(host, address.find('/', host) - host).c_str(), static_cast<unsigned>(response.size),
              static_cast<int>(received),
              static_cast<int>(name * 1000), static_cast<int>(tcp * 1000), static_cast<int>(tls * 1000),
              static_cast<int>(first * 1000), static_cast<int>(all * 1000));
#endif
    *status = code;
    if (requireOK && code != 200) return 0;
    *bytes = std::exchange(response.data, nullptr);
    return static_cast<int>(response.size);
}

// `reads`: it changes nothing over there, and can be sent twice.
int request(Session *session, time_t maxIdleS, const char *url, uint8_t **bytes, long *status, const Headers &headers,
            const char *method, const std::string *body, bool reads, bool requireOK, bool compressed = true) {
    long code = 0;
    curl_off_t retryAfterS = 0;
    auto ask = [&] {
        return requestOnce(session, maxIdleS, url, bytes, &code, &retryAfterS, headers, method, body, requireOK,
                           compressed);
    };
    int size = ask();
    const int64_t pauseMs = reads ? http_retry_ms(code, retryAfterS) : -1;
    if (pauseMs >= 0) {
        CSPOT_LOG(info, "HTTP %ld, asking again in %d ms", code, static_cast<int>(pauseMs));
        free(*bytes);
        sceKernelDelayThread(static_cast<SceUInt>(pauseMs * 1000));
        size = ask();
    }
    if (status) *status = code;
    return size;
}
}  // namespace

int download(const char *url, uint8_t **bytes, const char *method, std::string postData,
             Headers headers, long *status) {
    Session session = apiSessions.take();
    const bool reads = strcmp(method, "GET") == 0;
    auto *body = postData.empty() && reads ? nullptr : &postData;
    const time_t maxIdle = reads ? MAX_IDLE_S : MAX_COMMAND_IDLE_S;
    int size = request(&session, maxIdle, url, bytes, status, headers, method, body, reads, false);
    apiSessions.give(session);
    return size;
}

int spclient_get(const char *url, const std::string &bearer, uint8_t **bytes, long *status,
                 const char *accept, const std::string *body, const char *contentType) {
    static Session session;  // owned by the network worker
    Headers fields;
    if (!bearer.empty()) fields.push_back("Authorization: Bearer " + bearer);
    if (accept) fields.push_back(std::string("Accept: ") + accept);
    if (body && contentType) fields.push_back(std::string("Content-Type: ") + contentType);
    return request(&session, MAX_IDLE_S, url, bytes, status, fields, body ? "POST" : "GET", body, true, true);
}

std::string redirect_of(const char *url) {
    CURL *handle = curl_easy_init();
    if (!handle) return "";
    curl_apply_tls(handle);
    curl_easy_setopt(handle, CURLOPT_URL, url);
    curl_easy_setopt(handle, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, 20L);
    const CURLcode result = curl_easy_perform(handle);
    char *target = nullptr;
    if (result == CURLE_OK) curl_easy_getinfo(handle, CURLINFO_REDIRECT_URL, &target);
    else CSPOT_LOG(error, "Transfer failed: %s", curl_easy_strerror(result));
    const std::string out = target ? target : "";
    curl_easy_cleanup(handle);
    return out;
}

int image_get(const char *url, uint8_t **bytes) {
    Session session = imageSessions.take();
    int size = request(&session, MAX_IDLE_S, url, bytes, nullptr, {}, "GET", nullptr, true, true, false);
    imageSessions.give(session);
    return size;
}

bool LoadTextureFromFile(const char *filename, vita2d_texture **texture, int *width, int *height) {
    std::string bytes;
    Picture image;
    if (read_file(filename, &bytes)) image = decode_image(bytes, 1024);
    *width = image.w;
    *height = image.h;
    *texture = Render::texture_from_rgba(image.rgba.data(), image.w, image.h);
    return *texture != nullptr;
}

namespace {
// libjpeg reports a broken file by calling this, which must not return.
struct JpegErrors {
    jpeg_error_mgr base;
    jmp_buf escape;
    static void fail(j_common_ptr jpeg) { longjmp(reinterpret_cast<JpegErrors *>(jpeg->err)->escape, 1); }
    static void quiet(j_common_ptr) {}
};

// Nearly every picture is a 300 or 640 px JPEG shown at 48 to 378. libjpeg can
// decode straight to eighths of the size, which skips most of the work.
bool decodeJpeg(const std::string &bytes, int maxSide, Picture *out) {
    jpeg_decompress_struct jpeg;
    JpegErrors errors;
    jpeg.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = JpegErrors::fail;
    errors.base.output_message = JpegErrors::quiet;
    jpeg_create_decompress(&jpeg);
    if (setjmp(errors.escape)) {
        jpeg_destroy_decompress(&jpeg);
        return false;
    }
    jpeg_mem_src(&jpeg, reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size());
    jpeg_read_header(&jpeg, TRUE);
    const unsigned side = std::max(jpeg.image_width, jpeg.image_height);
    if (side > 4096) longjmp(errors.escape, 1);
    jpeg.scale_denom = 8;
    jpeg.scale_num = std::clamp<unsigned>((static_cast<unsigned>(maxSide) * 8 + side - 1) / side, 1, 8);
    jpeg.out_color_space = JCS_EXT_RGBA;
    jpeg_start_decompress(&jpeg);
    out->w = static_cast<int>(jpeg.output_width);
    out->h = static_cast<int>(jpeg.output_height);
    out->rgba.resize(static_cast<size_t>(out->w) * out->h * 4);
    while (jpeg.output_scanline < jpeg.output_height) {
        JSAMPROW row = out->rgba.data() + static_cast<size_t>(jpeg.output_scanline) * out->w * 4;
        jpeg_read_scanlines(&jpeg, &row, 1);
    }
    jpeg_finish_decompress(&jpeg);
    jpeg_destroy_decompress(&jpeg);
    return true;
}
}  // namespace

Picture decode_image(const std::string &bytes, int maxSide) {
    Picture image;
    const bool jpeg = bytes.size() > 2 && bytes[0] == '\xff' && bytes[1] == '\xd8';
    if (!jpeg || !decodeJpeg(bytes, maxSide, &image)) {
        image = {};
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
            stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()), static_cast<int>(bytes.size()),
                                  &image.w, &image.h, nullptr, STBI_rgb_alpha), stbi_image_free);
        if (!pixels) return {};
        image.rgba.assign(pixels.get(), pixels.get() + static_cast<size_t>(image.w) * image.h * 4);
    }
    return shrink(image, maxSide);
}

bool read_file(const std::string &path, std::string *out) {
    return CliFile().readFile(path, *out) && !out->empty();
}

void remove_files(const std::string &dir, const std::string &name) {
    SceUID d = sceIoDopen(dir.c_str());
    if (d < 0) return;
    std::vector<std::string> names;
    SceIoDirent e;
    while (memset(&e, 0, sizeof(e)), sceIoDread(d, &e) > 0) {
        const std::string found = e.d_name;
        if (SCE_S_ISDIR(e.d_stat.st_mode)) continue;
        if (name.empty() || found == name || found.compare(0, name.size() + 1, name + ".") == 0) names.push_back(found);
    }
    sceIoDclose(d);
    for (const auto &found : names) sceIoRemove((dir + "/" + found).c_str());
}

void prune_dir(const char *dir, size_t keep) {
    SceUID d = sceIoDopen(dir);
    if (d < 0) return;
    using Age = std::tuple<int, int, int, int, int, int>;
    std::vector<std::pair<Age, std::string>> files;
    SceIoDirent e;
    while (memset(&e, 0, sizeof(e)), sceIoDread(d, &e) > 0) {
        const SceDateTime &t = e.d_stat.st_mtime;
        if (SCE_S_ISDIR(e.d_stat.st_mode)) continue;
        files.push_back({Age(t.year, t.month, t.day, t.hour, t.minute, t.second), e.d_name});
    }
    sceIoDclose(d);
    if (files.size() <= keep) return;
    std::sort(files.begin(), files.end());
    // Half of them at once, so that this does not run at every start.
    files.resize(files.size() - keep / 2);
    for (const auto &file : files) sceIoRemove((std::string(dir) + "/" + file.second).c_str());
    CSPOT_LOG(info, "%s: %d old files removed", dir, static_cast<int>(files.size()));
}

bool start_pthread(void *(*fn)(void *), void *arg, size_t stack_size) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, stack_size);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t tid;
    int rc = pthread_create(&tid, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    return rc == 0;
}

bool init_network() {
    if (sceSysmoduleLoadModule(SCE_SYSMODULE_NET) < 0) return false;
    SceNetInitParam params{};
    params.size = 2 << 20;
    auto pool = sceKernelAllocMemBlock("Spotivita network", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, params.size, nullptr);
    if (pool < 0) return false;
    if (sceKernelGetMemBlockBase(pool, &params.memory) >= 0 && sceNetInit(&params) >= 0) {
        if (sceNetCtlInit() >= 0) return true;
        sceNetTerm();
    }
    sceKernelFreeMemBlock(pool);
    return false;
}
