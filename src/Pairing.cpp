#include "Pairing.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "cJSON.h"

namespace pairing {

namespace {

// ---------------------------------------------------------------------------
// Protobuf wire format, the few pieces the AP login needs.
// ---------------------------------------------------------------------------

constexpr int kWireVarint = 0;
constexpr int kWire64 = 1;
constexpr int kWireLen = 2;
constexpr int kWire32 = 5;

void put_varint(std::vector<uint8_t> *o, uint64_t v) {
    while (v >= 0x80) {
        o->push_back(static_cast<uint8_t>(v | 0x80));
        v >>= 7;
    }
    o->push_back(static_cast<uint8_t>(v));
}

void put_key(std::vector<uint8_t> *o, int field, int wire) {
    put_varint(o, (static_cast<uint64_t>(field) << 3) | static_cast<uint64_t>(wire));
}

void put_uint(std::vector<uint8_t> *o, int field, uint64_t v) {
    put_key(o, field, kWireVarint);
    put_varint(o, v);
}

void put_bytes(std::vector<uint8_t> *o, int field, const void *data, size_t len) {
    put_key(o, field, kWireLen);
    put_varint(o, len);
    const uint8_t *p = static_cast<const uint8_t *>(data);
    o->insert(o->end(), p, p + len);
}

void put_string(std::vector<uint8_t> *o, int field, const std::string &s) {
    put_bytes(o, field, s.data(), s.size());
}

void put_message(std::vector<uint8_t> *o, int field, const std::vector<uint8_t> &m) {
    put_bytes(o, field, m.data(), m.size());
}

struct Reader {
    const uint8_t *p;
    const uint8_t *end;

    bool varint(uint64_t *v) {
        *v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (p >= end) return false;
            uint8_t b = *p++;
            *v |= static_cast<uint64_t>(b & 0x7f) << shift;
            if ((b & 0x80) == 0) return true;
        }
        return false;
    }

    bool skip(size_t n) {
        if (static_cast<size_t>(end - p) < n) return false;
        p += n;
        return true;
    }
};

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------

std::string json_string(const cJSON *obj, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(v) && v->valuestring != nullptr ? std::string(v->valuestring) : std::string();
}

int json_int(const cJSON *obj, const char *key, int fallback) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsNumber(v)) return fallback;
    double d = v->valuedouble;
    if (d < 0.0 || d > 86400.0) return fallback;
    return static_cast<int>(d);
}

}  // namespace

// ---------------------------------------------------------------------------
// OAuth messages
// ---------------------------------------------------------------------------

std::string form_encode(const std::vector<std::pair<std::string, std::string>> &fields) {
    static const char hex[] = "0123456789ABCDEF";
    auto encode = [](std::string *out, const std::string &s) {
        for (unsigned char c : s) {
            bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                         c == '-' || c == '_' || c == '.' || c == '~';
            if (plain) {
                out->push_back(static_cast<char>(c));
            } else {
                out->push_back('%');
                out->push_back(hex[c >> 4]);
                out->push_back(hex[c & 15]);
            }
        }
    };
    std::string out;
    for (const auto &f : fields) {
        if (!out.empty()) out.push_back('&');
        encode(&out, f.first);
        out.push_back('=');
        encode(&out, f.second);
    }
    return out;
}

std::string authorize_form(const std::string &clientId, const std::string &scope) {
    return form_encode({{"client_id", clientId}, {"scope", scope}});
}

std::string token_form(const std::string &clientId, const std::string &deviceCode) {
    return form_encode({{"client_id", clientId}, {"device_code", deviceCode}, {"grant_type", kDeviceCodeGrant}});
}

