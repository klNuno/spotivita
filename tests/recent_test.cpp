// What the account played last, as Spotify words it, and its place on Home.
#include "Catalog.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

int main() {
    const auto lists = parseRecentlyPlayed(R"({"playContexts":[
        {"uri":"spotify:playlist:37i9dQZF1DX0000000000a","lastPlayedTime":1766000300000,"lastPlayedTrackUri":"spotify:track:x"},
        {"uri" : "spotify:user:some.one:collection","lastPlayedTime":"1766000200000"},
        {"uri":"spotify:album:1abc","lastPlayedTime":1766000100000},
        {"uri":"spotify:show:77","lastPlayedTime":1766000090000},{"uri":"spotify:artist:9xyz"},
        {"uri":"spotify:playlist:a\"b"},{"uri":"spotify:playlist:cut)");
    assert(lists.size() == 4);
    assert(lists[0].uri == "spotify:playlist:37i9dQZF1DX0000000000a" && lists[0].at == 1766000300U);
    // Liked Songs have two names.
    assert(lists[1].uri == "spotify:collection:tracks" && lists[1].at == 1766000200U);
    assert(lists[2].at == 1766000100U && lists[3].uri == "spotify:artist:9xyz" && lists[3].at == 0);
    for (const char *text : {"", "{}", "\"uri\"", "\"uri\":", "\"uri\":\"", "null", "[\"uri\",\"uri\",\"uri\"]"}) {
        assert(parseRecentlyPlayed(text).empty());
    }
    assert(parseRecentlyPlayed("{\"uri\":\"spotify:playlist:" + std::string(3000, 'a') + "\"}").empty());

    // Played here after the first one there; one list in both, at its last time.
    const std::vector<Played> here = {{"spotify:album:1abc", 1766000400U}, {"spotify:playlist:old", 5}};
    const auto all = mergePlayed(here, lists, 4);
    assert(all.size() == 4 && all[0].uri == "spotify:album:1abc" && all[0].at == 1766000400U);
    assert(all[1].uri == lists[0].uri && all[2].uri == lists[1].uri && all[3].uri == "spotify:playlist:old");
    // The same moment: the one of this console first.
    assert(mergePlayed({{"a", 7}}, {{"b", 7}}, 8)[0].uri == "a");
    assert(mergePlayed({}, {}, 8).empty());

    // An artist: name=2, portrait_group=17 { image=1 { file_id=1, size=2 } }.
    const std::string id(20, '\x11'), image = "\x0a\x14" + id;
    const std::string group = std::string("\x0a") + static_cast<char>(image.size()) + image;
    const std::string artist = std::string("\x12\x05Night\x8a\x01") + static_cast<char>(group.size()) + group;
    AlbumMeta meta;
    assert(parseAlbumMeta(artist, &meta) && meta.name == "Night");
    assert(meta.coverUrl == "https://i.scdn.co/image/" + std::string(40, '1'));
    puts("recent_test ok");
}
