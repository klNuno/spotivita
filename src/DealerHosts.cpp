#include "DealerHosts.h"

#include <cJSON.h>
#include <algorithm>
#include <cctype>
#include <string>

namespace {

bool ofSpotify(const std::string &host) {
    static const std::string domain = ".spotify.com";
    const std::string name = host.substr(0, host.find(':'));
    const std::string port = host.substr(name.size());
    return name.size() > domain.size() && name.compare(name.size() - domain.size(), domain.size(), domain) == 0 &&
           std::all_of(name.begin(), name.end(), [](unsigned char c) { return isalnum(c) || c == '-' || c == '.'; }) &&
           (port.empty() || port == ":443");
}

}  // namespace

void DealerHosts::learn(const std::string &json) {
    cJSON *root = cJSON_Parse(json.c_str());
    cJSON *host = nullptr;
    cJSON_ArrayForEach(host, cJSON_GetObjectItemCaseSensitive(root, "dealer")) {
        if (cJSON_IsString(host) && ofSpotify(host->valuestring)) hosts_.push_back(host->valuestring);
    }
    cJSON_Delete(root);
}

std::string DealerHosts::next() {
    if (hosts_.empty()) return "dealer.spotify.com";
    const std::string host = hosts_.front();
    hosts_.pop_front();
    return host;
}
