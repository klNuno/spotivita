#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// The system keyboard speaks UTF-16, the rest of the app UTF-8. The standard
// converters bring every C++ locale into the binary. A broken sequence becomes
// U+FFFD.
inline std::u16string toUtf16(const std::string &text) {
    std::u16string out;
    for (size_t i = 0; i < text.size();) {
        const auto lead = static_cast<uint8_t>(text[i++]);
        const int more = lead < 0x80 ? 0 : (lead >> 5) == 6 ? 1 : (lead >> 4) == 14 ? 2 : (lead >> 3) == 30 ? 3 : -1;
        uint32_t code = more <= 0 ? lead : lead & (0x3Fu >> more);
        bool whole = more >= 0;
        for (int k = 0; whole && k < more; k++) {
            whole = i < text.size() && (text[i] & 0xC0) == 0x80;
            if (whole) code = code << 6 | (text[i++] & 0x3F);
        }
        static const uint32_t least[] = {0, 0x80, 0x800, 0x10000};
        if (!whole || code < least[more] || code > 0x10FFFF || (code >= 0xD800 && code < 0xE000)) code = 0xFFFD;
        if (code < 0x10000) {
            out += static_cast<char16_t>(code);
        } else {
            out += static_cast<char16_t>(0xD800 + ((code - 0x10000) >> 10));
            out += static_cast<char16_t>(0xDC00 + ((code - 0x10000) & 0x3FF));
        }
    }
    return out;
}

inline std::string toUtf8(const std::u16string &text) {
    std::string out;
    for (size_t i = 0; i < text.size(); i++) {
        uint32_t code = text[i];
        if (code >= 0xD800 && code < 0xDC00 && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] < 0xE000) {
            code = 0x10000 + ((code - 0xD800) << 10) + (text[++i] - 0xDC00);
        } else if (code >= 0xD800 && code < 0xE000) {
            code = 0xFFFD;
        }
        const int more = code < 0x80 ? 0 : code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
        static const uint8_t lead[] = {0, 0xC0, 0xE0, 0xF0};
        out += static_cast<char>(lead[more] | code >> (6 * more));
        for (int k = more - 1; k >= 0; k--) out += static_cast<char>(0x80 | ((code >> (6 * k)) & 0x3F));
    }
    return out;
}
