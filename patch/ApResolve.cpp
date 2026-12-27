#include "ApResolve.h"
#include <memory>
#include <vector>
#include <string>
#include <iostream>
#include <ctype.h>
#include <cstring>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <unistd.h>
#include <sstream>
#include <fstream>
#include "Logger.h"
#include "NetConnect.h"
#include <cJSON.h>
#include <ConfigJSON.h>
#include <random>
#include <atomic>
#include <chrono>
#include <errno.h>

#define CONNECT_MS 5000
#define READ_TIMEOUT_S 5
#define MAX_ANSWER_BYTES 16384
// An access point that served this long is asked again first.
#define AP_REUSE_S 30

// Connections that failed in a row (PlainConnection.cpp counts them): each one
// moves on to the next access point of the list. The list repeats the hosts on
// ports 4070, 443 and 80, so a network that blocks the first still connects.
static std::atomic<unsigned> failedConnections{0};
void spotivita_ap_result(bool connected)
{
    if (connected) failedConnections = 0;
    else failedConnections++;
}

ApResolve::ApResolve() {}

std::string ApResolve::getApList()
{
    // hostname lookup
    struct hostent *host = gethostbyname("apresolve.spotify.com");
    struct sockaddr_in client;

    if ((host == NULL) || (host->h_addr == NULL))
    {
        CSPOT_LOG(error, "apresolve: DNS lookup error");
        throw std::runtime_error("Resolve failed");
    }

    // Prepare socket
    bzero(&client, sizeof(client));
    client.sin_family = AF_INET;
    client.sin_port = htons(80);
    memcpy(&client.sin_addr, host->h_addr, host->h_length);

    // Connect to spotify's server
    const int sockFd = spotivita::connectWithin((struct sockaddr *)&client, sizeof(client), CONNECT_MS, READ_TIMEOUT_S);
    if (sockFd < 0)
    {
        CSPOT_LOG(error, "Could not connect to apresolve (errno %d)", errno);
        throw std::runtime_error("Resolve failed");
    }

    // Prepare HTTP get header. Ask explicitly for the access point list so we
    // get the modern {"accesspoint":[...]} shape as well as the legacy one.
    std::stringstream ss;
    ss << "GET /?type=accesspoint HTTP/1.1\r\n"
       << "Host: apresolve.spotify.com\r\n"
       << "Accept: application/json\r\n"
       << "Connection: close\r\n"
       << "\r\n\r\n";

    std::string request = ss.str();

    // Send the request
    if (send(sockFd, request.c_str(), request.length(), 0) != (int)request.length())
    {
        close(sockFd);
        CSPOT_LOG(error, "apresolve: can't send request");
        throw std::runtime_error("Resolve failed");
    }

    // The server closes after its answer.
    std::string answer;
    char block[512];
    ssize_t got;
    while (answer.size() < MAX_ANSWER_BYTES && (got = recv(sockFd, block, sizeof(block), 0)) > 0)
    {
        answer.append(block, static_cast<size_t>(got));
    }
    close(sockFd);

    // The JSON follows the HTTP header.
    const size_t json = answer.find('{');
    return json == std::string::npos ? std::string() : answer.substr(json);
}

// Fallback AP used when apresolve is unreachable. On Vita gethostbyname for
// apresolve.spotify.com can fail right after a reconnect tears the socket down;
// throwing there aborts the whole reconnect. This known-good AP lets the session
// (re)connect directly instead of giving up.
#define AP_FALLBACK "ap-gew1.spotify.com:4070"

// main.cpp: in devkit builds, the AP named in ux0:data/cspot/ap_override, read
// on every connection (a name that does not resolve plays a network loss).
std::string spotivita_ap_override();

std::string ApResolve::fetchFirstApAddress()
{
    std::string forced = spotivita_ap_override();
    if (!forced.empty())
    {
        return forced;
    }
    if (configMan->apOverride != "")
    {
        return configMan->apOverride;
    }

    // After a lost link, the same access point without a lookup and an HTTP
    // request first: on a weak Wi-Fi they took longer than the login. Not twice
    // within seconds: it may be the one that does not answer.
    static std::string last;
    static std::chrono::steady_clock::time_point lastAt;
    const auto now = std::chrono::steady_clock::now();
    const bool reuse = !last.empty() && failedConnections == 0 && now - lastAt > std::chrono::seconds(AP_REUSE_S);
    lastAt = now;
    if (reuse) return last;

    try
    {
        // Fetch json body
        auto jsonData = getApList();

        auto root = cJSON_Parse(jsonData.c_str());
        if (root == NULL)
        {
            throw std::runtime_error("invalid JSON response");
        }

        // Spotify renamed the key from "ap_list" to "accesspoint"; accept both.
        auto apList = cJSON_GetObjectItemCaseSensitive(root, "ap_list");
        if (!cJSON_IsArray(apList))
        {
            apList = cJSON_GetObjectItemCaseSensitive(root, "accesspoint");
        }

        if (!cJSON_IsArray(apList) || cJSON_GetArraySize(apList) == 0)
        {
            cJSON_Delete(root);
            throw std::runtime_error("no access point in response");
        }

        auto firstAp = cJSON_GetArrayItem(apList, failedConnections % cJSON_GetArraySize(apList));
        if (!cJSON_IsString(firstAp) || firstAp->valuestring == NULL)
        {
            cJSON_Delete(root);
            throw std::runtime_error("malformed access point entry");
        }
        auto data = std::string(firstAp->valuestring);
        cJSON_Delete(root);
        last = data;
        return data;
    }
    catch (const std::exception &e)
    {
        CSPOT_LOG(error, "apresolve failed (%s), using %s", e.what(), AP_FALLBACK);
        return AP_FALLBACK;
    }
}
