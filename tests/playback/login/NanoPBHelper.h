// Stand-in for nanopb: only which bytes it is given counts here.
#pragma once
#include <cstdint>
#include <vector>

#include "protobuf/mercury.pb.h"

struct Wire {
    static inline std::vector<uint8_t> header;
};
inline void pb_release(const void *, Header *) {}
inline void pbDecode(Header &, const void *, std::vector<uint8_t> &bytes) { Wire::header = bytes; }
