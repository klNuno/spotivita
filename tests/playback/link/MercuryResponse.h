#pragma once
#include <cstdint>
#include <vector>

#include "protobuf/mercury.pb.h"

typedef std::vector<std::vector<uint8_t>> mercuryParts;

struct MercuryResponse {
    explicit MercuryResponse(std::vector<uint8_t> &) {}
    Header mercuryHeader = {};
    mercuryParts parts;
    uint64_t sequenceId = 0;
};
