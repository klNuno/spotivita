#pragma once

#include <cstdint>
#include <string>

// What the devkit's `perf` command reads: CPU time and wake-ups of each thread,
// and how long frames take. Empty in the builds people get.
namespace Perf {

// Where a frame's time goes, in microseconds.
struct Frame {
    uint64_t tick = 0;      // results of the workers, player state
    uint64_t build = 0;     // ImGui
    uint64_t gpu = 0;       // waiting for the previous frame
    uint64_t submit = 0;
    uint64_t swap = 0;      // waiting for the screen
};

#ifdef SPOTIVITA_DEVKIT
void add_thread(const char *name);              // the calling thread
void add_frame(const Frame &frame, bool follows);   // follows: right after the last one
std::string report();                           // JSON, frames since the last report
#else
inline void add_thread(const char *) {}
inline void add_frame(const Frame &, bool) {}
#endif

}  // namespace Perf
