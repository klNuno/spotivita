// The small web server that a phone talks to when it signs the console in.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>

struct HttpRequest {
    std::string method, path;
    // Those of the address, then those of the form in the body.
    std::map<std::string, std::string> fields;
};
// The answer, in JSON. Empty: there is no such page.
using HttpAnswer = std::function<std::string(HttpRequest &)>;

// Reads one request and answers it. What makes no sense gets no answer.
void serve_http(int socket, const HttpAnswer &answer);

// Serves that address (INADDR_ANY, INADDR_LOOPBACK) for good, one request at a time.
void run_http_server(uint32_t address, uint16_t port, const HttpAnswer &answer);
