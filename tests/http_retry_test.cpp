// Which answers of a web server are worth asking again for, and when.
#include "HttpRetry.h"
#include "check.h"

int main() {
    CHECK_EQ(http_retry_ms(429, 3), 3000);
    CHECK_EQ(http_retry_ms(429, 10), 10000);
    CHECK(http_retry_ms(429, 11) < 0);   // the user is told instead
    CHECK(http_retry_ms(429, 0) < 0);
    CHECK(http_retry_ms(429, -1) < 0);
    for (long status : {500, 501, 502, 503}) CHECK_EQ(http_retry_ms(status, 0), 500);
    for (long status : {0, 200, 304, 401, 404, 504}) CHECK(http_retry_ms(status, 5) < 0);
    return check_report("http_retry_test", 1);
}
