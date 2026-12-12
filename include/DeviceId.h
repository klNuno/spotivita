#pragma once

// One Spotify device id per install. Spotify tells devices apart by this id:
// with the old fixed value, two Vitas (or a Vita and Vita3K) on one account
// were the same device. The id is 40 lowercase hex characters (20 random
// bytes), made on first boot and kept in ux0:data/cspot/device_id, so it
// survives updates, reinstalls and "Unlink this Spotify account".
//
// cspot reads it through its `extern char deviceId[]` (ConstantParameters.h):
// the Spotify Connect state, the AP login and the Zeroconf blob key all use
// it, and DEVICE_ID (Config.h) returns the same string to the app.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

// cspot's id, defined in src/DeviceId.cpp (40 characters + NUL).
extern char deviceId[];

constexpr size_t kDeviceIdLength = 40;
// The value every install shared before; a saved copy of it is replaced.
constexpr const char *kLegacyDeviceId = "142137fd329622137a14901634264e6f332e2411";

// Fills out with len random bytes; false when no randomness was available.
using RandomFill = std::function<bool(uint8_t *out, size_t len)>;

// 40 lowercase hex characters and not the old shared value.
bool device_id_valid(const std::string &id);
std::string device_id_hex(const uint8_t *bytes, size_t len);

struct DeviceIdResult {
    std::string id;
    bool created = false;  // no valid saved id: a new one was made
    bool saved = true;     // the id is on disk (false: this run only)
};

// Reads the id saved at path; when it is missing or malformed, makes one from
// random and saves it there.
DeviceIdResult device_id_load_or_create(const std::string &path, const RandomFill &random);

// Puts id into cspot's deviceId. False when id is not valid.
bool device_id_publish(const std::string &id);

// Boot (Vita): load or create ux0:data/cspot/device_id and publish it. Call
// before any thread that talks to Spotify starts.
void device_id_init();

// The id in use, for DEVICE_ID.
const char *spotivita_device_id();
