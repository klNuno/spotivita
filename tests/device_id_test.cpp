// Host tests for src/DeviceId.cpp: one durable id per install.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include "DeviceId.h"
#include "check.h"

namespace {

int tests = 0;
std::string dir;

std::string read_all(const std::string &path) {
    std::string out;
    FILE *f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return "<none>";
    char buf[256];
    size_t n = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    return std::string(buf, n);
}

void write_all(const std::string &path, const std::string &text) {
    FILE *f = std::fopen(path.c_str(), "wb");
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}

// Fills with seed, seed+1, ...; counts calls.
struct Counter {
    int calls = 0;
    uint8_t seed = 0;
    bool ok = true;
    RandomFill fill() {
        return [this](uint8_t *out, size_t len) {
            calls++;
            for (size_t i = 0; i < len; i++) out[i] = static_cast<uint8_t>(seed + i);
            return ok;
        };
    }
};

void test_valid() {
    tests++;
    CHECK(device_id_valid("0123456789abcdef0123456789abcdef01234567"));
    CHECK(!device_id_valid(kLegacyDeviceId));
    CHECK(!device_id_valid("0123456789ABCDEF0123456789abcdef01234567"));
    CHECK(!device_id_valid("0123456789abcdef0123456789abcdef0123456"));
    CHECK(!device_id_valid("0123456789abcdef0123456789abcdef012345678"));
    CHECK(!device_id_valid("0123456789abcdef0123456789abcdef0123456g"));
    CHECK(!device_id_valid(""));
    const uint8_t b[] = {0x00, 0x0f, 0xa5, 0xff};
    CHECK_EQ(device_id_hex(b, sizeof(b)), std::string("000fa5ff"));
}

void test_create_then_reuse() {
    tests++;
    std::string path = dir + "/device_id";
    Counter r;
    r.seed = 0x10;
    DeviceIdResult first = device_id_load_or_create(path, r.fill());
    CHECK(first.created);
    CHECK(first.saved);
    CHECK_EQ(first.id, std::string("101112131415161718191a1b1c1d1e1f20212223"));
    CHECK_EQ(read_all(path), first.id + "\n");
    CHECK(access((path + ".tmp").c_str(), F_OK) != 0);

    // Next boot: the saved id, no new random bytes.
    Counter again;
    again.seed = 0x77;
    DeviceIdResult second = device_id_load_or_create(path, again.fill());
    CHECK_EQ(second.id, first.id);
    CHECK(!second.created);
    CHECK(second.saved);
    CHECK_EQ(again.calls, 0);

    // CRLF from a hand edit still reads back.
    write_all(path, first.id + "\r\n");
    CHECK_EQ(device_id_load_or_create(path, again.fill()).id, first.id);
    CHECK_EQ(again.calls, 0);
}

void test_replace_bad_files() {
    tests++;
    const std::string bad[] = {
        std::string(kLegacyDeviceId) + "\n",          // the id every cspot_vita install shared
        "not an id\n",
        "0123456789ABCDEF0123456789ABCDEF01234567\n",  // upper case
        "",
    };
    for (const std::string &content : bad) {
        std::string path = dir + "/replace_id";
        write_all(path, content);
        Counter r;
        r.seed = 0x40;
        DeviceIdResult res = device_id_load_or_create(path, r.fill());
        CHECK(res.created);
        CHECK(res.saved);
        CHECK(device_id_valid(res.id));
        CHECK_EQ(read_all(path), res.id + "\n");
    }
}

void test_random_spells_legacy() {
    tests++;
    // The first draw spells the legacy id: draw again.
    int calls = 0;
    RandomFill fill = [&](uint8_t *out, size_t len) {
        calls++;
        static const uint8_t legacy[] = {0x14, 0x21, 0x37, 0xfd, 0x32, 0x96, 0x22, 0x13, 0x7a, 0x14,
                                         0x90, 0x16, 0x34, 0x26, 0x4e, 0x6f, 0x33, 0x2e, 0x24, 0x11};
        for (size_t i = 0; i < len; i++) out[i] = calls == 1 ? legacy[i] : 0xab;
        return true;
    };
    DeviceIdResult res = device_id_load_or_create(dir + "/legacy_draw", fill);
    CHECK_EQ(calls, 2);
    CHECK_EQ(res.id, std::string("abababababababababababababababababababab"));
}

void test_failures() {
    tests++;
    // Nowhere to save: the id still works for this run.
    Counter r;
    r.seed = 1;
    DeviceIdResult res = device_id_load_or_create(dir + "/missing/dir/device_id", r.fill());
    CHECK(res.created);
    CHECK(!res.saved);
    CHECK(device_id_valid(res.id));

    // No random source: no id (the caller falls back), nothing written.
    Counter none;
    none.ok = false;
    std::string path = dir + "/no_random";
    DeviceIdResult empty = device_id_load_or_create(path, none.fill());
    CHECK(empty.id.empty());
    CHECK(!empty.saved);
    CHECK_EQ(none.calls, 4);
    CHECK_EQ(read_all(path), std::string("<none>"));
    CHECK(device_id_load_or_create(dir + "/no_fill", nullptr).id.empty());
}

void test_publish() {
    tests++;
    CHECK_EQ(std::string(spotivita_device_id()), std::string(kLegacyDeviceId));
    CHECK(!device_id_publish("bad"));
    CHECK(!device_id_publish(kLegacyDeviceId));
    CHECK_EQ(std::string(deviceId), std::string(kLegacyDeviceId));
    const std::string id = "fedcba9876543210fedcba9876543210fedcba98";
    CHECK(device_id_publish(id));
    // cspot reads the C array, the app the accessor: both see the new id.
    CHECK_EQ(std::string(deviceId), id);
    CHECK_EQ(std::strlen(deviceId), kDeviceIdLength);
    CHECK_EQ(std::string(spotivita_device_id()), id);
}

}  // namespace

int main() {
    char tmpl[] = "/tmp/spotivita-device-id-XXXXXX";
    if (mkdtemp(tmpl) == nullptr) return 2;
    dir = tmpl;
    test_valid();
    test_create_then_reuse();
    test_replace_bad_files();
    test_random_spells_legacy();
    test_failures();
    test_publish();
    std::filesystem::remove_all(dir);
    return check_report("device_id", tests);
}
