#pragma once

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace spotivita {

inline bool setBlocking(int fd, bool blocking) {
#ifdef SO_NONBLOCK   // the Vita, whose fcntl has no such flag for sockets
    int on = blocking ? 0 : 1;
    return setsockopt(fd, SOL_SOCKET, SO_NONBLOCK, reinterpret_cast<const char *>(&on), sizeof on) == 0;
#else
    const int flags = fcntl(fd, F_GETFL, 0);
    return fcntl(fd, F_SETFL, blocking ? flags & ~O_NONBLOCK : flags | O_NONBLOCK) == 0;
#endif
}

// A connected TCP socket whose reads and writes give up after `ioSeconds`, or
// -1 with errno. connect() alone has no limit: on a Wi-Fi that comes and goes
// it held the reconnection for over a minute.
inline int connectWithin(const struct sockaddr *address, socklen_t length, int connectMs, int ioSeconds) {
    const int fd = socket(address->sa_family, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int error = 0;
    setBlocking(fd, false);
    if (connect(fd, address, length) != 0) {
        error = errno;
        if (error == EINPROGRESS || error == EWOULDBLOCK || error == EAGAIN) {
            struct pollfd wait = {fd, POLLOUT, 0};
            const int ready = poll(&wait, 1, connectMs);
            if (ready > 0) {
                socklen_t size = sizeof error;
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &size) != 0) error = errno;
            } else {
                error = ready == 0 ? ETIMEDOUT : errno;
            }
        }
    }
    if (error != 0) {
        close(fd);
        errno = error;
        return -1;
    }
    setBlocking(fd, true);
    struct timeval limit = {};
    limit.tv_sec = ioSeconds;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&limit), sizeof limit);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&limit), sizeof limit);
    return fd;
}

// Whether the network still answers while a link says nothing: a second
// connection to the same address, of which nothing is sent.
class Probe {
 public:
    ~Probe() { end(); }
    void end() {
        if (fd_ >= 0) close(fd_);
        fd_ = -1;
        answered_ = false;
    }
    // True a second after it got through: what the silent link holds comes in
    // at the same moment, and has that second to be read.
    bool answers(const struct sockaddr *address, socklen_t length, uint64_t nowMs) {
        if (answered_) return nowMs - answeredMs_ >= 1000;
        if (fd_ < 0) {
            fd_ = socket(address->sa_family, SOCK_STREAM, 0);
            if (fd_ < 0) return false;
            setBlocking(fd_, false);
            if (connect(fd_, address, length) != 0 && errno != EINPROGRESS && errno != EWOULDBLOCK && errno != EAGAIN) {
                end();
            }
            return false;
        }
        struct pollfd wait = {fd_, POLLOUT, 0};
        if (poll(&wait, 1, 0) <= 0) return false;
        int error = 0;
        socklen_t size = sizeof error;
        if (getsockopt(fd_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &size) != 0 || error != 0) {
            end();   // refused by the console itself when it has no Wi-Fi: again
            return false;
        }
        answered_ = true;
        answeredMs_ = nowMs;
        return false;
    }

 private:
    int fd_ = -1;
    bool answered_ = false;
    uint64_t answeredMs_ = 0;
};

}  // namespace spotivita