bool parse_device_code(const std::string &json, DeviceCode *out, std::string *error) {
    cJSON *root = cJSON_Parse(json.c_str());
    if (root == nullptr || !cJSON_IsObject(root)) {
        if (root != nullptr) cJSON_Delete(root);
        if (error) *error = "not a JSON object";
        return false;
    }
    DeviceCode dc;
    dc.device_code = json_string(root, "device_code");
    dc.user_code = json_string(root, "user_code");
    dc.verification_uri = json_string(root, "verification_uri");
    dc.verification_uri_complete = json_string(root, "verification_uri_complete");
    dc.expires_in = json_int(root, "expires_in", 0);
    dc.interval = json_int(root, "interval", 5);
    cJSON_Delete(root);

    if (dc.device_code.empty() || dc.user_code.empty()) {
        if (error) *error = "no device_code or user_code";
        return false;
    }
    if (dc.verification_uri.empty()) dc.verification_uri = kDefaultVerificationUri;
    if (dc.expires_in <= 0) dc.expires_in = 600;
    dc.interval = std::clamp(dc.interval, 1, 60);
    *out = dc;
    return true;
}

TokenReply parse_token_reply(const HttpReply &reply) {
    TokenReply t;
    if (reply.status == 0) {
        t.poll = Poll::Retry;
        t.error = "network";
        return t;
    }
    if (reply.status >= 500) {
        t.poll = Poll::Retry;
        t.error = "HTTP " + std::to_string(reply.status);
        return t;
    }
    cJSON *root = cJSON_Parse(reply.body.c_str());
    if (reply.status == 200) {
        t.access_token = root != nullptr ? json_string(root, "access_token") : std::string();
        t.expires_in = root != nullptr ? json_int(root, "expires_in", 3600) : 0;
        if (root != nullptr) cJSON_Delete(root);
        if (t.access_token.empty()) {
            t.poll = Poll::Failed;
            t.error = "no access_token";
        } else {
            t.poll = Poll::Token;
        }
        return t;
    }
    t.error = root != nullptr ? json_string(root, "error") : std::string();
    if (root != nullptr) cJSON_Delete(root);
    if (t.error == "authorization_pending") {
        t.poll = Poll::Pending;
    } else if (t.error == "slow_down" || reply.status == 429) {
        t.poll = Poll::SlowDown;
    } else if (t.error == "expired_token") {
        t.poll = Poll::Expired;
    } else if (t.error == "access_denied") {
        t.poll = Poll::Denied;
    } else {
        t.poll = Poll::Failed;
        if (t.error.empty()) t.error = "HTTP " + std::to_string(reply.status);
    }
    return t;
}

// ---------------------------------------------------------------------------
// Access point messages (field numbers from authentication.proto)
// ---------------------------------------------------------------------------

std::vector<uint8_t> build_token_login(const std::string &accessToken, const std::string &deviceId,
                                       const std::string &systemInfo, const std::string &version) {
    // LoginCredentials: typ (20), auth_data (30). The AP learns the username
    // from the token, so it stays out, as the official clients do.
    std::vector<uint8_t> credentials;
    put_uint(&credentials, 20, kAuthSpotifyToken);
    put_string(&credentials, 30, accessToken);

    // SystemInfo: cpu_family (10) and os (60) unknown, as Session::authenticate
    // sends them; system_information_string (90), device_id (100).
    std::vector<uint8_t> system;
    put_uint(&system, 10, 0);
    put_uint(&system, 60, 0);
    put_string(&system, 90, systemInfo);
    put_string(&system, 100, deviceId);

    // ClientResponseEncrypted: login_credentials (10), system_info (50),
    // version_string (70).
    std::vector<uint8_t> out;
    put_message(&out, 10, credentials);
    put_message(&out, 50, system);
    put_string(&out, 70, version);
    return out;
}

