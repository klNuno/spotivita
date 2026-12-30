#include "HttpServer.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <strings.h>
#include <unistd.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <exception>
#include "Logger.h"

namespace {

using Clock = std::chrono::steady_clock;

constexpr size_t MAX_HEAD = 8 * 1024, MAX_BODY = 64 * 1024;
// One silent phone must not keep the others out: for one read, and for all of them.
constexpr int READ_LIMIT_S = 3;
constexpr std::chrono::seconds REQUEST_LIMIT{10};

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// "a%2Bb+c" is "a+b c". A percent sign that starts no byte stays as it is.
std::string percent_decoded(const std::string &text) {
    std::string out;
    for (size_t i = 0; i < text.size(); i++) {
        const int high = text[i] == '%' && i + 2 < text.size() ? hex_digit(text[i + 1]) : -1;
        const int low = high < 0 ? -1 : hex_digit(text[i + 2]);
        if (low >= 0) {
            out += static_cast<char>(high * 16 + low);
            i += 2;
        } else {
            out += text[i] == '+' ? ' ' : text[i];
        }
    }
    return out;
}

// "name=value&name=value"
void read_fields(const std::string &text, std::map<std::string, std::string> *fields) {
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('&', at), text.size());
        const std::string field = text.substr(at, end - at);
        const size_t equal = std::min(field.find('='), field.size());
        if (equal > 0) {
            (*fields)[percent_decoded(field.substr(0, equal))] =
                equal < field.size() ? percent_decoded(field.substr(equal + 1)) : "";
        }
        at = end + 1;
    }
}

// How long the body is: nothing said is 0, and what makes no sense is false.
bool body_size(const std::string &head, size_t *size) {
    static const char NAME[] = "content-length:";
    *size = 0;
    for (size_t at = head.find("\r\n"); at < head.size(); at = head.find("\r\n", at)) {
        at += 2;
        if (strncasecmp(head.c_str() + at, NAME, sizeof NAME - 1) != 0) continue;
        const char *digit = head.c_str() + at + sizeof NAME - 1;
        while (*digit == ' ' || *digit == '\t') digit++;
        if (*digit < '0' || *digit > '9') return false;
        for (; *digit >= '0' && *digit <= '9'; digit++) {
            *size = *size * 10 + static_cast<size_t>(*digit - '0');
            if (*size > MAX_BODY) return false;
        }
        return *digit == '\r' || *digit == ' ' || *digit == '\0';
    }
    return true;
}

bool read_request(int socket, HttpRequest *request) {
    const auto end = Clock::now() + REQUEST_LIMIT;
    std::string text;
    auto more = [&] {
        char part[1024];
        const ssize_t size = recv(socket, part, sizeof part, 0);
        if (size <= 0 || Clock::now() > end) return false;
        text.append(part, static_cast<size_t>(size));
        return true;
    };

    size_t head;
    while ((head = text.find("\r\n\r\n")) == std::string::npos) {
        if (text.size() > MAX_HEAD || !more()) return false;
    }
    size_t body;
    if (!body_size(text.substr(0, head), &body)) return false;
    while (text.size() < head + 4 + body) {
        if (!more()) return false;
    }

    // "POST /path?name=value HTTP/1.1"
    const std::string line = text.substr(0, text.find("\r\n"));
    const size_t method = line.find(' ');
    const size_t target = method == std::string::npos ? method : line.find(' ', method + 1);
    if (target == std::string::npos) return false;
    request->method = line.substr(0, method);
    const std::string address = line.substr(method + 1, target - method - 1);
    const size_t query = std::min(address.find('?'), address.size());
    request->path = address.substr(0, query);
    if (query < address.size()) read_fields(address.substr(query + 1), &request->fields);
    read_fields(text.substr(head + 4, body), &request->fields);
    return true;
}

void send_all(int socket, const std::string &text) {
    size_t sent = 0;
    while (sent < text.size()) {
        const ssize_t size = send(socket, text.data() + sent, text.size() - sent, 0);
        if (size <= 0) return;
        sent += static_cast<size_t>(size);
    }
}

int open_listener(uint32_t address, uint16_t port) {
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0) return -1;
    const int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    sockaddr_in here{};
    here.sin_family = AF_INET;
    here.sin_port = htons(port);
    here.sin_addr.s_addr = htonl(address);
    if (bind(listener, reinterpret_cast<sockaddr *>(&here), sizeof here) == 0 && listen(listener, 5) == 0) return listener;
    close(listener);
    return -1;
}

}  // namespace

void serve_http(int socket, const HttpAnswer &answer) {
    timeval limit{};
    limit.tv_sec = READ_LIMIT_S;
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);

    HttpRequest request;
    if (!read_request(socket, &request)) return;
    const std::string body = answer(request);
    std::string reply = body.empty() ? "HTTP/1.1 404 Not Found\r\n" : "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n";
    reply += "Content-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    send_all(socket, reply);
}

void run_http_server(uint32_t address, uint16_t port, const HttpAnswer &answer) {
    bool heard = true;
    while (true) {
        const int listener = open_listener(address, port);
        if (listener < 0 && heard) CSPOT_LOG(error, "cannot listen on port %d", port);   // once, not each second
        heard = listener >= 0;
        // Not with select(): on the Vita it never says that a phone is there.
        while (listener >= 0) {
            // Vita3K writes in both without a look at them.
            sockaddr_in from{};
            socklen_t size = sizeof from;
            const int phone = accept(listener, reinterpret_cast<sockaddr *>(&from), &size);
            if (phone < 0) break;
            try {
                serve_http(phone, answer);
            } catch (const std::exception &e) {   // no memory left, say: this phone goes, the app stays
                CSPOT_LOG(error, "a phone got no answer: %s", e.what());
            }
            close(phone);
        }
        // The network went, with this socket: another one, once it is back.
        if (listener >= 0) close(listener);
        usleep(1000 * 1000);
    }
}
