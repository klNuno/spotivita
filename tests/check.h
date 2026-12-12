// Minimal assertions for the host tests in this folder (tests/run.sh).
#pragma once

#include <cstdio>
#include <string>

inline int &check_failures() {
    static int n = 0;
    return n;
}

#define CHECK(cond)                                                         \
    do {                                                                    \
        if (!(cond)) {                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            check_failures()++;                                             \
        }                                                                   \
    } while (0)

#define CHECK_EQ(a, b)                                                                     \
    do {                                                                                   \
        if (!((a) == (b))) {                                                               \
            std::printf("FAIL %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);             \
            check_failures()++;                                                            \
        }                                                                                  \
    } while (0)

inline int check_report(const char *suite, int tests) {
    if (check_failures() == 0) {
        std::printf("%s: %d tests passed\n", suite, tests);
        return 0;
    }
    std::printf("%s: %d failures\n", suite, check_failures());
    return 1;
}
