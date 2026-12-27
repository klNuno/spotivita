#include <string>
#include <vector>
#include "Mosaic.h"
#include "check.h"

namespace {

std::string cover(char digit) { return "https://i.scdn.co/image/" + std::string(40, digit); }

void testFourAlbumsMakeAMosaic() {
    std::vector<std::string> covers;
    // The second song of an album adds nothing, nor does a song without cover.
    for (const std::string &url : {cover('a'), cover('a'), std::string(), cover('b'), cover('c'), cover('d'), cover('e')}) {
        addCover(&covers, url);
    }
    CHECK(covers.size() == 5);
    CHECK(playlistMosaic(covers) == "https://mosaic.scdn.co/300/" + std::string(40, 'a') + std::string(40, 'b') +
                                        std::string(40, 'c') + std::string(40, 'd'));
}

void testFewerAlbumsShowTheFirst() {
    CHECK(playlistMosaic({}).empty());
    CHECK(playlistMosaic({cover('a')}) == cover('a'));
    CHECK(playlistMosaic({cover('a'), cover('b'), cover('c')}) == cover('a'));
}

void testOddAddressIsNeverSent() {
    CHECK(playlistMosaic({cover('a'), "https://i.scdn.co/image/short", cover('c'), cover('d')}) == cover('a'));
    CHECK(playlistMosaic({cover('a'), "nowhere", cover('c'), cover('d')}) == cover('a'));
}

}  // namespace

int main() {
    testFourAlbumsMakeAMosaic();
    testFewerAlbumsShowTheFirst();
    testOddAddressIsNeverSent();
    return check_report("mosaic", 3);
}
