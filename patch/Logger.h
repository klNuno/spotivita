// The app writes the engine's log lines on its screen and in its file (src/main.cpp).
#pragma once

void write_log(char level, const char *file, int line, const char *format, ...) __attribute__((format(printf, 4, 5)));

// level: debug, info or error, of which the log keeps the first letter.
#define CSPOT_LOG(level, ...) write_log(#level[0], __FILE__, __LINE__, __VA_ARGS__)
