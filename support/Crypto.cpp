#include "Crypto.h"
#include <algorithm>
#include <mbedtls/base64.h>
#include <mbedtls/bignum.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pkcs5.h>
#include <stdexcept>

using Bytes = std::vector<uint8_t>;
static constexpr size_t Sha1Size = 20;

static const mbedtls_md_info_t *sha1Info() { return mbedtls_md_info_from_type(MBEDTLS_MD_SHA1); }

Crypto::Crypto() {
    mbedtls_md_init(&sha1);
    mbedtls_aes_init(&aes);
}

Crypto::~Crypto() {
    mbedtls_md_free(&sha1);
    mbedtls_aes_free(&aes);
}

Bytes Crypto::base64Decode(const std::string &text) {
    auto from = reinterpret_cast<const unsigned char *>(text.data());
    Bytes bytes(text.size() / 4 * 3 + 3);
    size_t size = 0;
    if (mbedtls_base64_decode(bytes.data(), bytes.size(), &size, from, text.size())) size = 0;
    bytes.resize(size);
    return bytes;
}

std::string Crypto::base64Encode(const Bytes &bytes) {
    // One more than the text: Mbed TLS closes it with a zero.
    std::string text((bytes.size() + 2) / 3 * 4 + 1, '\0');
    size_t size = 0;
    mbedtls_base64_encode(reinterpret_cast<unsigned char *>(&text[0]), text.size(), &size, bytes.data(), bytes.size());
    text.resize(size);
    return text;
}

void Crypto::sha1Init() {
    mbedtls_md_free(&sha1);
    mbedtls_md_init(&sha1);
    mbedtls_md_setup(&sha1, sha1Info(), 0);
    mbedtls_md_starts(&sha1);
}

void Crypto::sha1Update(const Bytes &bytes) { mbedtls_md_update(&sha1, bytes.data(), bytes.size()); }

void Crypto::sha1Update(const std::string &text) {
    mbedtls_md_update(&sha1, reinterpret_cast<const unsigned char *>(text.data()), text.size());
}

Bytes Crypto::sha1FinalBytes() {
    Bytes digest(Sha1Size);
    mbedtls_md_finish(&sha1, digest.data());
    return digest;
}

Bytes Crypto::sha1HMAC(const Bytes &key, const Bytes &message) {
    Bytes digest(Sha1Size);
    mbedtls_md_hmac(sha1Info(), key.data(), key.size(), message.data(), message.size(), digest.data());
    return digest;
}

Bytes Crypto::pbkdf2HmacSha1(const Bytes &password, const Bytes &salt, int rounds, int size) {
    Bytes key(size);
    mbedtls_md_context_t hmac;
    mbedtls_md_init(&hmac);
    mbedtls_md_setup(&hmac, sha1Info(), 1);
    mbedtls_pkcs5_pbkdf2_hmac(&hmac, password.data(), password.size(), salt.data(), salt.size(), rounds, size, key.data());
    mbedtls_md_free(&hmac);
    return key;
}

void Crypto::aesCTRXcrypt(const Bytes &key, Bytes &iv, uint8_t *data, size_t size) {
    // A song is one key and thousands of calls: its rounds are worked out once.
    if (ready != key) {
        mbedtls_aes_setkey_enc(&aes, key.data(), unsigned(key.size() * 8));
        ready = key;
    }
    size_t used = 0;
    unsigned char pad[16];
    mbedtls_aes_crypt_ctr(&aes, size, &used, iv.data(), pad, data, data);
}

void Crypto::aesECBdecrypt(const Bytes &key, Bytes &data) {
    ready.clear();
    mbedtls_aes_setkey_dec(&aes, key.data(), unsigned(key.size() * 8));
    for (size_t at = 0; at + 16 <= data.size(); at += 16)
        mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT, &data[at], &data[at]);
}

namespace {
struct Number {
    mbedtls_mpi n;
    Number() { mbedtls_mpi_init(&n); }
    ~Number() { mbedtls_mpi_free(&n); }
};
}

// RFC 2409, the first Oakley group: 768 bits.
const uint8_t Crypto::DhPrime[DhSize] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xc9, 0x0f, 0xda, 0xa2, 0x21, 0x68, 0xc2, 0x34,
    0xc4, 0xc6, 0x62, 0x8b, 0x80, 0xdc, 0x1c, 0xd1, 0x29, 0x02, 0x4e, 0x08, 0x8a, 0x67, 0xcc, 0x74,
    0x02, 0x0b, 0xbe, 0xa6, 0x3b, 0x13, 0x9b, 0x22, 0x51, 0x4a, 0x08, 0x79, 0x8e, 0x34, 0x04, 0xdd,
    0xef, 0x95, 0x19, 0xb3, 0xcd, 0x3a, 0x43, 0x1b, 0x30, 0x2b, 0x0a, 0x6d, 0xf2, 0x5f, 0x14, 0x37,
    0x4f, 0xe1, 0x35, 0x6d, 0x6d, 0x51, 0xc2, 0x45, 0xe4, 0x85, 0xb5, 0x76, 0x62, 0x5e, 0x7e, 0xc6,
    0xf4, 0x4c, 0x42, 0xe9, 0xa6, 0x3a, 0x36, 0x20, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

// base^power, modulo that prime.
static Bytes dhPower(const Bytes &base, const Bytes &power) {
    Number prime, from, times, result;
    Bytes out(Crypto::DhSize);
    if (mbedtls_mpi_read_binary(&prime.n, Crypto::DhPrime, Crypto::DhSize) || mbedtls_mpi_read_binary(&from.n, base.data(), base.size()) ||
        mbedtls_mpi_read_binary(&times.n, power.data(), power.size()) ||
        mbedtls_mpi_exp_mod(&result.n, &from.n, &times.n, &prime.n, nullptr) ||
        mbedtls_mpi_write_binary(&result.n, out.data(), out.size()))
        throw std::runtime_error("key exchange failed");
    return out;
}

void Crypto::dhInit() {
    secret = generateVectorWithRandomData(DhSize);
    publicKey = dhPower({2}, secret);
}

Bytes Crypto::dhCalculateShared(const Bytes &theirs) { return dhPower(theirs, secret); }

Bytes Crypto::generateVectorWithRandomData(size_t size) {
    Bytes bytes(size);
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context random;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&random);
    bool drawn = !mbedtls_ctr_drbg_seed(&random, mbedtls_entropy_func, &entropy, nullptr, 0) &&
                 !mbedtls_ctr_drbg_random(&random, bytes.data(), size);
    mbedtls_ctr_drbg_free(&random);
    mbedtls_entropy_free(&entropy);
    if (!drawn) throw std::runtime_error("no random numbers");
    return bytes;
}
