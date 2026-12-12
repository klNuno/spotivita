#include "Utils.h"
#include <psp2/kernel/sysmem.h>
#include <curl/curl.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <psp2/io/stat.h>
#include <psp2/io/fcntl.h>
#include <pthread.h>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <cstring>
#include <string>
#include <Logger.h>
#include "Config.h"

void dbg_mark(const char *s) {
    SceUID fd = sceIoOpen("ux0:data/cspot/stage.txt",
                          SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd >= 0) {
        sceIoWrite(fd, s, strlen(s));
        sceIoWrite(fd, "\n", 1);
        sceIoClose(fd);
    }
}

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

bool cache_cover_art(const std::string &url, const uint8_t *buffer, uint32_t length) {
    auto path = cover_art_path(url);
    FILE *file = fopen(path.c_str(), "wb");
    if (!file) return false;
    bool complete = fwrite(buffer, 1, length, file) == length;
    if (fclose(file) == 0 && complete) return true;
    remove(path.c_str());
    return false;
}

void curl_apply_tls(void *handle) {
    CURL *h = static_cast<CURL *>(handle);
    curl_easy_setopt(h, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(h, CURLOPT_CAINFO, TLS_CA_BUNDLE);
    curl_easy_setopt(h, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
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
int request(CURL *handle, const char *url, uint8_t **bytes, long *status, const Headers &headers,
            const char *method, const std::string *body, bool requireOK) {
    *bytes = nullptr;
    if (status) *status = 0;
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
        return 0;
    }
    long code = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &code);
    if (status) *status = code;
    if (requireOK && code != 200) return 0;
    *bytes = std::exchange(response.data, nullptr);
    return static_cast<int>(response.size);
}
}  // namespace

int download(const char *url, uint8_t **bytes, const char *method, std::string postData,
             Headers headers, long *status) {
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> connection(curl_easy_init(), curl_easy_cleanup);
    auto *body = postData.empty() && strcmp(method, "GET") == 0 ? nullptr : &postData;
    return request(connection.get(), url, bytes, status, headers, method, body, false);
}

int spclient_get(const char *url, const std::string &bearer, uint8_t **bytes, long *status,
                 const char *accept, const std::string *body, const char *contentType) {
    static CURL *session = nullptr;  // owned by the network worker
    if (!session) session = curl_easy_init();
    Headers fields;
    if (!bearer.empty()) fields.push_back("Authorization: Bearer " + bearer);
    if (accept) fields.push_back(std::string("Accept: ") + accept);
    if (body && contentType) fields.push_back(std::string("Content-Type: ") + contentType);
    return request(session, url, bytes, status, fields, body ? "POST" : "GET", body, true);
}

int image_get(const char *url, uint8_t **bytes) {
    static CURL *session = nullptr;  // owned by the image worker
    if (!session) session = curl_easy_init();
    return request(session, url, bytes, nullptr, {}, "GET", nullptr, true);
}

bool LoadTextureFromFile(const char *filename, vita2d_texture **texture, int *width, int *height) {
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> rgba(
        stbi_load(filename, width, height, nullptr, STBI_rgb_alpha), stbi_image_free);
    *texture = rgba ? Render::texture_from_rgba(rgba.get(), *width, *height) : nullptr;
    return *texture != nullptr;
}

uint8_t *decode_image(const uint8_t *buf, size_t len, int max_side, int *w, int *h) {
    int iw = 0, ih = 0;
    unsigned char *px = stbi_load_from_memory(buf, static_cast<int>(len), &iw, &ih, NULL, 4);
    if (px == NULL) {
        return NULL;
    }
    int f = 1;
    while (iw / f > max_side || ih / f > max_side) {
        f++;
    }
    if (f == 1) {
        *w = iw;
        *h = ih;
        return px;
    }
    // Box filter: a 640 px cover drawn at 190 px wastes VRAM and upload time.
    int ow = iw / f, oh = ih / f;
    uint8_t *out = static_cast<uint8_t *>(malloc(static_cast<size_t>(ow) * oh * 4));
    if (out == NULL) {
        stbi_image_free(px);
        return NULL;
    }
    for (int y = 0; y < oh; y++) {
        for (int x = 0; x < ow; x++) {
            unsigned acc[4] = {0, 0, 0, 0};
            for (int dy = 0; dy < f; dy++) {
                const uint8_t *src = px + (static_cast<size_t>(y * f + dy) * iw + x * f) * 4;
                for (int dx = 0; dx < f; dx++) {
                    for (int c = 0; c < 4; c++) acc[c] += src[dx * 4 + c];
                }
            }
            uint8_t *dst = out + (static_cast<size_t>(y) * ow + x) * 4;
            for (int c = 0; c < 4; c++) dst[c] = static_cast<uint8_t>(acc[c] / (f * f));
        }
    }
    stbi_image_free(px);
    *w = ow;
    *h = oh;
    return out;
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
