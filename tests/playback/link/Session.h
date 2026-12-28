#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "ShannonConnection.h"

struct LoginBlob {};

struct Session {
    std::shared_ptr<ShannonConnection> shanConn = std::make_shared<ShannonConnection>();
    std::shared_ptr<LoginBlob> authBlob;

    // As on the console, where a lookup or a connect takes its time to fail.
    void connectWithRandomAp() {
        Server::tries++;
        if (Server::noWifi) throw std::runtime_error("no network");
        while (Server::away) Server::pause();
        Server::cut = false;
    }
    std::vector<uint8_t> authenticate(std::shared_ptr<LoginBlob> blob) {
        if (Server::refusesForNow) throw std::runtime_error("another access point");
        if (Server::refuses) return {};
        authBlob = blob;
        Server::logins++;
        return {1};
    }
};
