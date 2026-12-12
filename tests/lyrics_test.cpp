#include "check.h"
#include "Lyrics.h"

int main() {
    CHECK(Lyrics::parse("not json").lines.empty());
    CHECK(Lyrics::parse("{}").lines.empty());
    auto plain = Lyrics::parse(R"({"lyrics":{"lines":[{"words":"first"},{"words":"second"}]}})");
    CHECK(!plain.timed);
    CHECK_EQ(plain.lines.size(), 2u);
    CHECK_EQ(plain.active(9000), -1);
    auto timed = Lyrics::parse(R"({"lyrics":{"syncType":"LINE_SYNCED","lines":[
        {"startTimeMs":1000,"words":"next"},
        {"startTimeMs":"250","words":"begin"},
        {"startTimeMs":"-3","words":"invalid"},
        {"startTimeMs":"300x","words":"invalid"},
        {"startTimeMs":"3000","words":""},
        {"words":"missing timestamp"}]}})");
    CHECK(timed.timed);
    CHECK_EQ(timed.lines.size(), 3u);
    CHECK_EQ(timed.lines.front().text, "begin");
    CHECK_EQ(timed.active(249), -1);
    CHECK_EQ(timed.active(250), 0);
    CHECK_EQ(timed.active(999), 0);
    CHECK_EQ(timed.active(1000), 1);
    CHECK_EQ(timed.active(4000), 2);
    CHECK_EQ(timed.active(251), 0);
    return check_report("Lyrics", 14);
}
