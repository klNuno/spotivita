// Host tests for patch/MdnsPacket.h: whom the mDNS responder answers. On the
// console it took its own announcements for questions and answered them without
// end: 20,044 packets in five minutes (Vita log of 2026-12-27).

#include <cstdint>
#include <string>
#include <vector>

#include "MdnsPacket.h"
#include "check.h"

namespace {

const char SERVICE[] = "_spotify-connect._tcp.local";
using Bytes = std::vector<uint8_t>;

void name(Bytes *b, const std::string &text) {
    size_t start = 0;
    while (start < text.size()) {
        size_t dot = text.find('.', start);
        if (dot == std::string::npos) dot = text.size();
        b->push_back(static_cast<uint8_t>(dot - start));
        b->insert(b->end(), text.begin() + static_cast<int>(start), text.begin() + static_cast<int>(dot));
        start = dot + 1;
    }
    b->push_back(0);
}

Bytes header(uint16_t flags, uint8_t questions, uint8_t answers) {
    return {0, 0, static_cast<uint8_t>(flags >> 8), static_cast<uint8_t>(flags), 0, questions, 0, answers, 0, 0, 0, 0};
}

Bytes question(const std::string &what) {
    Bytes b = header(0, 1, 0);
    name(&b, what);
    b.insert(b.end(), {0, 12, 0, 1});
    return b;
}

// What serve_mdns sends: an answer that names the service.
Bytes announcement() {
    Bytes b = header(0x8400, 0, 1);
    name(&b, SERVICE);
    b.insert(b.end(), {0, 12, 0, 1, 0, 0, 0x11, 0x94, 0, 0});
    return b;
}

bool asks(const Bytes &b) { return mdns::asks_for(b.data(), b.size(), SERVICE); }

}  // namespace

int main() {
    CHECK(asks(question(SERVICE)));
    CHECK(asks(question("_Spotify-Connect._TCP.local")));
    CHECK(asks(question(std::string("Spotivita.") + SERVICE)));
    CHECK(!asks(announcement()));
    CHECK(!asks(question("_airplay._tcp.local")));

    // A question that carries the answers its sender already knows, ours among
    // them, asks for something else.
    Bytes other = header(0, 1, 1);
    name(&other, "_googlecast._tcp.local");
    other.insert(other.end(), {0, 12, 0, 1});
    name(&other, SERVICE);
    CHECK(!asks(other));

    // Two questions, the second one through a compression pointer.
    Bytes two = header(0, 2, 0);
    name(&two, "_airplay._tcp.local");
    two.insert(two.end(), {0, 12, 0, 1, 16});
    const std::string label = "_spotify-connect";
    two.insert(two.end(), label.begin(), label.end());
    two.insert(two.end(), {0xC0, 12 + 9, 0, 12, 0, 1});   // to "_tcp.local"
    CHECK(asks(two));

    // Broken packets: every length of a good one, and a name that points at itself.
    const Bytes good = question(SERVICE);
    for (size_t n = 0; n < good.size(); n++) {
        const Bytes cut(good.begin(), good.begin() + static_cast<int>(n));
        CHECK(!mdns::asks_for(cut.data(), cut.size(), SERVICE));
    }
    Bytes loop = header(0, 1, 0);
    loop.insert(loop.end(), {0xC0, 12, 0, 12, 0, 1});
    CHECK(!asks(loop));

    // A minute of phones asking all the time: at most one packet a second.
    mdns::Pace pace;
    int sent = 0;
    for (uint64_t now = 5000000; now < 65000000; now += 10000) {
        if (pace.announce(now)) sent++;
        if (pace.answer(now)) sent++;
    }
    CHECK(sent > 50 && sent <= 75);

    // Nobody asks: a packet every five seconds, and the thread sleeps between.
    mdns::Pace quiet;
    sent = 0;
    uint64_t now = 0;
    while (now < 60000000) {
        if (quiet.announce(now)) sent++;
        CHECK(quiet.wait(now) > 0);
        now += quiet.wait(now);
    }
    CHECK(sent >= 12 && sent <= 15);
    return check_report("mdns", 9);
}