bool parse_ap_welcome(const std::vector<uint8_t> &data, StoredCredentials *out) {
    Reader r{data.data(), data.data() + data.size()};
    StoredCredentials c;
    bool haveType = false;
    while (r.p < r.end) {
        uint64_t key = 0;
        if (!r.varint(&key)) return false;
        int field = static_cast<int>(key >> 3);
        int wire = static_cast<int>(key & 7);
        if (wire == kWireVarint) {
            uint64_t v = 0;
            if (!r.varint(&v)) return false;
            if (field == 30) {
                c.auth_type = static_cast<int>(v);
                haveType = true;
            }
        } else if (wire == kWireLen) {
            uint64_t len = 0;
            if (!r.varint(&len) || len > static_cast<uint64_t>(r.end - r.p)) return false;
            const uint8_t *start = r.p;
            r.p += len;
            if (field == 10) {
                c.username.assign(reinterpret_cast<const char *>(start), static_cast<size_t>(len));
            } else if (field == 40) {
                c.auth_data.assign(start, start + len);
            }
        } else if (wire == kWire64) {
            if (!r.skip(8)) return false;
        } else if (wire == kWire32) {
            if (!r.skip(4)) return false;
        } else {
            return false;
        }
    }
    // A token is not reusable and user/pass is dead: only stored credentials
    // (or another reusable type) are worth saving.
    if (c.username.empty() || c.auth_data.empty() || !haveType || c.auth_type == kAuthUserPass ||
        c.auth_type == kAuthSpotifyToken) {
        return false;
    }
    *out = std::move(c);
    return true;
}

// ---------------------------------------------------------------------------
// Transports
// ---------------------------------------------------------------------------

#if defined(SPOTIVITA_DEVKIT) || !defined(VITA)
HttpPost offline_transport() {
    return [](const std::string &url, const std::string &) {
        HttpReply r;
        if (url == kAuthorizeUrl) {
            r.status = 200;
            r.body = std::string("{\"device_code\":\"offline\",\"user_code\":\"") + kOfflineUserCode +
                     "\",\"verification_uri\":\"" + kDefaultVerificationUri +
                     "\",\"expires_in\":3599,\"interval\":5}";
        } else if (url == kTokenUrl) {
            r.status = 400;
            r.body = "{\"error\":\"authorization_pending\"}";
        }
        return r;
    };
}

#endif

HttpPost select_transport(bool loopback, HttpPost real) {
#if defined(SPOTIVITA_DEVKIT) || !defined(VITA)
    if (loopback || !real) return offline_transport();
#else
    // A leftover emulator marker must not initiate a network request.
    if (loopback) return {};
#endif
    return real;
}

// ---------------------------------------------------------------------------
// Flow
// ---------------------------------------------------------------------------

const char *phase_name(Phase p) {
    switch (p) {
        case Phase::Idle: return "idle";
        case Phase::Requesting: return "requesting";
        case Phase::Code: return "code";
        case Phase::Approved: return "approved";
        case Phase::Failed: return "failed";
    }
    return "idle";
}

void Controller::configure(Platform platform) {
    std::lock_guard<std::mutex> g(mutex_);
    platform_ = std::move(platform);
    state_.offline = platform_.offline;
}

bool Controller::start() {
    unsigned gen;
    std::function<bool(std::function<void()>)> spawn;
    {
        std::lock_guard<std::mutex> g(mutex_);
        if (state_.phase == Phase::Approved) return false;
        bool ready = platform_.post && platform_.now_ms && platform_.sleep_ms && platform_.spawn &&
                     platform_.on_token;
        gen = ++generation_;
        state_ = Snapshot();
        state_.offline = platform_.offline;
        if (!ready) {
            state_.phase = Phase::Failed;
            state_.message = "Code login is not available.";
            return false;
        }
        state_.phase = Phase::Requesting;
        spawn = platform_.spawn;
    }
    if (!spawn([this, gen] { run(gen); })) {
        set_failed(gen, "Could not start the code login.");
        return false;
    }
    return true;
}

void Controller::cancel() {
    std::lock_guard<std::mutex> g(mutex_);
    ++generation_;
    bool offline = state_.offline;
    state_ = Snapshot();
    state_.offline = offline;
}

void Controller::fail(const std::string &message) {
    std::lock_guard<std::mutex> g(mutex_);
    ++generation_;
    bool offline = state_.offline;
    state_ = Snapshot();
    state_.offline = offline;
    state_.phase = Phase::Failed;
    state_.message = message;
}

