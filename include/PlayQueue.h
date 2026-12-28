#pragma once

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
