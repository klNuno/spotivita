#include "PlayQueue.h"

#include "check.h"

namespace {

using List = std::vector<std::string>;

void theSongIsFoundWhereItPlays() {
    const List list = {"a", "b", "c", "b", "d"};
    CHECK_EQ(closest(list, "c", 0), 2u);
    CHECK_EQ(closest(list, "b", 0), 1u);
    CHECK_EQ(closest(list, "b", 4), 3u);
    CHECK_EQ(closest(list, "b", 3), 3u);
    CHECK_EQ(closest(list, "b", 2), 3u);    // it goes on to the next one
    CHECK_EQ(closest(list, "a", 4), 0u);    // the list starts again
    CHECK_EQ(closest(list, "z", 1), list.size());
    CHECK_EQ(closest({}, "a", 3), 0u);
}

void aSongGoesAfterTheOneThatPlays() {
    List list = {"a", "b", "c"};
    insertAfter(&list, "b", "x");
    CHECK(list == List({"a", "b", "x", "c"}));
    insertAfter(&list, "x", "y");
    insertAfter(&list, "c", "end");
    insertAfter(&list, "gone", "last");
    CHECK(list == List({"a", "b", "x", "y", "c", "end", "last"}));
    List none;
    insertAfter(&none, "a", "x");
    CHECK(none == List({"x"}));
}

void aSongMovesAndTheOthersCloseRanks() {
    for (int from = 0; from < 5; from++) {
        for (int to = 0; to < 5; to++) {
            const List before = {"a", "b", "c", "d", "e"};
            List after = before;
            moveSong(&after, from, to);
            CHECK_EQ(after[to], before[from]);
            // The page shows it that way while it is carried.
            for (int place = 0; place < 5; place++) CHECK_EQ(after[place], before[songAt(place, from, to)]);
        }
    }
}

}  // namespace

int main() {
    theSongIsFoundWhereItPlays();
    aSongGoesAfterTheOneThatPlays();
    aSongMovesAndTheOthersCloseRanks();
    return check_report("play queue", 3);
}
