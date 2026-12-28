// The file ids that come with a list, which start a song without a question.
#include <cstdint>
#include <map>
#include <string>

#include "../include/Catalog.h"
#include "../include/Proto.h"
#include "../patch/SongFiles.h"
#include "check.h"

namespace {

std::string field(int number, const std::string &bytes) {
    std::string out;
    for (uint64_t v : {static_cast<uint64_t>(number << 3 | 2), static_cast<uint64_t>(bytes.size())}) {
        for (; v >= 128; v >>= 7) out += static_cast<char>(v | 128);
        out += static_cast<char>(v);
    }
    return out + bytes;
}
std::string number(int field, char value) { return {static_cast<char>(field << 3), value}; }

const std::string gid(16, 5);
const std::string song = field(1, gid) + field(2, "Title") + field(3, field(2, "Album")) + field(4, field(2, "First")) +
                         field(4, field(2, "Second")) + number(7, 120);   // 60 ms

std::string file(char format, char id) { return field(12, field(1, std::string(20, id)) + number(2, format)); }

// Spotify's answer about one song, as the lists read it.
bool known(const std::string &track, spotivita::SongFiles *files, const std::string &askedGid = gid) {
    const spotivita::Bytes key(askedGid.begin(), askedGid.end());
    spotivita::songFiles().forget(key);
    std::map<std::string, TrackMeta> metas;
    const std::string uri = "spotify:track:" + gid_to_base62(askedGid);
    parseExtendedMetadata(field(2, field(3, field(2, uri) + field(3, field(2, track)))), &metas);
    CHECK_EQ(metas[uri].name, "Title");
    return spotivita::songFiles().find(key, files);
}

void aListBringsTheFiles() {
    spotivita::SongFiles files;
    CHECK(known(song + file(1, 16) + file(2, 32) + file(4, 99), &files));   // the last one is an MP3
    CHECK_EQ(files.name, "Title");
    CHECK_EQ(files.album, "Album");
    CHECK_EQ(files.artist, "First");   // as the player shows it
    CHECK_EQ(files.durationMs, 60);
    CHECK(files.file(2) == spotivita::Bytes(20, 32));
    CHECK(files.file(1) == spotivita::Bytes(20, 16));
    CHECK(files.file(0) == spotivita::Bytes(20, 32));
}

void theOthersAreAskedFor() {
    spotivita::SongFiles files;
    CHECK(!known(song, &files));
    CHECK(!known(song + file(4, 99), &files));
    CHECK(!known(song + file(2, 32) + field(11, field(3, "FR")), &files));    // not everywhere
    CHECK(!known(song + file(2, 32) + field(13, field(1, gid)), &files));     // another recording
    CHECK(!known(song + file(2, 32), &files, std::string(16, 6)));            // the answer is another song
}

void onlySoManyAreKept() {
    spotivita::SongFilesStore store;
    spotivita::SongFiles files;
    for (int i = 0; i < 1001; i++) store.remember({static_cast<uint8_t>(i >> 8), static_cast<uint8_t>(i)}, files);
    CHECK(!store.find({0, 0}, &files));
    CHECK(store.find({0, 1}, &files));
    CHECK(store.find({3, 232}, &files));

    // A list seen again keeps the key.
    store.rememberKey({0, 1}, {7}, {8});
    store.remember({0, 1}, {});
    CHECK(store.find({0, 1}, &files) && files.key == spotivita::Bytes{8} && files.keyFile == spotivita::Bytes{7});
    store.forget({0, 1});
    store.forget({0, 1});
    CHECK(!store.find({0, 1}, &files));
}

}  // namespace

int main() {
    aListBringsTheFiles();
    theOthersAreAskedFor();
    onlySoManyAreKept();
    return check_report("song_files_test", 3);
}
