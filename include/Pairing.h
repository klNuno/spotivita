#pragma once

// Login with a code typed on spotify.com/pair (OAuth 2.0 Device Authorization
// Grant, RFC 8628), next to the Zeroconf login from a phone.
//
// 1. POST accounts.spotify.com/oauth2/device/authorize gives a device_code (kept
//    on the Vita) and a short user_code shown on screen.
// 2. The user types the code on spotify.com/pair and approves.
// 3. The Vita polls accounts.spotify.com/api/token every `interval` seconds
//    until it gets an access token.
// 4. main.cpp logs in to the access point with that token
//    (AUTHENTICATION_SPOTIFY_TOKEN); the AP's welcome carries reusable stored
//    credentials, which replace the token and go to authBlob.json. The token
//    itself is never saved.
//
// Everything here is portable C++ (no vitasdk header): the network, the clock,
// the sleep and the thread come in through Platform, so tests drive the flow
// with fakes. In loopback mode (Vita3K harness) main.cpp hands over
// offline_transport(), which never touches the network.

#include <cstdint>
#include <functional>
#include <mutex>  // NOLINT
#include <string>
#include <utility>
#include <vector>

namespace pairing {

constexpr const char *kAuthorizeUrl = "https://accounts.spotify.com/oauth2/device/authorize";
constexpr const char *kTokenUrl = "https://accounts.spotify.com/api/token";
constexpr const char *kDeviceCodeGrant = "urn:ietf:params:oauth:grant-type:device_code";
constexpr const char *kDefaultVerificationUri = "https://spotify.com/pair";

// authentication.proto, AuthenticationType.
constexpr int kAuthUserPass = 0;
constexpr int kAuthStoredCredentials = 1;
constexpr int kAuthSpotifyToken = 3;

// ---------------------------------------------------------------------------
// HTTP and OAuth messages
// ---------------------------------------------------------------------------

struct HttpReply {
    long status = 0;  // HTTP status, 0 when the transfer itself failed
    std::string body;
};

// POSTs an application/x-www-form-urlencoded body to url.
using HttpPost = std::function<HttpReply(const std::string &url, const std::string &form)>;

// key=value&... with RFC 3986 percent-encoding.
std::string form_encode(const std::vector<std::pair<std::string, std::string>> &fields);
std::string authorize_form(const std::string &clientId, const std::string &scope);
std::string token_form(const std::string &clientId, const std::string &deviceCode);

struct DeviceCode {
    std::string device_code;
    std::string user_code;
    std::string verification_uri;
    std::string verification_uri_complete;
    int expires_in = 0;  // s
    int interval = 5;    // s between two polls
};

// Body of a 200 from the authorize endpoint. False (with *error) when a
// required field is missing.
bool parse_device_code(const std::string &json, DeviceCode *out, std::string *error);

enum class Poll {
    Token,     // approved: access_token is set
    Pending,   // not approved yet, poll again
    SlowDown,  // poll again, 5 s further apart
    Expired,   // the code timed out: a new one is needed
    Denied,    // the user declined on spotify.com/pair
    Retry,     // network failure or server error: poll again
    Failed,    // anything else: stop
};

struct TokenReply {
    Poll poll = Poll::Failed;
    std::string access_token;
    int expires_in = 0;
    std::string error;  // OAuth error code or a short reason
};

TokenReply parse_token_reply(const HttpReply &reply);

// ---------------------------------------------------------------------------
// Access point login with the token
// ---------------------------------------------------------------------------

// ClientResponseEncrypted (LOGIN_REQUEST_COMMAND payload) for an
// AUTHENTICATION_SPOTIFY_TOKEN login: no username, the token as auth_data.
std::vector<uint8_t> build_token_login(const std::string &accessToken, const std::string &deviceId,
                                       const std::string &systemInfo, const std::string &version);

struct StoredCredentials {
    std::string username;  // canonical username
    int auth_type = 0;
    std::vector<uint8_t> auth_data;
};

// APWelcome (AUTH_SUCCESSFUL_COMMAND payload): canonical_username (10),
// reusable_auth_credentials_type (30), reusable_auth_credentials (40).
// False when the message is malformed or carries no reusable credentials.
bool parse_ap_welcome(const std::vector<uint8_t> &data, StoredCredentials *out);

// ---------------------------------------------------------------------------
// Transports
// ---------------------------------------------------------------------------

// Loopback mode: a fixed code that never gets approved, without any network.
#if defined(SPOTIVITA_DEVKIT) || !defined(VITA)
constexpr const char *kOfflineUserCode = "VITA3K";
HttpPost offline_transport();
#endif

// The transport the app may use: never `real` in loopback mode.
HttpPost select_transport(bool loopback, HttpPost real);

// ---------------------------------------------------------------------------
// Flow
// ---------------------------------------------------------------------------

enum class Phase {
    Idle,        // nothing asked yet, or cancelled
    Requesting,  // asking Spotify for a code
    Code,        // showing the code, polling
    Approved,    // token handed to main.cpp, AP login running
    Failed,      // message says why; a new code may be asked
};

const char *phase_name(Phase p);

struct Snapshot {
    Phase phase = Phase::Idle;
    std::string user_code;
    std::string verification_uri;
    std::string verification_uri_complete;
    std::string message;
    int seconds_left = 0;
    bool offline = false;
};

struct Platform {
    HttpPost post;
    std::function<uint64_t()> now_ms;
    std::function<void(uint32_t ms)> sleep_ms;
    // Runs the job on another thread; false when no thread could start.
    std::function<bool(std::function<void()>)> spawn;
    // Called on the pairing thread once the user approved.
    std::function<void(const std::string &accessToken, int expiresIn)> on_token;
    std::string client_id;
    std::string scope;
    bool offline = false;
};

class Controller {
 public:
    void configure(Platform platform);
    // Asks for a new code, dropping any flow in progress. False while the
    // AP login of an approved code runs, or when nothing is configured.
    bool start();
    // Back to Idle; a flow in progress stops at its next step.
    void cancel();
    // The AP login after an approved code failed.
    void fail(const std::string &message);
    Snapshot snapshot() const;

    // Worker body, public for tests: one whole flow for this generation.
    void run(unsigned generation);
    unsigned generation() const;

 private:
    bool current(unsigned generation) const;
    void set_failed(unsigned generation, const std::string &message);
    // Sleeps ms in short steps; false once the flow was replaced.
    bool wait(unsigned generation, uint32_t ms);

    mutable std::mutex mutex_;
    Platform platform_;
    unsigned generation_ = 0;
    Snapshot state_;
    uint64_t deadline_ms_ = 0;
};

// The app's one controller (main.cpp configures it, LoginScreen drives it).
Controller &controller();

}  // namespace pairing
