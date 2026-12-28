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
    static inline std::atomic<bool> refusesForNow{false};
    static inline std::atomic<bool> answers{false};    // the next request, once
    static inline std::atomic<int> audio{-1};          // the size of this range, and no more
    static inline std::atomic<int> keyCode{-1};        // the last key is refused with it, 0 gives the key
    static inline std::atomic<int> keySequence{0};     // of the last key asked for
    static inline std::atomic<bool> noWifi{false};     // the console itself has no network
    static inline std::atomic<int> tries{0};           // connections asked for
    static inline std::atomic<int> pingLimitMs{125000};
    static void pause() { std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
};

struct PlainConnection {
    std::function<bool()> timeoutHandler;
    int apSock = -1;
    bool flush() { return true; }
};

struct ShannonConnection {
    std::shared_ptr<PlainConnection> conn = std::make_shared<PlainConnection>();

    void sendPacket(uint8_t command, std::vector<uint8_t> &data) {
        if (command == 0x0c) Server::keySequence = data[data.size() - 3];
        Server::sent++;
    }
    std::unique_ptr<Packet> recvPacket() {
        while (!Server::cut && !(conn->timeoutHandler && conn->timeoutHandler())) {
            if (Server::answers.exchange(false)) return std::make_unique<Packet>(0xb2, std::vector<uint8_t>());
            const int range = Server::audio.exchange(-1);
            if (range >= 0) {
                std::vector<uint8_t> size(24);
                size[1] = static_cast<uint8_t>(range);
                size[7] = 1;
                return std::make_unique<Packet>(0x09, size);
            }
            const int code = Server::keyCode.exchange(-1);
            if (code >= 0) {
                std::vector<uint8_t> answer(code == 0 ? 20 : 6);
                answer[3] = static_cast<uint8_t>(Server::keySequence);
                if (code > 0) answer[5] = static_cast<uint8_t>(code);
                return std::make_unique<Packet>(code == 0 ? 0x0d : 0x0e, answer);
            }
            Server::pause();
        }
        throw std::runtime_error("the link is gone");
    }
};
