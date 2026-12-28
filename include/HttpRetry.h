#pragma once
#include <cstdint>

// A longer wait than this is for the user to decide: the screen says why.
constexpr int64_t LONGEST_HTTP_WAIT_S = 10;

// How long to wait before a read is asked a second time, in ms. Negative: its
// answer stands. `retryAfterS` is the server's Retry-After, 0 without one.
inline int64_t http_retry_ms(long status, int64_t retryAfterS) {
    if (status == 429 && retryAfterS > 0 && retryAfterS <= LONGEST_HTTP_WAIT_S) return retryAfterS * 1000;
    if (status >= 500 && status <= 503) return 500;
    return -1;
}
