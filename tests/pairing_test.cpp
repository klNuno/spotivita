// Host tests for src/Pairing.cpp: the spotify.com/pair flow with a fake clock
// and a fake transport. No test talks to Spotify.

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "Pairing.h"
#include "check.h"

using pairing::Controller;
using pairing::HttpReply;
using pairing::Phase;
using pairing::Poll;

namespace {

// ---- protobuf helpers (test side, independent of Pairing.cpp) -------------

struct Field {
    int wire = 0;
    uint64_t value = 0;
    std::vector<uint8_t> bytes;
};
using Message = std::multimap<int, Field>;

bool read_varint(const std::vector<uint8_t> &d, size_t *pos, uint64_t *v) {
    *v = 0;
    for (int shift = 0; shift < 64 && *pos < d.size(); shift += 7) {
        uint8_t b = d[(*pos)++];
        *v |= static_cast<uint64_t>(b & 0x7f) << shift;
        if ((b & 0x80) == 0) return true;
    }
    return false;
}

bool decode(const std::vector<uint8_t> &d, Message *out) {
    size_t pos = 0;
    while (pos < d.size()) {
        uint64_t key = 0;
        if (!read_varint(d, &pos, &key)) return false;
        Field f;
        f.wire = static_cast<int>(key & 7);
        if (f.wire == 0) {
            if (!read_varint(d, &pos, &f.value)) return false;
        } else if (f.wire == 2) {
            uint64_t len = 0;
            if (!read_varint(d, &pos, &len) || pos + len > d.size()) return false;
            f.bytes.assign(d.begin() + pos, d.begin() + pos + len);
            pos += len;
        } else {
            return false;
        }
        out->emplace(static_cast<int>(key >> 3), f);
    }
    return true;
}

std::string text(const Message &m, int field) {
    auto it = m.find(field);
    return it == m.end() ? std::string("<missing>") : std::string(it->second.bytes.begin(), it->second.bytes.end());
}

void put_varint(std::vector<uint8_t> *o, uint64_t v) {
    while (v >= 0x80) {
        o->push_back(static_cast<uint8_t>(v | 0x80));
        v >>= 7;
    }
    o->push_back(static_cast<uint8_t>(v));
}

void put_uint(std::vector<uint8_t> *o, int field, uint64_t v) {
    put_varint(o, static_cast<uint64_t>(field) << 3);
    put_varint(o, v);
}

void put_bytes(std::vector<uint8_t> *o, int field, const std::string &s) {
    put_varint(o, (static_cast<uint64_t>(field) << 3) | 2);
    put_varint(o, s.size());
    o->insert(o->end(), s.begin(), s.end());
}

// An APWelcome as the access point sends it, with extra fields to skip.
std::vector<uint8_t> welcome(const std::string &user, int type, const std::string &data) {
    std::vector<uint8_t> w;
    if (!user.empty()) put_bytes(&w, 10, user);
    put_uint(&w, 20, 1);  // account_type_logged_in
    put_uint(&w, 25, 3);  // credentials_type_logged_in
    if (type >= 0) put_uint(&w, 30, static_cast<uint64_t>(type));
    // fixed64 and fixed32 fields the parser must skip
    put_varint(&w, (33u << 3) | 1);
    for (int i = 0; i < 8; i++) w.push_back(0xee);
    put_varint(&w, (34u << 3) | 5);
    for (int i = 0; i < 4; i++) w.push_back(0xdd);
    if (!data.empty()) put_bytes(&w, 40, data);
    put_bytes(&w, 50, "lfs");
    put_bytes(&w, 60, std::string("\x08\x01", 2));  // account_info
    return w;
}

// ---- fake platform ---------------------------------------------------------

struct Fake {
    uint64_t now = 1000000;
    std::vector<std::pair<std::string, std::string>> requests;  // url, form
    std::vector<uint64_t> poll_times;
    std::vector<HttpReply> authorize = {
        {200, R"({"device_code":"dev-1","user_code":"ABC123","verification_uri":"https://spotify.com/pair",)"
              R"("verification_uri_complete":"https://spotify.com/pair?code=ABC123","expires_in":3599,"interval":5})"}};
    std::vector<HttpReply> polls;  // the last one repeats
    std::string token;
    int tokens = 0;
    std::function<void(int poll)> on_poll;
    bool spawn_ok = true;

    pairing::HttpPost post() {
        return [this](const std::string &url, const std::string &form) {
            requests.emplace_back(url, form);
            if (url == pairing::kAuthorizeUrl) {
                HttpReply r = authorize.front();
                if (authorize.size() > 1) authorize.erase(authorize.begin());
                return r;
            }
            poll_times.push_back(now);
            int n = static_cast<int>(poll_times.size());
            HttpReply r = polls.empty() ? HttpReply{0, ""} : polls[std::min<size_t>(n - 1, polls.size() - 1)];
            if (on_poll) on_poll(n);
            return r;
        };
    }

    pairing::Platform platform() {
        pairing::Platform p;
        p.post = post();
        p.now_ms = [this] { return now; };
        p.sleep_ms = [this](uint32_t ms) { now += ms; };
        // Runs the job at once on this thread: every test is deterministic.
        p.spawn = [this](std::function<void()> job) {
            if (!spawn_ok) return false;
            job();
            return true;
        };
        p.on_token = [this](const std::string &t, int) {
            token = t;
            tokens++;
        };
        p.client_id = "client";
        p.scope = "streaming";
        return p;
    }
};

const HttpReply kPending{400, R"({"error":"authorization_pending"})"};
const HttpReply kSlowDown{400, R"({"error":"slow_down"})"};
const HttpReply kToken{200, R"({"access_token":"tok-xyz","token_type":"Bearer","expires_in":3600})"};

int tests = 0;

// ---- tests -----------------------------------------------------------------

void test_forms() {
    tests++;
    CHECK_EQ(pairing::form_encode({{"a b", "x&y=z"}, {"k", "-_.~/"}}), std::string("a%20b=x%26y%3Dz&k=-_.~%2F"));
    CHECK_EQ(pairing::authorize_form("cid", "streaming"), std::string("client_id=cid&scope=streaming"));
    CHECK_EQ(pairing::token_form("cid", "d c"),
             std::string("client_id=cid&device_code=d%20c&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3A"
                         "device_code"));
}

void test_parse_device_code() {
    tests++;
    pairing::DeviceCode dc;
    std::string why;
    CHECK(pairing::parse_device_code(Fake().authorize[0].body, &dc, &why));
    CHECK_EQ(dc.device_code, std::string("dev-1"));
    CHECK_EQ(dc.user_code, std::string("ABC123"));
    CHECK_EQ(dc.verification_uri, std::string("https://spotify.com/pair"));
    CHECK_EQ(dc.expires_in, 3599);
    CHECK_EQ(dc.interval, 5);

    // Missing optional fields get defaults; silly intervals are clamped.
    pairing::DeviceCode d2;
    CHECK(pairing::parse_device_code(R"({"device_code":"d","user_code":"U","interval":0})", &d2, &why));
    CHECK_EQ(d2.verification_uri, std::string(pairing::kDefaultVerificationUri));
    CHECK(d2.expires_in > 0);
    CHECK_EQ(d2.interval, 1);
    CHECK(pairing::parse_device_code(R"({"device_code":"d","user_code":"U","interval":900})", &d2, &why));
    CHECK_EQ(d2.interval, 60);

    pairing::DeviceCode bad;
    CHECK(!pairing::parse_device_code(R"({"device_code":"d"})", &bad, &why));
    CHECK(!pairing::parse_device_code(R"({"user_code":"U"})", &bad, &why));
    CHECK(!pairing::parse_device_code("not json", &bad, &why));
    CHECK(!pairing::parse_device_code("", &bad, &why));
}

void test_parse_token_reply() {
    tests++;
    pairing::TokenReply t = pairing::parse_token_reply(kToken);
    CHECK(t.poll == Poll::Token);
    CHECK_EQ(t.access_token, std::string("tok-xyz"));
    CHECK_EQ(t.expires_in, 3600);
    CHECK(pairing::parse_token_reply({200, "{}"}).poll == Poll::Failed);
    CHECK(pairing::parse_token_reply(kPending).poll == Poll::Pending);
    CHECK(pairing::parse_token_reply(kSlowDown).poll == Poll::SlowDown);
    CHECK(pairing::parse_token_reply({429, ""}).poll == Poll::SlowDown);
    CHECK(pairing::parse_token_reply({400, R"({"error":"expired_token"})"}).poll == Poll::Expired);
    CHECK(pairing::parse_token_reply({400, R"({"error":"access_denied"})"}).poll == Poll::Denied);
    CHECK(pairing::parse_token_reply({0, ""}).poll == Poll::Retry);
    CHECK(pairing::parse_token_reply({503, "<html>"}).poll == Poll::Retry);
    pairing::TokenReply odd = pairing::parse_token_reply({400, R"({"error":"invalid_client"})"});
    CHECK(odd.poll == Poll::Failed);
    CHECK_EQ(odd.error, std::string("invalid_client"));
}

void test_token_login_message() {
    tests++;
    std::vector<uint8_t> msg = pairing::build_token_login("tok", "0123456789abcdef0123456789abcdef01234567",
                                                          "cspot-player", "cspot-1.1");
    Message outer;
    CHECK(decode(msg, &outer));
    Message creds;
    Message system;
    CHECK(decode(outer.find(10)->second.bytes, &creds));
    CHECK(decode(outer.find(50)->second.bytes, &system));
    CHECK_EQ(text(outer, 70), std::string("cspot-1.1"));
    // A token login carries no username (the AP takes it from the token).
    CHECK(creds.find(10) == creds.end());
    CHECK_EQ(creds.find(20)->second.value, static_cast<uint64_t>(pairing::kAuthSpotifyToken));
    CHECK_EQ(text(creds, 30), std::string("tok"));
    CHECK_EQ(text(system, 90), std::string("cspot-player"));
    CHECK_EQ(text(system, 100), std::string("0123456789abcdef0123456789abcdef01234567"));
    CHECK(system.find(10) != system.end());
    CHECK(system.find(60) != system.end());
}

void test_ap_welcome() {
    tests++;
    pairing::StoredCredentials c;
    CHECK(pairing::parse_ap_welcome(welcome("someuser", 1, "reusable-secret"), &c));
    CHECK_EQ(c.username, std::string("someuser"));
    CHECK_EQ(c.auth_type, pairing::kAuthStoredCredentials);
    CHECK_EQ(std::string(c.auth_data.begin(), c.auth_data.end()), std::string("reusable-secret"));

    pairing::StoredCredentials none;
    CHECK(!pairing::parse_ap_welcome(welcome("", 1, "x"), &none));          // no username
    CHECK(!pairing::parse_ap_welcome(welcome("u", 1, ""), &none));          // no reusable data
    CHECK(!pairing::parse_ap_welcome(welcome("u", -1, "x"), &none));        // no type
    CHECK(!pairing::parse_ap_welcome(welcome("u", 3, "x"), &none));         // a token again: not reusable
    CHECK(!pairing::parse_ap_welcome(welcome("u", 0, "x"), &none));         // a password: dead
    std::vector<uint8_t> cut = welcome("u", 1, "secret");
    cut.resize(cut.size() - 4);
    CHECK(!pairing::parse_ap_welcome(cut, &none));
    CHECK(!pairing::parse_ap_welcome({0x0b, 0x01}, &none));  // wire type 3
    CHECK(!pairing::parse_ap_welcome({}, &none));
}

void test_transports() {
    tests++;
    int real_calls = 0;
    pairing::HttpPost real = [&](const std::string &, const std::string &) {
        real_calls++;
        return HttpReply{200, "{}"};
    };
    // Loopback (Vita3K harness): never the real transport.
    pairing::HttpPost loop = pairing::select_transport(true, real);
    HttpReply a = loop(pairing::kAuthorizeUrl, pairing::authorize_form("c", "s"));
    CHECK_EQ(a.status, 200L);
    pairing::DeviceCode dc;
    std::string why;
    CHECK(pairing::parse_device_code(a.body, &dc, &why));
    CHECK_EQ(dc.user_code, std::string(pairing::kOfflineUserCode));
    CHECK(pairing::parse_token_reply(loop(pairing::kTokenUrl, "x")).poll == Poll::Pending);
    CHECK_EQ(loop("https://example.invalid/", "").status, 0L);
    CHECK_EQ(real_calls, 0);
    // No real transport at all: offline too.
    CHECK_EQ(pairing::select_transport(false, nullptr)(pairing::kTokenUrl, "x").status, 400L);
    CHECK_EQ(real_calls, 0);
    // Outside loopback: the real one.
    pairing::select_transport(false, real)(pairing::kTokenUrl, "x");
    CHECK_EQ(real_calls, 1);
}

void test_flow_approved() {
    tests++;
    Fake f;
    f.polls = {kPending, {0, ""}, {503, ""}, kPending, kToken};
    Controller c;
    c.configure(f.platform());
    CHECK(c.start());
    CHECK(c.snapshot().phase == Phase::Approved);
    CHECK_EQ(f.tokens, 1);
    CHECK_EQ(f.token, std::string("tok-xyz"));
    CHECK_EQ(f.poll_times.size(), static_cast<size_t>(5));
    for (size_t i = 1; i < f.poll_times.size(); i++) CHECK_EQ(f.poll_times[i] - f.poll_times[i - 1], 5000u);
    CHECK_EQ(f.requests[0].first, std::string(pairing::kAuthorizeUrl));
    CHECK_EQ(f.requests[1].second, pairing::token_form("client", "dev-1"));
    // No new code while the AP login runs.
    CHECK(!c.start());
    // main.cpp reports a refused AP login: a new code may be asked.
    c.fail("Spotify refused this login. Get a new code.");
    pairing::Snapshot s = c.snapshot();
    CHECK(s.phase == Phase::Failed);
    CHECK_EQ(s.message, std::string("Spotify refused this login. Get a new code."));
    f.polls = {kToken};
    f.poll_times.clear();
    CHECK(c.start());
    CHECK_EQ(f.tokens, 2);
}

void test_flow_code_shown() {
    tests++;
    Fake f;
    Controller c;
    // Look at the snapshot while the code is up (from inside the 2nd poll).
    pairing::Snapshot seen;
    f.polls = {kPending, kPending, kToken};
    f.on_poll = [&](int n) {
        if (n == 2) seen = c.snapshot();
    };
    c.configure(f.platform());
    c.start();
    CHECK(seen.phase == Phase::Code);
    CHECK_EQ(seen.user_code, std::string("ABC123"));
    CHECK_EQ(seen.verification_uri, std::string("https://spotify.com/pair"));
    CHECK_EQ(seen.verification_uri_complete, std::string("https://spotify.com/pair?code=ABC123"));
    CHECK_EQ(seen.seconds_left, 3599 - 10);
    CHECK(!seen.offline);
}

void test_flow_slow_down() {
    tests++;
    Fake f;
    f.polls = {kSlowDown, kSlowDown, kPending, kToken};
    Controller c;
    c.configure(f.platform());
    c.start();
    CHECK(c.snapshot().phase == Phase::Approved);
    CHECK_EQ(f.poll_times[1] - f.poll_times[0], 10000u);
    CHECK_EQ(f.poll_times[2] - f.poll_times[1], 15000u);
    CHECK_EQ(f.poll_times[3] - f.poll_times[2], 15000u);
}

void test_flow_errors() {
    tests++;
    struct Case {
        HttpReply poll;
        const char *message;
    };
    const Case cases[] = {
        {{400, R"({"error":"expired_token"})"}, "The code expired. Get a new one."},
        {{400, R"({"error":"access_denied"})"}, "The login was declined on Spotify."},
        {{400, R"({"error":"invalid_grant"})"}, "Spotify refused the code (invalid_grant)."},
    };
    for (const Case &k : cases) {
        Fake f;
        f.polls = {kPending, k.poll};
        Controller c;
        c.configure(f.platform());
        c.start();
        pairing::Snapshot s = c.snapshot();
        CHECK(s.phase == Phase::Failed);
        CHECK_EQ(s.message, std::string(k.message));
        CHECK(s.user_code.empty());
        CHECK_EQ(f.tokens, 0);
    }

    // The deadline ends a code that is never approved.
    Fake f;
    f.authorize = {{200, R"({"device_code":"d","user_code":"U","expires_in":12,"interval":5})"}};
    f.polls = {kPending};
    Controller c;
    c.configure(f.platform());
    c.start();
    CHECK(c.snapshot().phase == Phase::Failed);
    CHECK_EQ(c.snapshot().message, std::string("The code expired. Get a new one."));
    CHECK_EQ(f.poll_times.size(), static_cast<size_t>(2));

    // No code at all.
    Fake off;
    off.authorize = {{0, ""}};
    Controller c2;
    c2.configure(off.platform());
    c2.start();
    CHECK_EQ(c2.snapshot().message, std::string("No connection to Spotify."));
    Fake refused;
    refused.authorize = {{400, R"({"error":"invalid_client"})"}};
    Controller c3;
    c3.configure(refused.platform());
    c3.start();
    CHECK_EQ(c3.snapshot().message, std::string("Spotify gave no code (HTTP 400)."));
    Fake garbled;
    garbled.authorize = {{200, "<html>"}};
    Controller c4;
    c4.configure(garbled.platform());
    c4.start();
    CHECK_EQ(c4.snapshot().message, std::string("Spotify sent an unreadable code."));
    CHECK_EQ(garbled.poll_times.size(), static_cast<size_t>(0));
}

void test_cancel() {
    tests++;
    Fake f;
    Controller c;
    f.polls = {kPending, kPending, kToken};
    f.on_poll = [&](int n) {
        if (n == 2) c.cancel();  // B pressed while the 2nd poll was in flight
    };
    c.configure(f.platform());
    c.start();
    CHECK(c.snapshot().phase == Phase::Idle);
    CHECK_EQ(f.tokens, 0);
    CHECK_EQ(f.poll_times.size(), static_cast<size_t>(2));

    // A new code replaces the running one: the old run stops polling.
    Fake g;
    Controller c2;
    g.polls = {kPending};
    unsigned first = 0;
    bool restarted = false;
    g.on_poll = [&](int) {
        if (restarted) return;
        restarted = true;
        first = c2.generation();
        g.polls = {kToken};
        c2.start();  // runs the new flow to Approved inline
    };
    c2.configure(g.platform());
    c2.start();
    CHECK(c2.generation() == first + 1);
    CHECK(c2.snapshot().phase == Phase::Approved);
    CHECK_EQ(g.tokens, 1);
}

void test_not_ready() {
    tests++;
    Controller c;
    CHECK(!c.start());
    CHECK(c.snapshot().phase == Phase::Failed);
    CHECK_EQ(c.snapshot().message, std::string("Code login is not available."));

    Fake f;
    f.spawn_ok = false;
    Controller c2;
    c2.configure(f.platform());
    CHECK(!c2.start());
    CHECK_EQ(c2.snapshot().message, std::string("Could not start the code login."));
    CHECK(f.requests.empty());
}

void test_loopback_flow() {
    tests++;
    int real_calls = 0;
    pairing::HttpPost real = [&](const std::string &, const std::string &) {
        real_calls++;
        return kToken;
    };
    Fake f;
    Controller c;
    pairing::Platform p = f.platform();
    p.offline = true;
    pairing::HttpPost offline = pairing::select_transport(true, real);
    int polls = 0;
    pairing::Snapshot seen;
    p.post = [&](const std::string &url, const std::string &form) {
        if (url == pairing::kTokenUrl && ++polls == 20) {
            seen = c.snapshot();
            c.cancel();
        }
        return offline(url, form);
    };
    c.configure(p);
    c.start();
    CHECK_EQ(real_calls, 0);
    CHECK_EQ(f.tokens, 0);
    CHECK(seen.phase == Phase::Code);
    CHECK(seen.offline);
    CHECK_EQ(seen.user_code, std::string(pairing::kOfflineUserCode));
    CHECK(c.snapshot().offline);
    CHECK(c.snapshot().phase == Phase::Idle);
}

}  // namespace

int main() {
    test_forms();
    test_parse_device_code();
    test_parse_token_reply();
    test_token_login_message();
    test_ap_welcome();
    test_transports();
    test_flow_approved();
    test_flow_code_shown();
    test_flow_slow_down();
    test_flow_errors();
    test_cancel();
    test_not_ready();
    test_loopback_flow();
    return check_report("pairing", tests);
}
