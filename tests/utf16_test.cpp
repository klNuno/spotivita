#include "Utf16.h"
#include "check.h"

namespace {

void bothWays() {
    const std::string text = "Lotus Waters \xC3\xA9t\xC3\xA9 \xE6\xB0\xB4 \xF0\x9F\x98\x80!";
    const std::u16string wide = u"Lotus Waters \u00E9t\u00E9 \u6C34 \U0001F600!";
    CHECK(toUtf16(text) == wide);
    CHECK(toUtf8(wide) == text);
    CHECK(toUtf16("").empty() && toUtf8(u"").empty());
    // Every character that exists.
    for (uint32_t code = 0; code < 0x110000; code++) {
        if (code == 0xD800) code = 0xE000;
        std::u16string one;
        if (code < 0x10000) {
            one += static_cast<char16_t>(code);
        } else {
            one += static_cast<char16_t>(0xD800 + ((code - 0x10000) >> 10));
            one += static_cast<char16_t>(0xDC00 + ((code - 0x10000) & 0x3FF));
        }
        if (toUtf16(toUtf8(one)) != one) {
            CHECK_EQ(code, 0u);
            return;
        }
    }
}

void brokenText() {
    CHECK(toUtf16("a\x80z") == u"a\uFFFDz");
    CHECK(toUtf16("a\xC3") == u"a\uFFFD");
    CHECK(toUtf16("\xE6\xB0z") == u"\uFFFDz");
    CHECK(toUtf16("\xC0\xAF") == u"\uFFFD");           // too long a form
    CHECK(toUtf16("\xED\xA0\x80") == u"\uFFFD");       // half a pair
    CHECK(toUtf16("\xF8z") == u"\uFFFDz");
    CHECK(toUtf8(std::u16string(1, static_cast<char16_t>(0xD800))) == "\xEF\xBF\xBD");
}

}  // namespace

int main() {
    bothWays();
    brokenText();
    return check_report("utf16", 2);
}
