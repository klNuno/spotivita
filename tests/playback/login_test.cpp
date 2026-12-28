// The login: which access point is asked, what a refusal means, and answers
// whose sizes lie.
#include <netdb.h>
#include <netinet/in.h>

#include <memory>
#include <string>
#include <vector>

#include "../check.h"
#include "ApResolve.h"
#include "ConfigJSON.h"
#include "MercuryManagerSupport.h"
#include "MercuryResponse.h"
#include "NetConnect.h"

std::shared_ptr<ConfigJSON> configMan = std::make_shared<ConfigJSON>();
std::string spotivita_ap_override() { return ""; }
void spotivita_ap_tried();
void spotivita_ap_accepted();

extern "C" struct hostent *__wrap_gethostbyname(const char *) {
    static in_addr address = {};
    static char *list[] = {reinterpret_cast<char *>(&address), nullptr};
    static struct hostent host = {nullptr, nullptr, AF_INET, sizeof(address), list};
    return &host;
}

namespace {

using Bytes = std::vector<uint8_t>;

void eachFailedLoginTakesTheNextAccessPoint() {
    Lookup::answer = "HTTP/1.1 200 OK\r\n\r\n{\"accesspoint\":[\"a:4070\",\"b:443\",\"c:80\"]}";
    ApResolve resolver;
    auto next = [&]() {
        const std::string name = resolver.fetchFirstApAddress();
        spotivita_ap_tried();
        return name;
    };
    CHECK_EQ(next(), "a:4070");
    // Reached or not, it did not take the login.
    CHECK_EQ(next(), "b:443");
    CHECK_EQ(next(), "c:80");
    CHECK_EQ(next(), "a:4070");
    CHECK_EQ(next(), "b:443");
    spotivita_ap_accepted();
    CHECK_EQ(next(), "a:4070");
}

void onlySomeRefusalsAreAboutTheCredentials() {
    using spotivita::refusalMayPass;
    CHECK(!refusalMayPass(0xAD, {0x50, 12}));   // bad credentials
    CHECK(!refusalMayPass(0xAD, {0x50, 11}));   // not a Premium account
    CHECK(refusalMayPass(0xAD, {0x50, 2, 0xA0, 1, 5}));   // another access point, in 5 s
    CHECK(refusalMayPass(0xAD, {0x50, 13}));    // it could not check them
    CHECK(refusalMayPass(0x04, {1, 2, 3}));     // not an answer to the login
    CHECK(!refusalMayPass(0xAD, {}));
    CHECK(!refusalMayPass(0xAD, {0x50}));
    CHECK(!refusalMayPass(0xAD, {0x0A, 2}));
}

void anAnswerWhoseSizesLieIsDamaged() {
    // Sequence 7, one part besides the header of 2 bytes.
    const Bytes good = {0, 8, 0, 0, 0, 0, 0, 0, 0, 7, 1, 0, 2, 0, 2, 0xAA, 0xBB, 0, 3, 1, 2, 3};
    auto parts = [](Bytes data) {
        MercuryResponse answer(data);
        CHECK(data.size() < 10 || answer.sequenceId == 7);
        return answer.parts;
    };
    CHECK(parts(good) == mercuryParts({{1, 2, 3}}));
    CHECK(Wire::header == Bytes({0xAA, 0xBB}));

    // Cut anywhere, or with a size too large: nothing past the end is read.
    for (size_t length = 0; length < good.size(); length++) CHECK(parts(Bytes(good.begin(), good.begin() + length)).empty());
    Bytes header = good, part = good;
    header[13] = 0xFF;
    CHECK(parts(header).empty());
    part[17] = 0xFF;
    CHECK(parts(part).empty());
}

}  // namespace

int main() {
    eachFailedLoginTakesTheNextAccessPoint();
    onlySomeRefusalsAreAboutTheCredentials();
    anAnswerWhoseSizesLieIsDamaged();
    return check_report("login", 3);
}
