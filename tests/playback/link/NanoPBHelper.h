// Stand-in for nanopb: link_test.cpp looks at the requests, not at their bytes.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

inline void pbPutString(const std::string &from, std::string &to) { to = from; }
inline std::vector<uint8_t> pbEncode(const void *, const void *) { return {}; }