Snapshot Controller::snapshot() const {
    std::lock_guard<std::mutex> g(mutex_);
    Snapshot s = state_;
    if (s.phase == Phase::Code && platform_.now_ms) {
        uint64_t now = platform_.now_ms();
        s.seconds_left = now >= deadline_ms_ ? 0 : static_cast<int>((deadline_ms_ - now + 999) / 1000);
    }
    return s;
}

unsigned Controller::generation() const {
    std::lock_guard<std::mutex> g(mutex_);
    return generation_;
}

bool Controller::current(unsigned generation) const {
    std::lock_guard<std::mutex> g(mutex_);
    return generation == generation_;
}

void Controller::set_failed(unsigned generation, const std::string &message) {
    std::lock_guard<std::mutex> g(mutex_);
    if (generation != generation_) return;
    state_.phase = Phase::Failed;
    state_.message = message;
    state_.user_code.clear();
    state_.verification_uri.clear();
    state_.verification_uri_complete.clear();
}

bool Controller::wait(unsigned generation, uint32_t ms) {
    std::function<void(uint32_t)> sleep;
    {
        std::lock_guard<std::mutex> g(mutex_);
        sleep = platform_.sleep_ms;
    }
    while (ms > 0) {
        uint32_t step = std::min<uint32_t>(ms, 200);
        sleep(step);
        ms -= step;
        if (!current(generation)) return false;
    }
    return true;
}

void Controller::run(unsigned generation) {
    Platform p;
    {
        std::lock_guard<std::mutex> g(mutex_);
        if (generation != generation_) return;
        p = platform_;
    }

    HttpReply reply = p.post(kAuthorizeUrl, authorize_form(p.client_id, p.scope));
    if (!current(generation)) return;
    if (reply.status != 200) {
        set_failed(generation, reply.status == 0 ? "No connection to Spotify."
                                                 : "Spotify gave no code (HTTP " + std::to_string(reply.status) + ").");
        return;
    }
    DeviceCode dc;
    std::string why;
    if (!parse_device_code(reply.body, &dc, &why)) {
        set_failed(generation, "Spotify sent an unreadable code.");
        return;
    }

    uint64_t deadline = p.now_ms() + static_cast<uint64_t>(dc.expires_in) * 1000u;
    {
        std::lock_guard<std::mutex> g(mutex_);
        if (generation != generation_) return;
        state_.phase = Phase::Code;
        state_.user_code = dc.user_code;
        state_.verification_uri = dc.verification_uri;
        state_.verification_uri_complete = dc.verification_uri_complete;
        state_.message.clear();
        deadline_ms_ = deadline;
    }

    int interval = dc.interval;
    while (true) {
        if (!wait(generation, static_cast<uint32_t>(interval) * 1000u)) return;
        if (p.now_ms() >= deadline) {
            set_failed(generation, "The code expired. Get a new one.");
            return;
        }
        TokenReply t = parse_token_reply(p.post(kTokenUrl, token_form(p.client_id, dc.device_code)));
        if (!current(generation)) return;
        switch (t.poll) {
            case Poll::Pending:
            case Poll::Retry:
                break;
            case Poll::SlowDown:
                interval = std::min(interval + 5, 60);
                break;
            case Poll::Expired:
                set_failed(generation, "The code expired. Get a new one.");
                return;
            case Poll::Denied:
                set_failed(generation, "The login was declined on Spotify.");
                return;
            case Poll::Failed:
                set_failed(generation, "Spotify refused the code (" + t.error + ").");
                return;
            case Poll::Token: {
                {
                    std::lock_guard<std::mutex> g(mutex_);
                    if (generation != generation_) return;
                    state_.phase = Phase::Approved;
                    state_.user_code.clear();
                    state_.message = "Logging in to Spotify.";
                }
                p.on_token(t.access_token, t.expires_in);
                return;
            }
        }
    }
}

Controller &controller() {
    static Controller c;
    return c;
}

}  // namespace pairing
