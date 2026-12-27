#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

// What the mDNS responder reads of a packet (patch/ZeroconfAuthenticator.cpp).
// No Vita header here: tests/mdns_test.cpp runs it on the PC.
namespace mdns {

// Reads the name at `at`, following compression pointers, as "a.b.c" in lower
// case. Returns where the record goes on, 0 when the packet is broken.
inline size_t read_name(const uint8_t *packet, size_t size, size_t at, std::string *name) {
    name->clear();
    size_t next = 0;
    for (int jumps = 0; at < size;) {
        const uint8_t length = packet[at];
        if (length == 0) return next != 0 ? next : at + 1;
        if ((length & 0xC0) == 0xC0) {
            if (at + 1 >= size || ++jumps > 8) return 0;
            if (next == 0) next = at + 2;
            at = (length & 0x3F) << 8 | packet[at + 1];
            continue;
        }
        if (length > 63 || at + 1 + length > size) return 0;
        if (!name->empty()) *name += '.';
        for (size_t i = 0; i < length; i++) {
            const char c = static_cast<char>(packet[at + 1 + i]);
            *name += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        }
        at += 1 + length;
    }
    return 0;
}

// True for a question about `service` ("_x._tcp.local"). Never for an answer:
// the console hears its own announcements, and taking one for a question made it
// answer itself 65 times a second.
inline bool asks_for(const uint8_t *packet, size_t size, const std::string &service) {
    if (size < 12 || (packet[2] & 0x80) != 0) return false;
    const int questions = packet[4] << 8 | packet[5];
    size_t at = 12;
    std::string name;
    for (int i = 0; i < questions; i++) {
        at = read_name(packet, size, at, &name);
        if (at == 0 || at + 4 > size) return false;
        at += 4;
        // The service itself, or our entry in it ("Spotivita._x._tcp.local").
        if (name.size() >= service.size() &&
            name.compare(name.size() - service.size(), service.size(), service) == 0) return true;
    }
    return false;
}

// When to speak. RFC 6762: a multicast answer at most once a second. The
// announcements nobody asked for go on every five seconds, for a phone whose
// question the console's sleeping radio missed. They stop at the login.
class Pace {
 public:
    static constexpr uint64_t ANSWER_US = 1000000;
    static constexpr uint64_t ANNOUNCE_US = 5000000;

    // How long to listen before the next announcement is due.
    uint64_t wait(uint64_t now) const { return due_ > now ? due_ - now : 0; }
    bool announce(uint64_t now) {
        if (now < due_) return false;
        // The first ones closer together: a phone may already be looking.
        due_ = now + (sent_ < 2 ? ANSWER_US : ANNOUNCE_US);
        if (sent_ < 2) sent_++;
        last_ = now;
        return true;
    }
    bool answer(uint64_t now) {
        if (now < last_ + ANSWER_US) return false;
        last_ = now;
        return true;
    }

 private:
    uint64_t due_ = 0, last_ = 0;
    int sent_ = 0;
};

}  // namespace mdns
