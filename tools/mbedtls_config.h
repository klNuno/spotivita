// What mbed TLS has to know about the Vita, on top of its default settings.
#pragma once

// Its own code for random numbers, sockets and timers is for Unix and Windows.
// src/Compat.c gives it random numbers and a clock, curl does the network.
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C

// Connections of several threads share the root certificates.
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD

// The app is a client over TCP: no server side, no DTLS, no traces.
#undef MBEDTLS_DEBUG_C
#undef MBEDTLS_SSL_SRV_C
#undef MBEDTLS_SSL_CACHE_C
#undef MBEDTLS_SSL_COOKIE_C
#undef MBEDTLS_SSL_TICKET_C
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_DTLS_ANTI_REPLAY
#undef MBEDTLS_SSL_DTLS_CLIENT_PORT_REUSE
#undef MBEDTLS_SSL_DTLS_CONNECTION_ID
#undef MBEDTLS_SSL_DTLS_CONNECTION_ID_COMPAT
#undef MBEDTLS_SSL_DTLS_HELLO_VERIFY
#undef MBEDTLS_SELF_TEST
