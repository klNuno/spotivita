# The TLS and HTTP libraries, built from their own releases: the SDK's packages
# lag behind the security fixes, and its libcurl needs the old OpenSSL ABI.
# To update one: the version in its URL, the hash, and the libraries' changelog.
include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

# mbed TLS, for curl and for cspot. Stay on the 3.6 line (long-term support).
FetchContent_Declare(mbedtls
  URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
  URL_HASH SHA256=bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b
)
foreach(key ENABLE_PROGRAMS ENABLE_TESTING GEN_FILES MBEDTLS_FATAL_WARNINGS)
  set(${key} OFF CACHE BOOL "" FORCE)
endforeach()
set(MBEDTLS_USER_CONFIG_FILE "${CMAKE_CURRENT_SOURCE_DIR}/tools/mbedtls_config.h" CACHE FILEPATH "" FORCE)
FetchContent_MakeAvailable(mbedtls)

FetchContent_Declare(curl
  URL https://github.com/curl/curl/releases/download/curl-8_24_0/curl-8.24.0.tar.gz
  URL_HASH SHA256=879678355aba249bff88332d297dae28c606dbd435720faa52d166c2abf15ef4
)
# The targets above, not the libraries of the same name in the SDK.
set(MBEDTLS_INCLUDE_DIR "${mbedtls_SOURCE_DIR}/include" CACHE PATH "" FORCE)
set(MBEDTLS_LIBRARY mbedtls CACHE STRING "" FORCE)
set(MBEDX509_LIBRARY mbedx509 CACHE STRING "" FORCE)
set(MBEDCRYPTO_LIBRARY mbedcrypto CACHE STRING "" FORCE)
foreach(key PICKY_COMPILER BUILD_CURL_EXE BUILD_SHARED_LIBS BUILD_TESTING BUILD_EXAMPLES ENABLE_IPV6 HAVE_FCNTL_O_NONBLOCK
            ENABLE_THREADED_RESOLVER ENABLE_UNIX_SOCKETS BUILD_LIBCURL_DOCS BUILD_MISC_DOCS ENABLE_CURL_MANUAL
            CURL_USE_LIBPSL CURL_USE_OPENSSL CURL_USE_LIBSSH2 CURL_USE_PKGCONFIG CURL_USE_CMAKECONFIG
            USE_NGHTTP2 USE_LIBIDN2 HAVE_PIPE2 HAVE_MBEDTLS_DES_CRYPT_ECB)
  set(${key} OFF CACHE BOOL "" FORCE)
endforeach()
# HTTPS and websockets, the only protocols the app speaks, and what it uses of
# them: no login, cookie, proxy or form of curl's own.
foreach(feature DICT FILE FTP GOPHER IMAP IPFS LDAP LDAPS MQTT POP3 RTSP SMTP TELNET TFTP
                ALTSVC AWS BASIC_AUTH BEARER_AUTH COOKIES DIGEST_AUTH DOH FORM_API GETOPTIONS HEADERS_API HSTS
                HTTP_AUTH KERBEROS_AUTH MIME NEGOTIATE_AUTH NETRC PROGRESS_METER PROXY SOCKETPAIR)
  set(CURL_DISABLE_${feature} ON CACHE BOOL "" FORCE)
endforeach()
# Only gzip is asked for.
set(CURL_ZSTD OFF CACHE STRING "" FORCE)
set(CURL_BROTLI OFF CACHE STRING "" FORCE)
set(CURL_CA_BUNDLE "app0:cacert.pem" CACHE STRING "" FORCE)
set(CURL_USE_MBEDTLS ON CACHE BOOL "" FORCE)
set(CURL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(curl)
