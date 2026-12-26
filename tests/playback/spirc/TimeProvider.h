#pragma once
struct TimeProvider {
    unsigned long long now = 1000;  // NOLINT(runtime/int)
    unsigned long long getSyncedTimestamp() { return now; }  // NOLINT(runtime/int)
};
