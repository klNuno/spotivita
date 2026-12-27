// connect() with a limit: what a lost Wi-Fi leaves the reconnection to wait for.
#include <arpa/inet.h>

#include <chrono>  // NOLINT
#include <vector>

#include "../check.h"
#include "NetConnect.h"

namespace {

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

const sockaddr *raw(const sockaddr_in &a) { return reinterpret_cast<const sockaddr *>(&a); }

// Listens on a free local port with room for `backlog` calls.
int listenOn(sockaddr_in *address, int backlog) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    *address = {};
    address->sin_family = AF_INET;
    address->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof *address;
    if (bind(fd, raw(*address), size) != 0 || listen(fd, backlog) != 0) return -1;
    getsockname(fd, reinterpret_cast<sockaddr *>(address), &size);
    return fd;
}

}  // namespace

int main() {
    sockaddr_in address;
    int server = listenOn(&address, 4);
    CHECK(server >= 0);

    // Connected, blocking again, and a read gives up on a silent server.
    int fd = spotivita::connectWithin(raw(address), sizeof address, 1000, 1);
    CHECK(fd >= 0);
    char byte;
    int64_t start = nowMs();
    CHECK(recv(fd, &byte, 1, 0) < 0);
    CHECK(errno == EAGAIN);
    CHECK(nowMs() - start >= 900);
    close(fd);

    // Refused: said at once, with the reason.
    close(server);
    start = nowMs();
    CHECK_EQ(spotivita::connectWithin(raw(address), sizeof address, 5000, 1), -1);
    CHECK_EQ(errno, ECONNREFUSED);
    CHECK(nowMs() - start < 1000);

    // No answer at all: a full queue drops the calls that follow.
    server = listenOn(&address, 0);
    std::vector<int> held;
    int last = 0;
    for (int i = 0; i < 8 && last >= 0; i++) {
        start = nowMs();
        last = spotivita::connectWithin(raw(address), sizeof address, 300, 1);
        if (last >= 0) held.push_back(last);
    }
    CHECK_EQ(last, -1);
    CHECK_EQ(errno, ETIMEDOUT);
    CHECK(nowMs() - start >= 290 && nowMs() - start < 1500);
    // The network is silent, then answers: a second look confirms it.
    spotivita::Probe probe;
    for (int i = 0; i < 5; i++) CHECK(!probe.answers(raw(address), sizeof address));
    for (int one : held) close(one);
    close(server);
    probe.end();
    server = listenOn(&address, 4);
    CHECK(!probe.answers(raw(address), sizeof address));
    usleep(50000);
    CHECK(!probe.answers(raw(address), sizeof address));
    CHECK(probe.answers(raw(address), sizeof address));
    close(server);
    probe.end();
    for (int i = 0; i < 5; i++) CHECK(!probe.answers(raw(address), sizeof address));   // refused
    return check_report("connect", 4);
}
