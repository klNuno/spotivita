// What the current vitasdk leaves undefined, or does badly.
#include <psp2/kernel/rng.h>
#include <psp2/kernel/error.h>
#include <psp2/kernel/threadmgr.h>
#include <errno.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform_time.h>
#include <reent.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// getentropy() (used by libstdc++'s std::random_device) lands on
// _getentropy_r, which newlib expects the platform to provide. Back it with the
// Vita's hardware RNG, which returns at most 64 bytes per call.
int _getentropy_r(struct _reent *r, void *buf, size_t len) {
    uint8_t *out = (uint8_t *) buf;
    while (len > 0) {
        size_t n = len > 64 ? 64 : len;
        if (sceKernelGetRandomNumber(out, n) < 0) {
            r->_errno = EIO;
            return -1;
        }
        out += n;
        len -= n;
    }
    return 0;
}

// The two things mbed TLS asks of a system it does not know (tools/mbedtls_config.h).
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen);
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen) {
    (void) data;
    *olen = 0;
    if (_getentropy_r(_REENT, output, len) != 0) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *olen = len;
    return 0;
}

mbedtls_ms_time_t mbedtls_ms_time(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return (mbedtls_ms_time_t) time(NULL) * 1000;
    return (mbedtls_ms_time_t) now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

// Every std::condition_variable, sem_wait and sem_timedwait ends in this
// function of pthread-embedded (CMakeLists.txt wraps it). The SDK's version
// wakes every 500 us to look for a pthread_cancel: five idle threads made 8,400
// wake-ups a second on a console and used a quarter of a core. Nothing here
// cancels a thread, so wait for the semaphore alone.
int __wrap_pte_osSemaphoreCancellablePend(SceUID semaphore, unsigned int *timeoutMs);
int __wrap_pte_osSemaphoreCancellablePend(SceUID semaphore, unsigned int *timeoutMs) {
    enum { DONE = 0, FAILED = 2, TIMED_OUT = 3 };   // pte_osResult
    const unsigned int longest = 3600 * 1000;       // the kernel counts microseconds in 32 bits
    unsigned int left = timeoutMs != NULL ? *timeoutMs : 0;
    for (;;) {
        const unsigned int now = left < longest ? left : longest;
        SceUInt us = now * 1000;
        const int rc = sceKernelWaitSema(semaphore, 1, timeoutMs != NULL ? &us : NULL);
        if (rc >= 0) return DONE;
        if (rc != (int) SCE_KERNEL_ERROR_WAIT_TIMEOUT) return FAILED;
        left -= now;
        if (left == 0) return TIMED_OUT;
    }
}
