#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

// Where the song `uri` is in `list`: a list can hold it twice, so the place the
// closest to `near`, and the next one before the last one. list.size() when it
// is not there.
inline size_t closest(const std::vector<std::string> &list, const std::string &uri, size_t near) {
    size_t best = list.size();
    auto away = [near](size_t i) { return i > near ? i - near : near - i; };
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i] == uri && (best == list.size() || away(i) <= away(best))) best = i;
    }
    return best;
}

// Puts `uri` after the song `before`, at the end when it is not there.
inline void insertAfter(std::vector<std::string> *list, const std::string &before, const std::string &uri) {
    size_t at = 0;
    while (at < list->size() && (*list)[at++] != before) {}
    list->insert(list->begin() + static_cast<std::ptrdiff_t>(at), uri);
}

// The song at `from` goes to `to`, the others close ranks.
inline void moveSong(std::vector<std::string> *list, size_t from, size_t to) {
    const auto at = [list](size_t i) { return list->begin() + static_cast<std::ptrdiff_t>(i); };
    if (from < to) std::rotate(at(from), at(from + 1), at(to + 1));
    else std::rotate(at(to), at(from), at(from + 1));
}

// Which song that shows at `place` while the one of `from` is on its way to `to`.
inline int songAt(int place, int from, int to) {
    if (place == to) return from;
    if (from < to && place >= from && place < to) return place + 1;
    if (from > to && place > to && place <= from) return place - 1;
    return place;
}
