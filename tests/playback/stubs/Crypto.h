// Test double for support/Crypto.h: a keystream that depends on the key, the
// block counter and the byte index, like AES-CTR, without mbed TLS.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

struct Crypto {
    static uint8_t keystream(const std::vector<uint8_t> &key, uint32_t counter, size_t index) {
        uint32_t x = counter * 2654435761u + static_cast<uint32_t>(index) * 40503u + key[index % key.size()];
        x ^= x >> 13;
        return static_cast<uint8_t>(x ^ (x >> 7));
    }

    void aesCTRXcrypt(const std::vector<uint8_t> &key, std::vector<uint8_t> &iv, uint8_t *buffer, size_t bytes) {
        const size_t n = iv.size();
        uint32_t counter = (static_cast<uint32_t>(iv[n - 4]) << 24) | (iv[n - 3] << 16) | (iv[n - 2] << 8) | iv[n - 1];
        for (size_t i = 0; i < bytes; i++) {
            buffer[i] ^= keystream(key, counter + static_cast<uint32_t>(i / 16), i % 16);
        }
    }
};
