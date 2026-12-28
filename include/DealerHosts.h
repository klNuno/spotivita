#pragma once

#include <deque>
#include <string>

// The servers that tell what the account plays, in the order Spotify gives them.
// One that is tried leaves the list, and comes back if its connection held: a
// server that is down costs one try, not all of them.
class DealerHosts {
 public:
    bool empty() const { return hosts_.empty(); }
    // `json`: the answer of apresolve.spotify.com/?type=dealer. The access token
    // goes to these servers: only names of Spotify are taken.
    void learn(const std::string &json);
    // The one to try now, the usual name when the list is empty.
    std::string next();
    void held(const std::string &host) { hosts_.push_front(host); }

 private:
    std::deque<std::string> hosts_;
};
