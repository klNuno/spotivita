// Test double for support/Crypto.h: the same calls and sizes, none of the secrecy.
// Base64 is hexadecimal here, and AES in blocks changes nothing.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct Crypto {
    using Bytes = std::vector<uint8_t>;

    static Bytes digest(const Bytes &data) {
        uint32_t x = 2166136261u;
        for (uint8_t b : data) x = (x ^ b) * 16777619u;
        Bytes out(20);
        for (auto &b : out) b = static_cast<uint8_t>((x = x * 1664525u + 1013904223u) >> 24);
        return out;
    }
    static void join(Bytes *to, const Bytes &more) { to->insert(to->end(), more.begin(), more.end()); }

    void sha1Init() { text_.clear(); }
    void sha1Update(const Bytes &data) { join(&text_, data); }
    Bytes sha1FinalBytes() { return digest(text_); }
    Bytes sha1HMAC(const Bytes &key, const Bytes &message) {
        Bytes all = key;
        join(&all, message);
        return digest(all);
    }
    Bytes pbkdf2HmacSha1(const Bytes &password, const Bytes &salt, int, int) { return sha1HMAC(password, salt); }
    void aesCTRXcrypt(const Bytes &key, Bytes &iv, uint8_t *data, size_t bytes) {
        for (size_t i = 0; i < bytes; i++) data[i] ^= key[i % key.size()] ^ iv[i % iv.size()];
    }
    void aesECBdecrypt(const Bytes &, Bytes &) {}

    Bytes base64Decode(const std::string &text) {
        Bytes out;
        for (size_t i = 0; i + 1 < text.size(); i += 2) {
            const std::string pair = text.substr(i, 2);
            if (pair.find_first_not_of("0123456789abcdef") != std::string::npos) return {};
            out.push_back(static_cast<uint8_t>(std::stoi(pair, nullptr, 16)));
        }
        return out;
    }
    std::string base64Encode(const Bytes &data) {
        std::string out;
        for (uint8_t b : data) {
            out += "0123456789abcdef"[b >> 4];
            out += "0123456789abcdef"[b & 15];
        }
        return out;
    }

    Bytes publicKey{1, 2, 3};
    void dhInit() {}
    Bytes dhCalculateShared(const Bytes &remote) { return digest(remote); }

 private:
    Bytes text_;
};
