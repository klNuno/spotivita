#pragma once

#include <string>

// The version of this app, and the one its page on GitHub gives.
namespace Release {

constexpr char PAGE[] = "github.com/klNuno/spotivita";
// It redirects to the page of the last release: no API, no token.
constexpr char LATEST[] = "https://github.com/klNuno/spotivita/releases/latest";

// "00.21", as param.sfo writes it, is 0.2.1.
std::string named(const std::string &appVer);
// The version a page of releases is about, without its v. Empty for another page.
std::string versionOf(const std::string &url);
bool newer(const std::string &version, const std::string &than);

}  // namespace Release
