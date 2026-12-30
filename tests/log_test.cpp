// The log file: whole while it is small, never past its limit, and the last
// lines are always in it.
#include "Log.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "check.h"

namespace {

std::string file() {
    std::string text;
    FILE *log = std::fopen("ux0:data/cspot/log.txt", "rb");
    char part[4096];
    for (size_t size; log && (size = std::fread(part, 1, sizeof part, log)) > 0;) text.append(part, size);
    if (log) std::fclose(log);
    return text;
}

bool ends_with(const std::string &text, const std::string &end) {
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

}  // namespace

int main() {
    char folder[] = "/tmp/log_test.XXXXXX";
    CHECK(mkdtemp(folder) != nullptr && chdir(folder) == 0);
    mkdir("ux0:data", 0700);
    mkdir("ux0:data/cspot", 0700);

    init_logger();
    print_to_menu("I first %d\n", 1);
    print_to_menu("E second\n");   // an error goes out at once
    CHECK_EQ(file(), "I first 1\nE second\n");

    size_t largest = 0;
    for (int i = 0; i < 200000; i++) {
        print_to_menu("I a phone asks what this is, number %d\n", i);
        if (i % 5000 == 0) largest = std::max(largest, file().size());
    }
    flush_logger();
    const std::string text = file();
    CHECK(std::max(largest, text.size()) <= 4 * 1024 * 1024 && largest > 3 * 1024 * 1024);
    CHECK(ends_with(text, "number 199998\nI a phone asks what this is, number 199999\n"));
    CHECK_EQ(log_tail(14), "number 199999\n");

    std::remove("ux0:data/cspot/log.txt");
    rmdir("ux0:data/cspot");
    rmdir("ux0:data");
    CHECK(chdir("/") == 0 && rmdir(folder) == 0);
    return check_report("log_test", 2);
}
