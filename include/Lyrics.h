#pragma once

#include <string>
#include <vector>

struct Lyrics {
    struct Line {
        int startMs;
        std::string text;
    };
    bool timed = false;
    std::vector<Line> lines;
    int active(int positionMs) const;
    static Lyrics parse(const std::string &body);
};
