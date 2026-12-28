#include "DealerHosts.h"

#include "check.h"

namespace {

void eachTryTakesTheNextServer() {
    DealerHosts hosts;
    CHECK(hosts.empty());
    CHECK_EQ(hosts.next(), "dealer.spotify.com");   // nobody told
    hosts.learn(R"({"dealer":["a-dealer.spotify.com:443","b-dealer.spotify.com:443"]})");
    CHECK_EQ(hosts.next(), "a-dealer.spotify.com:443");
    CHECK_EQ(hosts.next(), "b-dealer.spotify.com:443");
    CHECK(hosts.empty());
    CHECK_EQ(hosts.next(), "dealer.spotify.com");
}

void aServerThatHeldIsTheFirstOneAgain() {
    DealerHosts hosts;
    hosts.learn(R"({"dealer":["a.spotify.com:443","b.spotify.com:443"]})");
    const std::string first = hosts.next();
    hosts.held(first);
    CHECK_EQ(hosts.next(), first);
    CHECK_EQ(hosts.next(), "b.spotify.com:443");
}

void onlyServersOfSpotifyAreTaken() {
    DealerHosts hosts;
    for (const char *answer : {"", "no", "[]", "{}", R"({"dealer":"a.spotify.com"})", R"({"dealer":[1,null,""]})",
                               R"({"dealer":["spotify.com.evil.net:443","evil.net/.spotify.com","a@b.spotify.com",".spotify.com"]})",
                               R"({"dealer":["a.spotify.com:80","a.spotify.com:443/x","a.spotify.com:443@evil.net"]})"}) {
        hosts.learn(answer);
        CHECK(hosts.empty());
    }
}

}  // namespace

int main() {
    eachTryTakesTheNextServer();
    aServerThatHeldIsTheFirstOneAgain();
    onlyServersOfSpotifyAreTaken();
    return check_report("dealer hosts", 3);
}
