#pragma once
#include <cstddef>
#include <string>

// Logger. Written from every thread (cspot, net, GUI), read by the GUI thread.
// The on-screen copy keeps the last 16 KB. The file keeps everything until 4 MB,
// then starts again from that copy.
void init_logger();
void flush_logger();
int print_to_menu(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Copies the log into *out if it changed since *version; returns true if so.
bool log_snapshot(std::string *out, unsigned *version);
// Last `bytes` of the in-memory log (debug server).
std::string log_tail(size_t bytes);
