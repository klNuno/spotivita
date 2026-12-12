// Deliberate faults for isolated Vita3K runs only, between GUI frames.
#include <psp2/kernel/sysmem.h>
#include <curl/curl.h>
#include <cstdlib>
#include <string>
#include "Utils.h"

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
