// Stand-in for the lookup of the access points: login_test.cpp holds the list.
#pragma once
#include <sys/socket.h>
#include <unistd.h>

#include <string>

struct Lookup {
    static inline std::string answer;
};

namespace spotivita {
inline int connectWithin(const struct sockaddr *, socklen_t, int, int) {
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, ends) != 0) return -1;
    if (write(ends[1], Lookup::answer.data(), Lookup::answer.size()) < 0) return -1;
    shutdown(ends[1], SHUT_WR);   // the other end stays: the question is written to it
    return ends[0];
}
}  // namespace spotivita
