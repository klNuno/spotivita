// Stand-in for nanopb: the answers travel as structs that the test owns.
#pragma once
#include <vector>

#include "protobuf/metadata.pb.h"

struct Wire {
    static inline Track track = {};   // what the next pbDecode finds
};

template <typename Message>
void pb_release(const void *, Message *message) { *message = {}; }
inline void pbDecode(Track &track, const void *, const std::vector<uint8_t> &) { track = Wire::track; }
inline void pbDecode(Episode &, const void *, const std::vector<uint8_t> &) {}
