// Between nanopb's messages and the vectors and strings of the player.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "Logger.h"
#include "pb_decode.h"
#include "pb_encode.h"

// Empty when the message cannot be written.
inline std::vector<uint8_t> pbEncode(const pb_msgdesc_t *fields, const void *message) {
    size_t size = 0;
    if (!pb_get_encoded_size(&size, fields, message)) return {};
    std::vector<uint8_t> bytes(size);
    pb_ostream_t stream = pb_ostream_from_buffer(bytes.data(), size);
    if (!pb_encode(&stream, fields, message)) bytes.clear();
    return bytes;
}

// The caller frees what the message held before, and what it holds afterwards,
// with pb_release.
template <class T> void pbDecode(T &message, const pb_msgdesc_t *fields, const std::vector<uint8_t> &bytes) {
    pb_istream_t stream = pb_istream_from_buffer(bytes.data(), bytes.size());
    if (!pb_decode(&stream, fields, &message))
        CSPOT_LOG(error, "message of %u bytes: %s", static_cast<unsigned>(bytes.size()), PB_GET_ERROR(&stream));
}

inline std::vector<uint8_t> pbArrayToVector(const pb_bytes_array_t *array) {
    return {array->bytes, array->bytes + array->size};
}

// A text too long for its field is cut there.
template <size_t Size> void pbPutString(const std::string &text, char (&field)[Size]) {
    const size_t length = std::min(text.size(), Size - 1);
    memcpy(field, text.data(), length);
    field[length] = '\0';
}
