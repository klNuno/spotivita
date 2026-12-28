#pragma once
#include <cstdint>
#include <vector>

struct Header {
    int32_t status_code = 0;
};

struct MercuryResponse {
    Header mercuryHeader;
    std::vector<std::vector<uint8_t>> parts;
};
