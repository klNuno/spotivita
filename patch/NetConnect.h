#pragma once

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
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

}  // namespace spotivita
