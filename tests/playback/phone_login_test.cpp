// What a phone, or anything else on the network, posts to sign the console in.
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../check.h"
#include "ConfigJSON.h"
#include "ZeroconfAuthenticator.h"

std::shared_ptr<ConfigJSON> configMan = std::make_shared<ConfigJSON>();
extern char deviceId[];

namespace {

using Bytes = std::vector<uint8_t>;

struct Server : bell::BaseHTTPServer {
    std::map<bell::RequestType, bell::httpHandler> handlers;
    std::string body;
    void registerHandler(bell::RequestType type, const std::string &, bell::httpHandler handler) override {
        handlers[type] = handler;
    }
    void respond(const bell::HTTPResponse &response) override { body = response.body; }
};

const Bytes phoneKey(96, 5);

// Encrypts as a phone does: `login` for the console, then all of it for the link.
Bytes seal(Bytes login, bool rightMac = true) {
    Crypto crypto;
    while (login.size() % 16 != 0) login.push_back(0);
    for (size_t i = 16; i < login.size(); i++) login[i] ^= login[i - 16];
    const std::string text = crypto.base64Encode(login);
    Bytes data(text.begin(), text.end());

    Bytes key = Crypto::digest(crypto.dhCalculateShared(phoneKey));
    key.resize(16);
    auto derived = [&](const std::string &name) { return crypto.sha1HMAC(key, Bytes(name.begin(), name.end())); };
    Bytes iv(16, 9), cipher = derived("encryption");
    cipher.resize(16);
    crypto.aesCTRXcrypt(cipher, iv, data.data(), data.size());
    Bytes blob = iv, mac = crypto.sha1HMAC(derived("checksum"), data);
    if (!rightMac) mac[0] ^= 1;
    Crypto::join(&blob, data);
    Crypto::join(&blob, mac);
    return blob;
}

// Something of 3 bytes, the type of the credentials, their size, then them.
Bytes login(uint8_t skipped, uint8_t size) {
    Bytes data = {'I', skipped, 7, 7, 7, 'P', 1, 'Q', size};
    for (int i = 0; i < 20; i++) data.push_back(static_cast<uint8_t>(100 + i));
    return data;
}

struct Console {
    std::shared_ptr<Server> server = std::make_shared<Server>();
    std::shared_ptr<LoginBlob> got;
    bool busy = false;
    ZeroconfAuthenticator zeroconf{[this](std::shared_ptr<LoginBlob> blob) {
        got = blob;
        return !busy;
    }, server};

    Console() { zeroconf.registerHandlers(); }
    // Whether the phone hears that its login was taken.
    bool post(const Bytes &blob, const std::string &user = "someone") {
        Crypto crypto;
        bell::HTTPRequest request{};
        request.queryParams = {{"userName", user}, {"clientKey", crypto.base64Encode(phoneKey)}, {"deviceName", "phone"}};
        if (!blob.empty()) request.queryParams["blob"] = crypto.base64Encode(blob);
        got = nullptr;
        server->handlers[bell::RequestType::POST](request);
        const bool ok = server->body.find("ERROR-OK") != std::string::npos;
        CHECK(ok || server->body.find("ERROR-LOGIN-FAILED") != std::string::npos);
        CHECK_EQ(server->body.find("101") != std::string::npos, ok);
        return ok;
    }
};

}  // namespace

int main() {
    Console console;
    CHECK(console.post(seal(login(3, 20))));
    CHECK(console.got != nullptr && console.got->username == "someone" && console.got->authType == 1);
    CHECK(console.got != nullptr && console.got->authData.size() == 20 && console.got->authData[19] == 119);

    // Nothing in it, noise, a wrong seal.
    CHECK(!console.post({}));
    for (uint8_t noise = 0; noise < 50; noise++) CHECK(!console.post(Bytes(68, noise)));
    CHECK(!console.post(seal(login(3, 20), false)));
    CHECK(!console.post(seal({})));
    // The right seal around sizes that lead out of it.
    CHECK(!console.post(seal(login(3, 60))));
    CHECK(!console.post(seal(login(120, 20))));
    CHECK(!console.post(seal(login(3, 0))));
    Bytes large = login(3, 0xff);
    large.insert(large.begin() + 9, 0x7f);   // 16 KB, all there
    large.resize(17000);
    CHECK(!console.post(seal(large)));
    CHECK(!console.post(seal(login(3, 20)), ""));
    CHECK(!console.post(seal(login(3, 20)), std::string(40, 'a')));
    CHECK(console.got == nullptr);

    // Another login runs.
    console.busy = true;
    CHECK(!console.post(seal(login(3, 20))));
    return check_report("phone_login_test", 1);
}
