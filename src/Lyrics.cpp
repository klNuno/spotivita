#include "Lyrics.h"

#include <cJSON.h>
#include <algorithm>
#include <cstdlib>
#include <limits>
#include <string>

Lyrics Lyrics::parse(const std::string &body) {
    Lyrics result;
    cJSON *root = cJSON_Parse(body.c_str());
    if (!root) return result;
    cJSON *lyrics = cJSON_GetObjectItem(root, "lyrics");
    cJSON *type = cJSON_GetObjectItem(lyrics, "syncType");
    result.timed = cJSON_IsString(type) && std::string(type->valuestring) == "LINE_SYNCED";
    cJSON *rows = cJSON_GetObjectItem(lyrics, "lines");
    cJSON *row = nullptr;
    cJSON_ArrayForEach(row, rows) {
        auto *words = cJSON_GetObjectItem(row, "words");
        if (!cJSON_IsString(words)) continue;
        int ms = 0;
        if (result.timed) {
            auto *start = cJSON_GetObjectItem(row, "startTimeMs");
            if (cJSON_IsString(start)) {
                char *end = nullptr;
                auto value = strtoll(start->valuestring, &end, 10);
                if (end == start->valuestring || *end || value < 0 || value > std::numeric_limits<int>::max())
                    continue;
                ms = static_cast<int>(value);
            } else if (cJSON_IsNumber(start) && start->valueint >= 0) {
                ms = start->valueint;
            } else {
                continue;
            }
        }
        result.lines.push_back({ms, words->valuestring});
    }
    cJSON_Delete(root);
    std::stable_sort(result.lines.begin(), result.lines.end(),
                     [](const Line &a, const Line &b) { return a.startMs < b.startMs; });
    return result;
}

int Lyrics::active(int positionMs) const {
    if (!timed) return -1;
    auto it = std::upper_bound(lines.begin(), lines.end(), positionMs,
                               [](int t, const Line &line) { return t < line.startMs; });
    return static_cast<int>(it - lines.begin()) - 1;
}
