#pragma once

// Who runs first. The Vita gives a core to the most urgent thread that is
// ready, and every thread but the audio output used to sit at the default or
// one step above the interface: any download could hold a frame back.
namespace Threads {

// First thing a thread does: takes its place in the order (Threads.cpp) and,
// in devkit builds, its name in the `perf` report.
void enter(const char *name);

}  // namespace Threads
