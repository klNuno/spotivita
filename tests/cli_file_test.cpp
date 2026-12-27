// CliFile on a card whose rename refuses to replace a file, as on the Vita.
#include <stdlib.h>
#include <unistd.h>

#include <cerrno>
#include <filesystem>  // NOLINT
#include <fstream>
#include <string>
#include <thread>  // NOLINT

#include "../include/CliFile.h"
#include "check.h"

extern "C" int __real_rename(const char *from, const char *to);
extern "C" int __wrap_rename(const char *from, const char *to) {
    if (access(to, F_OK) == 0) {
        errno = EEXIST;
        return -1;
    }
    return __real_rename(from, to);
}

namespace {

std::string dir, path;

std::string read() {
    std::string bytes;
    return CliFile().readFile(path, bytes) ? bytes : "(none)";
}

void put(const std::string &file, const std::string &bytes) { std::ofstream(file, std::ios::binary) << bytes; }

int files() {
    int n = 0;
    for (const auto &entry : std::filesystem::directory_iterator(dir)) n += entry.is_regular_file();
    return n;
}

}  // namespace

int main() {
    char made[] = "/tmp/cli_file_XXXXXX";
    dir = mkdtemp(made);
    path = dir + "/authBlob.json";

    CHECK_EQ(read(), "(none)");
    CHECK(CliFile().writeFile(path, "one"));
    CHECK(CliFile().writeFile(path, "two"));
    CHECK_EQ(read(), "two");
    CHECK_EQ(files(), 1);

    // Cut between the two renames: the version before is still there.
    CHECK_EQ(__real_rename(path.c_str(), (path + ".old").c_str()), 0);
    CHECK_EQ(read(), "two");
    CHECK_EQ(files(), 1);

    // Cut just before the end: what stayed behind blocks nothing.
    put(path + ".old", "one");
    CHECK(CliFile().writeFile(path, "three"));
    CHECK(CliFile().writeFile(path, "four"));
    CHECK_EQ(read(), "four");
    CHECK_EQ(files(), 1);

    // Saved from two threads while a third one reads: always a whole version.
    std::string a(50000, 'a'), b(60000, 'b');
    CHECK(CliFile().writeFile(path, a));
    auto save = [&](const std::string &bytes) {
        for (int i = 0; i < 100; i++) CHECK(CliFile().writeFile(path, bytes));
    };
    std::thread first(save, a), second(save, b);
    for (int i = 0; i < 200; i++) {
        const std::string seen = read();
        CHECK(seen == a || seen == b);
    }
    first.join();
    second.join();
    CHECK_EQ(files(), 1);

    std::filesystem::remove_all(dir);
    return check_report("cli_file", 4);
}
