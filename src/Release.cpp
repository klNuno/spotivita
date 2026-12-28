#include "Release.h"

#include <algorithm>
#include <cctype>
#include <string>

namespace Release {

std::string named(const std::string &appVer) {
    const size_t dot = appVer.find('.');
    if (dot == std::string::npos || appVer.size() != dot + 3) return appVer;
    std::string major = appVer.substr(0, dot);
    major.erase(0, std::min(major.find_first_not_of('0'), major.size() - 1));
    return major + "." + appVer[dot + 1] + "." + appVer[dot + 2];
}

std::string versionOf(const std::string &url) {
    static const std::string tag = "/releases/tag/";
    const size_t at = url.find(tag);
    if (at == std::string::npos) return "";
    std::string version = url.substr(at + tag.size());
    if (!version.empty() && version[0] == 'v') version.erase(0, 1);
    const bool sound = std::all_of(version.begin(), version.end(), [](unsigned char c) {
        return isalnum(c) || c == '.' || c == '-';
    });
    return sound && version.size() <= 24 ? version : "";
}

bool newer(const std::string &version, const std::string &than) {
    size_t a = 0, b = 0;
    // The next number, 0 past the end: 0.3 is 0.3.0.
    auto number = [](const std::string &text, size_t *at) {
        int n = 0;
        for (; *at < text.size() && isdigit(static_cast<unsigned char>(text[*at])); ++*at) {
            n = std::min(n, 99999) * 10 + text[*at] - '0';
        }
        if (*at < text.size() && text[*at] == '.') ++*at;
        else *at = text.size();
        return n;
    };
    while (a < version.size() || b < than.size()) {
        const int x = number(version, &a), y = number(than, &b);
        if (x != y) return x > y;
    }
    return false;
}

}  // namespace Release
