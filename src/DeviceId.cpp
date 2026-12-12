#include "DeviceId.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#ifdef VITA
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/rng.h>
#include <Logger.h>
#endif

// cspot's ConstantParameters.h declares it; the legacy value stays until
// device_id_init replaces it at boot.
char deviceId[kDeviceIdLength + 1] = "142137fd329622137a14901634264e6f332e2411";

namespace {

std::string read_first_line(const std::string &path) {
    std::string out;
    FILE *f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return out;
    char buf[128];
    size_t n = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    out.assign(buf, n);
    size_t end = out.find_first_of("\r\n");
    if (end != std::string::npos) out.resize(end);
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    return out;
}

bool write_file(const std::string &path, const std::string &text) {
    FILE *f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = std::fclose(f) == 0 && ok;
    return ok;
}

// Writes next to the target, then moves it in, so a crash mid-write leaves
// either no file or a whole one. Falls back to a direct write where rename
// cannot replace a file.
bool save_id(const std::string &path, const std::string &id) {
    std::string tmp = path + ".tmp";
    std::string text = id + "\n";
    if (write_file(tmp, text)) {
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) == 0) return read_first_line(path) == id;
        std::remove(tmp.c_str());
    }
    return write_file(path, text) && read_first_line(path) == id;
}

}  // namespace

bool device_id_valid(const std::string &id) {
    if (id.size() != kDeviceIdLength || id == kLegacyDeviceId) return false;
    for (char c : id) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

std::string device_id_hex(const uint8_t *bytes, size_t len) {
    static const char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; i++) {
        out.push_back(hex[bytes[i] >> 4]);
        out.push_back(hex[bytes[i] & 15]);
    }
    return out;
}

DeviceIdResult device_id_load_or_create(const std::string &path, const RandomFill &random) {
    DeviceIdResult r;
    std::string saved = read_first_line(path);
    if (device_id_valid(saved)) {
        r.id = saved;
        return r;
    }
    uint8_t bytes[kDeviceIdLength / 2] = {0};
    // Random bytes that happen to spell the legacy id (or none at all) cannot
    // be valid ids: ask again a few times.
    for (int attempt = 0; attempt < 4 && !device_id_valid(r.id); attempt++) {
        r.id.clear();
        if (random && random(bytes, sizeof(bytes))) r.id = device_id_hex(bytes, sizeof(bytes));
    }
    if (!device_id_valid(r.id)) {
        r.id.clear();
        r.saved = false;
        return r;
    }
    r.created = true;
    r.saved = save_id(path, r.id);
    return r;
}

bool device_id_publish(const std::string &id) {
    if (!device_id_valid(id)) return false;
    std::memcpy(deviceId, id.c_str(), kDeviceIdLength + 1);
    return true;
}

const char *spotivita_device_id() {
    return deviceId;
}

#ifdef VITA
namespace {

// The console's generator; when it fails, a mix of clocks and an address
// still differs between consoles and boots (weaker, logged).
bool vita_random(uint8_t *out, size_t len) {
    bool ok = true;
    for (size_t off = 0; off < len && ok; off += 64) {
        size_t n = len - off < 64 ? len - off : 64;
        ok = sceKernelGetRandomNumber(out + off, n) >= 0;
    }
    if (ok) return true;
    CSPOT_LOG(error, "device id: sceKernelGetRandomNumber failed, using clocks");
    uint64_t x = sceKernelGetProcessTimeWide() ^ (static_cast<uint64_t>(std::time(nullptr)) << 20) ^
                 static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&ok));
    for (size_t i = 0; i < len; i++) {
        // splitmix64
        x += 0x9e3779b97f4a7c15ULL;
        uint64_t z = x;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        out[i] = static_cast<uint8_t>(z ^ (z >> 31));
    }
    return true;
}

}  // namespace

void device_id_init() {
    DeviceIdResult r = device_id_load_or_create("ux0:data/cspot/device_id", vita_random);
    if (!device_id_publish(r.id)) {
        CSPOT_LOG(error, "device id: none available, keeping the shared default");
        return;
    }
    if (r.created) {
        CSPOT_LOG(info, "device id: new id for this install%s", r.saved ? "" : " (not saved, this run only)");
    }
}
#endif
