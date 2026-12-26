// The link to Spotify, held by link_test.cpp: it reads what was sent, cuts the
// link and takes the network away.
#pragma once
#include <atomic>
#include <chrono>  // NOLINT
#include <functional>
#include <memory>
#include <stdexcept>
#include <thread>  // NOLINT
#include <vector>

#include "Packet.h"

struct Server {
    static inline std::atomic<int> sent{0};
    static inline std::atomic<int> logins{0};
    static inline std::atomic<bool> cut{false};    // the running link is dead
    static inline std::atomic<bool> away{false};   // no new link either
    static inline std::atomic<bool> refuses{false};    // the login, not the link
    static inline std::atomic<bool> answers{false};    // the next request, once
    static void pause() { std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
};

struct PlainConnection {
    std::function<bool()> timeoutHandler;
    int apSock = -1;
};

struct ShannonConnection {
    std::shared_ptr<PlainConnection> conn = std::make_shared<PlainConnection>();

    void sendPacket(uint8_t, std::vector<uint8_t> &) { Server::sent++; }
    std::unique_ptr<Packet> recvPacket() {
        while (!Server::cut && !(conn->timeoutHandler && conn->timeoutHandler())) {
            if (Server::answers.exchange(false)) return std::make_unique<Packet>(0xb2, std::vector<uint8_t>());
            Server::pause();
        }
        throw std::runtime_error("the link is gone");
    }
};
