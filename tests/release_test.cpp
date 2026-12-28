#include "Release.h"

#include "check.h"

namespace {

void theVersionOfTheAppReadsAsTheTag() {
    CHECK_EQ(Release::named("00.11"), "0.1.1");
    CHECK_EQ(Release::named("00.20"), "0.2.0");
    CHECK_EQ(Release::named("01.00"), "1.0.0");
    CHECK_EQ(Release::named("10.05"), "10.0.5");
    CHECK_EQ(Release::named(""), "");
    CHECK_EQ(Release::named("dev"), "dev");
}

void theLastReleaseIsReadFromItsAddress() {
    const std::string page = "https://github.com/klNuno/spotivita/releases";
    CHECK_EQ(Release::versionOf(page + "/tag/v0.1.1"), "0.1.1");
    CHECK_EQ(Release::versionOf(page + "/tag/0.3"), "0.3");
    CHECK_EQ(Release::versionOf(page), "");         // none is out
    CHECK_EQ(Release::versionOf(page + "/tag/"), "");
    CHECK_EQ(Release::versionOf(page + "/tag/v1/../../evil"), "");
    CHECK_EQ(Release::versionOf(page + "/tag/" + std::string(60, '1')), "");
    CHECK_EQ(Release::versionOf(""), "");
}

void onlyAHigherOneIsNewer() {
    CHECK(Release::newer("0.2.0", "0.1.1"));
    CHECK(Release::newer("0.10.0", "0.9.9"));
    CHECK(Release::newer("1.0", "0.9.9"));
    CHECK(Release::newer("0.2.0.1", "0.2.0"));
    CHECK(!Release::newer("0.2.0", "0.2.0"));
    CHECK(!Release::newer("0.2", "0.2.0"));
    CHECK(!Release::newer("0.1.1", "0.2.0"));    // a build ahead of the last release
    CHECK(!Release::newer("", "0.2.0"));
    CHECK(!Release::newer("next", "0.2.0"));
    CHECK(Release::newer("99999999999999999999", "0.2.0"));
}

}  // namespace

int main() {
    theVersionOfTheAppReadsAsTheTag();
    theLastReleaseIsReadFromItsAddress();
    onlyAHigherOneIsNewer();
    return check_report("release", 3);
}
