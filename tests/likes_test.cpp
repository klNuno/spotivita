// The hearts: shown at once, one request at a time, taken back on a failure.
#include "Likes.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

namespace {
using Outcome = Likes::Outcome;

TrackRow song(const std::string &uri, int64_t addedMs = 0) {
    TrackRow row;
    row.uri = uri;
    row.name = "Song " + uri;
    row.addedMs = addedMs;
    return row;
}
}  // namespace

int main() {
    Likes likes;
    const TrackRow a = song("a", 40), b = song("b", 20), c = song("c", 30);
    assert(!likes.known() && !likes.has("a"));
    std::vector<TrackRow> all = {c, b};
    likes.set(Likes::sorted(all));
    assert(likes.known() && !likes.has("a") && likes.has("b") && likes.has("c"));

    assert(likes.press(a, true) && likes.has("a"));
    assert(likes.answer("a", true, 1000) == Outcome::DONE && likes.has("a"));
    assert(likes.press(b, false) && !likes.has("b"));
    assert(likes.answer("b", false, 2000) == Outcome::FAILED && likes.has("b"));

    // Pressed twice before the first answer, then three times.
    assert(likes.press(c, false) && !likes.press(c, true));
    assert(likes.answer("c", true, 3000) == Outcome::AGAIN);
    assert(likes.answer("c", true, 4000) == Outcome::DONE && likes.has("c"));
    assert(likes.press(b, false) && !likes.press(b, true) && !likes.press(b, false));
    assert(likes.answer("b", true, 5000) == Outcome::DONE && !likes.has("b"));
    // Taken back before the answer, and the request failed: nothing to say.
    assert(likes.press(b, true) && !likes.press(b, false));
    assert(likes.answer("b", false, 6000) == Outcome::DONE && !likes.has("b"));

    // Spotify's list was asked for just after, and does not know yet.
    assert(likes.correct(&all, 7000));
    assert(all.size() == 2 && all[0].uri == "a" && all[0].addedMs == 40 && all[0].name == "Song a" && all[1].uri == "c");
    assert(all[0].position == 0 && all[1].position == 1);
    assert(!likes.correct(&all, 7000));
    likes.set({"b", "c"});
    assert(likes.has("a") && !likes.has("b"));

    // Much later the list is right, whatever was pressed here before.
    std::vector<TrackRow> later = {b};
    assert(!likes.correct(&later, 4000000000ULL) && later.size() == 1);
    likes.set(Likes::sorted(later));
    assert(!likes.has("a") && likes.has("b") && !likes.has("c"));

    // The heart does not jump back when a list arrives before the answer.
    assert(likes.press(a, true));
    likes.set({"b"});
    assert(likes.has("a"));
    assert(likes.answer("a", false, 1) == Outcome::FAILED && !likes.has("a"));

    // A song listed twice leaves whole, and an answer to nothing says nothing.
    std::vector<TrackRow> twice = {a, b, a};
    assert(Likes::change(&twice, a, false) && twice.size() == 1 && twice[0].position == 0);
    assert(!Likes::change(&twice, a, false) && !Likes::change(&twice, b, true));
    assert(likes.answer("nobody", true, 1) == Outcome::DONE);
    puts("likes_test ok");
}
