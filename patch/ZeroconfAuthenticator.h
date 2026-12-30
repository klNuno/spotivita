#ifndef ZEROCONFAUTHENTICATOR_H
#define ZEROCONFAUTHENTICATOR_H

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include "Crypto.h"
#include "HttpServer.h"
#include "LoginBlob.h"

// Spotivita: false when this login is not taken, and the phone is told.
typedef std::function<bool(std::shared_ptr<LoginBlob>)> authCallback;

#ifdef VITA
// Shows or hides the console in the phones' device list, once announce() said
// where it is. The app turns it off when a login starts.
void spotivita_advertise(bool on);
#endif

class ZeroconfAuthenticator {
private:
    Crypto crypto;
    authCallback gotBlobCallback;
    std::string buildJsonInfo();
    bool handleAddUser(std::map<std::string, std::string>& queryData);
public:
    explicit ZeroconfAuthenticator(authCallback callback);
    // What a phone asks of /spotify_info, and the login it sends there. The
    // login ends in the callback.
    std::string answer(HttpRequest &request);
#ifdef VITA
    // Tells the phones around of the server on that port.
    void announce(uint16_t port);
#endif
};

#endif
