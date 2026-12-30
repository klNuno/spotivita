// The server that a phone signs the console in with: what it reads, what it
// answers, and what it leaves without an answer.
#include "HttpServer.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "check.h"

namespace {

HttpRequest seen;
std::string page(HttpRequest &request) {
    seen = request;
    if (request.path == "/full") throw std::bad_alloc();
    return request.path == "/spotify_info" ? "{\"status\":101}" : "";
}

std::string read_all(int socket) {
    std::string reply;
    char part[512];
    for (ssize_t size; (size = recv(socket, part, sizeof part, 0)) > 0;) reply.append(part, static_cast<size_t>(size));
    return reply;
}

// What the server answers to these packets, sent one after the other.
std::string ask(const std::vector<std::string> &packets, bool hangUp = true) {
    int ends[2];
    CHECK_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, ends), 0);
    seen = {};
    std::thread server([&] {
        serve_http(ends[1], page);
        close(ends[1]);
    });
    for (const auto &packet : packets) {
        if (send(ends[0], packet.data(), packet.size(), MSG_NOSIGNAL) < 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (hangUp) shutdown(ends[0], SHUT_WR);
    const std::string reply = read_all(ends[0]);
    server.join();
    close(ends[0]);
    return reply;
}

const std::string OK = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 14\r\n"
                       "Connection: close\r\n\r\n{\"status\":101}";

void questions() {
    CHECK_EQ(ask({"GET /spotify_info?action=getInfo&version=2.7.1 HTTP/1.1\r\nHost: vita\r\n\r\n"}, false), OK);
    CHECK(seen.method == "GET" && seen.path == "/spotify_info" && seen.fields.size() == 2);
    CHECK_EQ(seen.fields["action"], "getInfo");
    CHECK_EQ(ask({"GET /spotify_info HTTP/1.0\r\n\r\n"}, false), OK);
    CHECK(seen.fields.empty());
    CHECK_EQ(ask({"GET / HTTP/1.1\r\n\r\n"}), "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
}

void forms() {
    const std::string form = "action=addUser&userName=a%2Bb%C3%A9+c&blob=x%2f%3D%3d&empty=&alone&&=none&bad=%4&bad2=%zz";
    const std::string head = "POST /spotify_info?action=other HTTP/1.1\r\nHost: vita\r\ncontent-LENGTH:   " +
                             std::to_string(form.size()) + "\r\nAccept: */*\r\n\r\n";
    auto check = [] {
        CHECK_EQ(seen.fields["action"], "addUser");   // the form's, not the address's
        CHECK_EQ(seen.fields["userName"], "a+b\xC3\xA9 c");
        CHECK_EQ(seen.fields["blob"], "x/==");
        CHECK(seen.fields.count("empty") == 1 && seen.fields["empty"].empty());
        CHECK(seen.fields.count("alone") == 1 && seen.fields.count("") == 0);
        CHECK(seen.fields["bad"] == "%4" && seen.fields["bad2"] == "%zz");
    };
    CHECK_EQ(ask({head + form}, false), OK);
    check();
    // Cut anywhere, as Wi-Fi does.
    CHECK_EQ(ask({head.substr(0, 9), head.substr(9, head.size() - 11), head.substr(head.size() - 2) + form.substr(0, 5),
                  form.substr(5)}, false), OK);
    check();
    // More than it announced: the rest is not of this request.
    CHECK_EQ(ask({"POST /spotify_info HTTP/1.1\r\nContent-Length: 3\r\n\r\na=1&b=2"}), OK);
    CHECK(seen.fields.size() == 1 && seen.fields["a"] == "1");
    // As long as a login gets, and longer.
    const std::string large(20000, 'x');
    CHECK_EQ(ask({"POST /spotify_info HTTP/1.1\r\nContent-Length: 20002\r\n\r\na=" + large}, false), OK);
    CHECK_EQ(seen.fields["a"], large);
}

void nonsense() {
    for (const std::string text :
         {"", "\r\n\r\n", "GET\r\n\r\n", "GET /spotify_info\r\n\r\n", "GET /spotify_info HTTP/1.1\r\n",
          "POST /spotify_info HTTP/1.1\r\nContent-Length: 9\r\n\r\nshort",
          "POST /spotify_info HTTP/1.1\r\nContent-Length: -1\r\n\r\na=1",
          "POST /spotify_info HTTP/1.1\r\nContent-Length: 0x3\r\n\r\na=1",
          "POST /spotify_info HTTP/1.1\r\nContent-Length: 65537\r\n\r\na=1",
          "POST /spotify_info HTTP/1.1\r\nContent-Length: 99999999999999999999999\r\n\r\na=1",
          "POST /spotify_info HTTP/1.1\r\nContent-Length:\r\n\r\na=1"}) {
        CHECK_EQ(ask({text}), "");
        CHECK(seen.path.empty());
    }
    // A head without an end.
    CHECK_EQ(ask({"GET /spotify_info HTTP/1.1\r\n" + std::string(30000, 'x')}, false), "");
}

// It must not keep the others out.
void silence() {
    const auto start = std::chrono::steady_clock::now();
    CHECK_EQ(ask({"GET /spotify"}, false), "");
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(6));
}

int open_link(uint16_t port) {
    const int link = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in there{};
    there.sin_family = AF_INET;
    there.sin_port = htons(port);
    there.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int i = 0; i < 100; i++) {
        if (connect(link, reinterpret_cast<sockaddr *>(&there), sizeof there) == 0) return link;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    close(link);
    return -1;
}

void whole_server() {
    // A free port, given back at once.
    const int probe = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in here{};
    here.sin_family = AF_INET;
    here.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof here;
    CHECK_EQ(bind(probe, reinterpret_cast<sockaddr *>(&here), size), 0);
    getsockname(probe, reinterpret_cast<sockaddr *>(&here), &size);
    const uint16_t port = ntohs(here.sin_port);
    close(probe);

    std::thread([port] { run_http_server(INADDR_LOOPBACK, port, page); }).detach();
    // One that hangs up, one that finds no memory left, and the server still answers.
    for (const std::string page : {"", "/full", "/spotify_info", "/spotify_info"}) {
        const int link = open_link(port);
        CHECK(link >= 0);
        if (!page.empty()) {
            const std::string text = "GET " + page + " HTTP/1.1\r\n\r\n";
            CHECK_EQ(send(link, text.data(), text.size(), 0), static_cast<ssize_t>(text.size()));
            CHECK_EQ(read_all(link), page == "/full" ? "" : OK);
        }
        close(link);
    }
}

}  // namespace

int main() {
    questions();
    forms();
    nonsense();
    silence();
    whole_server();
    return check_report("http_server_test", 5);
}
