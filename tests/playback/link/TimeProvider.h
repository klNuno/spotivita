#pragma once
#include <cstdint>
#include <vector>

struct TimeProvider {
    void syncWithPingPacket(const std::vector<uint8_t> &) {}
};
