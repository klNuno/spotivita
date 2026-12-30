#include "Log.h"
#include <cstdarg>
#include <cstdio>
#include <mutex>  // NOLINT
#include <string>

// Logger. The old version appended to an ImGuiTextBuffer from the cspot thread
// while the GUI thread rendered straight out of it, and cleared it (freeing the
// storage) mid-render: a use-after-free that only the no-op mutex hid. Now all
// access goes through log_mutex and the GUI renders its own copy.
static const size_t LOG_KEEP_BYTES = 16 * 1024;
// Anyone on the network can add lines to it, with questions to the phone server.
static const size_t LOG_FILE_BYTES = 4 * 1024 * 1024;
static std::string s_log;  // NOLINT(runtime/string): guarded by log_mutex
static unsigned s_logVersion = 0;
static FILE *logger_fp = NULL;
static size_t s_fileBytes = 0;
static std::mutex log_mutex;

// The file is written in blocks, not at each line: on a console a write wakes
// the memory card. An error goes out at once, since it may be the last line
// before a crash, and the event thread flushes the rest every two seconds.
static void openFileLocked() {
    if (logger_fp) std::fclose(logger_fp);
    logger_fp = std::fopen("ux0:data/cspot/log.txt", "wb");
    if (logger_fp) std::setvbuf(logger_fp, nullptr, _IOFBF, 4096);
    s_fileBytes = 0;
}

void init_logger() {
    std::lock_guard<std::mutex> guard(log_mutex);
    openFileLocked();
}

void flush_logger() {
    std::lock_guard<std::mutex> guard(log_mutex);
    // Guard the NULL case: fflush(NULL) flushes every open stream, not intended.
    if (logger_fp) std::fflush(logger_fp);
}

static void appendLocked(const char *fmt, va_list args) {
    char line[1024];
    va_list copy;
    va_copy(copy, args);
    int n = vsnprintf(line, sizeof(line), fmt, copy);
    va_end(copy);
    if (n < 0) {
        return;
    }
    size_t len = static_cast<size_t>(n) < sizeof(line) ? static_cast<size_t>(n) : sizeof(line) - 1;
    s_log.append(line, len);
    if (s_log.size() > LOG_KEEP_BYTES) {
        // Drop the oldest half at a line boundary so the view stays readable.
        size_t cut = s_log.find('\n', s_log.size() - LOG_KEEP_BYTES / 2);
        s_log.erase(0, cut == std::string::npos ? s_log.size() - LOG_KEEP_BYTES / 2 : cut + 1);
    }
    s_logVersion++;
    if (logger_fp == NULL) return;
    const char *text = line;
    if (s_fileBytes + len > LOG_FILE_BYTES) {   // full: it starts again with what the screen shows
        openFileLocked();
        if (logger_fp == NULL) return;
        text = s_log.data();
        len = s_log.size();
    }
    fwrite(text, 1, len, logger_fp);
    s_fileBytes += len;
    if (line[0] == 'E') fflush(logger_fp);
}

// Where the log lines go (write_log in main.cpp).
int print_to_menu(const char* fmt, ...) {
    std::lock_guard<std::mutex> guard(log_mutex);
    va_list args;
    va_start(args, fmt);
    appendLocked(fmt, args);
    va_end(args);
    return 0;
}

bool log_snapshot(std::string *out, unsigned *version) {
    std::lock_guard<std::mutex> guard(log_mutex);
    if (*version == s_logVersion) {
        return false;
    }
    *out = s_log;
    *version = s_logVersion;
    return true;
}

std::string log_tail(size_t bytes) {
    std::lock_guard<std::mutex> guard(log_mutex);
    if (s_log.size() <= bytes) {
        return s_log;
    }
    return s_log.substr(s_log.size() - bytes);
}
