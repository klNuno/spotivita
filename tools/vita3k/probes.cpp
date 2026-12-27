// Deliberate faults for isolated Vita3K runs only, between GUI frames.
#include <psp2/io/fcntl.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <curl/curl.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <Task.h>
#include <ivorbisfile.h>
#include "Utils.h"

namespace {

// A line in ux0:data/cspot/stage.txt that outlives the crash that follows it.
void dbg_mark(const char *s) {
    SceUID fd = sceIoOpen("ux0:data/cspot/stage.txt",
                          SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd >= 0) {
        sceIoWrite(fd, s, strlen(s));
        sceIoWrite(fd, "\n", 1);
        sceIoClose(fd);
    }
}

// Opens and plays a Vorbis file on the kind of thread cspot plays on, then says
// what stack that thread had and what the decoder used of it. Vita3K does not
// stop a thread that runs past its stack; the console does.
class DecodeProbe : public bell::Task {
 public:
    DecodeProbe() : bell::Task("probe", 10 * 1024, 0, 0) {}
    std::atomic<bool> done{false};
    std::string report = "no thread info";

 protected:
    void runTask() override {
        SceKernelThreadInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &info) >= 0) {
            const size_t size = static_cast<size_t>(info.stackSize);
            auto *base = static_cast<volatile uint8_t *>(info.stack);
            // Leaves alone what this function and its callers hold.
            auto *top = static_cast<volatile uint8_t *>(__builtin_frame_address(0)) - 512;
            if (size >= 16 * 1024) {
                for (volatile uint8_t *p = base; p < top; p++) *p = 0xA5;
            }
            const long bytes = decode();
            size_t untouched = 0;
            while (size >= 16 * 1024 && untouched < size && base[untouched] == 0xA5) untouched++;
            report = "stack " + std::to_string(size) + " used " + std::to_string(size - untouched) + " pcm " +
                     std::to_string(bytes);
        }
        done = true;
    }

 private:
    static __attribute__((noinline)) long decode() {
        FILE *in = fopen("ux0:data/cspot/probe.ogg", "rb");
        if (in == nullptr) return -1;
        static OggVorbis_File vorbis;
        static char pcm[4096];
        if (ov_open(in, &vorbis, nullptr, 0) != 0) {
            fclose(in);
            return -2;
        }
        long total = 0;
        int section = 0;
        for (long n = 0; (n = ov_read(&vorbis, pcm, sizeof(pcm), &section)) > 0;) total += n;
        ov_clear(&vorbis);
        return total;
    }
};

}  // namespace

bool runEmulatorProbe(const std::string &name) {
    dbg_mark(("probe " + name).c_str());
    if (name == "null") {
        volatile uintptr_t address = 0;
        *reinterpret_cast<volatile unsigned *>(address) = 1;
    } else if (name == "memory") {
        // Reserve more than the entire physical RAM, without touching it.
        int id = sceKernelAllocMemBlock("probe", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 600U << 20, nullptr);
        if (id >= 0) sceKernelFreeMemBlock(id);
        dbg_mark(("allocation " + std::to_string(id)).c_str());
    } else if (name == "gxm") {
        // There is no matching beginScene at this point.
        int rc = sceGxmEndScene(vita2d_get_context(), nullptr, nullptr);
        dbg_mark(("endScene " + std::to_string(rc)).c_str());
    } else if (name == "decode") {
        auto *probe = new DecodeProbe();   // kept: its thread may outlive the wait
        if (!probe->startTask()) return false;
        for (int i = 0; i < 300 && !probe->done; i++) sceKernelDelayThread(100 * 1000);
        dbg_mark(("decode " + (probe->done ? probe->report : std::string("timeout"))).c_str());
    } else if (name == "dns") {
        // Test a DNS SAN as well as an IP SAN, without sending a DNS query.
        auto *handle = curl_easy_init();
        auto *hosts = curl_slist_append(nullptr, "player.test:14433:127.0.0.1");
        if (!hosts || !handle) return false;
        curl_apply_tls(handle);
        curl_easy_setopt(handle, CURLOPT_RESOLVE, hosts);
        curl_easy_setopt(handle, CURLOPT_URL, "https://player.test:14433/");
        curl_easy_setopt(handle, CURLOPT_TIMEOUT, 5L);
        long status = 0;
        if (curl_easy_perform(handle) == CURLE_OK) curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_cleanup(handle);
        curl_slist_free_all(hosts);
        dbg_mark(("network status " + std::to_string(status)).c_str());
    } else if (name == "network" || name == "tls") {
        uint8_t *bytes = nullptr;
        long status = -1;
        download(name == "tls" ? "https://127.0.0.1:14433/" : "https://127.0.0.1:1/", &bytes, "GET", "", {}, &status);
        free(bytes);
        dbg_mark(("network status " + std::to_string(status)).c_str());
    } else {
        return false;
    }
    dbg_mark("probe returned");
    return true;
}
