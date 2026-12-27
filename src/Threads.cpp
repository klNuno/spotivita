#include "Threads.h"

#include <psp2/kernel/threadmgr.h>
#include <cstring>
#include <iterator>
#include "Perf.h"

namespace Threads {
namespace {

// Lower is more urgent. A game may use 64 to 191 and starts at 160.
// Sound first, then what feeds it: each of these runs in short bursts. Then the
// interface, then what may take its time.
const struct {
    const char *name;
    int priority;
} ORDER[] = {
    {"audio", 96},               // hands a block to the port every 23 ms
    {"mercuryManager", 104},     // receives from the access point
    {"AudioChunkManager", 108},  // decrypts the song
    {"player", 112},             // decodes it, up to 1.5 s ahead
    {"cspot", 116},              // play, pause, next, the phone's commands
    {"interface", 120},
    {"events", 128},
    {"connect", 136},            // the other devices' player
    {"pairing", 136},
    {"mdns", 136},
    {"zeroconf", 136},
    {"net", 140},
    {"glyphs", 142},
    {"covers", 144},
    {"log", 160},
    {"devkit", 100},
};
const int OTHERS = 150;

}  // namespace

void enter(const char *name) {
    int priority = OTHERS;
    for (const auto &thread : ORDER) {
        if (strcmp(thread.name, name) == 0) priority = thread.priority;
    }
    sceKernelChangeThreadPriority(SCE_KERNEL_THREAD_ID_SELF, priority);
    Perf::add_thread(name);
}

}  // namespace Threads
