// The link to an access point, over a pair of sockets: what a packet costs the
// network, and what happens when the Wi-Fi takes nothing.
#include "ShannonConnection.h"
#include <sys/socket.h>
#include <sys/time.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <thread>

static std::atomic<int> sends{0}, reads{0};
static std::atomic<size_t> most{~size_t(0)};

extern "C" ssize_t __real_send(int, const void *, size_t, int);
extern "C" ssize_t __wrap_send(int fd, const void *data, size_t size, int flags) {
    sends++;
    return __real_send(fd, data, std::min<size_t>(size, most), flags);
}
extern "C" ssize_t __real_recv(int, void *, size_t, int);
extern "C" ssize_t __wrap_recv(int fd, void *data, size_t size, int flags) {
    reads++;
    return __real_recv(fd, data, size, flags);
}
void spotivita_ap_result(bool) {}

#define CHECK(ok) do { if (!(ok)) { \
    std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #ok); std::_Exit(1); } } while (0)

struct Link {
    std::shared_ptr<PlainConnection> here = std::make_shared<PlainConnection>();
    std::shared_ptr<PlainConnection> there = std::make_shared<PlainConnection>();
    ShannonConnection vita, spotify;
    Link() {
        int pair[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        int room = 16 * 1024;
        struct timeval second = {1, 0};
        for (int end : pair) {
            setsockopt(end, SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
            setsockopt(end, SOL_SOCKET, SO_RCVTIMEO, &second, sizeof second);
        }
        here->apSock = pair[0];
        there->apSock = pair[1];
        std::vector<uint8_t> a(32, 1), b(32, 2);
        vita.wrapConnection(here, a, b);
        spotify.wrapConnection(there, b, a);
    }
};

static std::vector<uint8_t> bytes(size_t size, uint8_t first = 0) {
    std::vector<uint8_t> data(size);
    for (size_t i = 0; i < size; i++) data[i] = static_cast<uint8_t>(first + i * 7);
    return data;
}

// Values of cspot's own Shannon, before it was replaced.
static void sameCipher() {
    Shannon cipher;
    cipher.key(std::vector<uint8_t>(32, 1));
    cipher.nonce(7);
    std::vector<uint8_t> data = {0xb2, 0, 5, 'h', 'e', 'l', 'l', 'o'}, mac(4);
    cipher.encrypt(data);
    cipher.finish(mac);
    CHECK((data == std::vector<uint8_t>{0x86, 0x03, 0x7e, 0xc3, 0x2a, 0x82, 0x55, 0xbd}));
    CHECK((mac == std::vector<uint8_t>{0xb0, 0x42, 0x31, 0xa7}));
}

static void onePacketOneCall() {
    Link link;
    auto queue = bytes(8000);
    sends = reads = 0;
    link.vita.sendPacket(0xb2, queue);
    CHECK(sends == 1);
    auto got = link.spotify.recvPacket();
    CHECK(got->command == 0xb2 && got->data == queue);
    CHECK(reads == 1);

    std::vector<uint8_t> nothing;
    link.vita.sendPacket(0x49, nothing);
    got = link.spotify.recvPacket();
    CHECK(got->command == 0x49 && got->data.empty());
}

static void takenInParts() {
    Link link;
    auto queue = bytes(8000);
    most = 1000;
    link.vita.sendPacket(0xb3, queue);
    most = ~size_t(0);
    auto got = link.spotify.recvPacket();
    CHECK(got->command == 0xb3 && got->data == queue);
}

// Nobody reads at the other end, as when the Wi-Fi goes silent.
static void silentLinkHoldsNobody() {
    Link link;
    const auto began = std::chrono::steady_clock::now();
    for (int i = 0; i < 12; i++) {
        auto queue = bytes(8000, i);
        link.vita.sendPacket(0xb2, queue);
    }
    CHECK(std::chrono::steady_clock::now() - began < std::chrono::milliseconds(500));
    CHECK(!link.here->flush());

    // All of it arrives in order once it is back, sent by whoever reads.
    std::thread reader([&] { CHECK(link.vita.recvPacket()->command == 0x04); });
    std::atomic<bool> done{false};
    std::thread cspot([&] {
        while (!done) {
            link.here->flush();
            usleep(1000);
        }
    });
    for (int i = 0; i < 12; i++) {
        auto got = link.spotify.recvPacket();
        CHECK(got->command == 0xb2 && got->data == bytes(8000, i));
    }
    done = true;
    cspot.join();
    CHECK(link.here->flush());
    std::vector<uint8_t> nothing;
    link.spotify.sendPacket(0x04, nothing);
    reader.join();
}

// A link that takes nothing for too long ends, and its reader learns it.
static void fullLinkEnds() {
    Link link;
    auto queue = bytes(8000);
    for (int i = 0; i < 40; i++) link.vita.sendPacket(0xb2, queue);
    bool lost = false;
    try { link.vita.recvPacket(); } catch (const std::exception &) { lost = true; }
    CHECK(lost);
}

static void deadLink() {
    Link link;
    link.there->closeSocket();
    auto queue = bytes(8000);
    link.vita.sendPacket(0xb2, queue);   // throws nothing at the buttons
    CHECK(link.here->flush());
    bool lost = false;
    try { link.vita.recvPacket(); } catch (const std::exception &) { lost = true; }
    CHECK(lost);
    // What was left of the old link never goes out on the next one.
    link.here->closeSocket();
    CHECK(link.here->flush());
}

int main() {
    signal(SIGPIPE, SIG_IGN);
    sameCipher();
    onePacketOneCall();
    takenInParts();
    silentLinkHoldsNobody();
    fullLinkEnds();
    deadLink();
    std::puts("wire: 6 tests passed");
}
