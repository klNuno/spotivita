// What the protocol needs of Mbed TLS.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <mbedtls/aes.h>
#include <mbedtls/md.h>

class Crypto {
    using Bytes = std::vector<uint8_t>;
    mbedtls_md_context_t sha1;
    mbedtls_aes_context aes;
    // The key that `aes` is ready to encrypt with. Empty: none.
    Bytes ready;

public:
    Crypto();
    ~Crypto();
    Crypto(const Crypto &) = delete;
    Crypto &operator=(const Crypto &) = delete;

    Bytes base64Decode(const std::string &text);
    std::string base64Encode(const Bytes &bytes);

    void sha1Init();
    void sha1Update(const Bytes &bytes);
    void sha1Update(const std::string &text);
    Bytes sha1FinalBytes();
    Bytes sha1HMAC(const Bytes &key, const Bytes &message);
    Bytes pbkdf2HmacSha1(const Bytes &password, const Bytes &salt, int rounds, int size);

    // Both work in place, and `iv` moves on past every block begun.
    void aesCTRXcrypt(const Bytes &key, Bytes &iv, uint8_t *data, size_t size);
    void aesECBdecrypt(const Bytes &key, Bytes &data);

    // Diffie-Hellman: dhInit() draws our half, publicKey is what the other side gets.
    static constexpr size_t DhSize = 96;
    static const uint8_t DhPrime[DhSize];
    Bytes publicKey;
    void dhInit();
    Bytes dhCalculateShared(const Bytes &theirs);

    Bytes generateVectorWithRandomData(size_t size);

private:
    Bytes secret;
};
