# The SDK's libcurl still needs the old OpenSSL ABI. Build its upstream
# release against the same mbed TLS as cspot, with the VitaSDK socket flags.
include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(curl
  URL https://github.com/curl/curl/releases/download/curl-8_17_0/curl-8.17.0.tar.gz
  URL_HASH SHA256=e8e74cdeefe5fb78b3ae6e90cd542babf788fa9480029cfcee6fd9ced42b7910
)
foreach(key BUILD_CURL_EXE BUILD_SHARED_LIBS BUILD_TESTING ENABLE_IPV6 HAVE_FCNTL_O_NONBLOCK
            ENABLE_THREADED_RESOLVER BUILD_LIBCURL_DOCS BUILD_MISC_DOCS ENABLE_CURL_MANUAL
            CURL_USE_LIBPSL CURL_USE_OPENSSL CURL_USE_LIBSSH2 CURL_USE_PKGCONFIG HAVE_PIPE2)
  set(${key} OFF CACHE BOOL "" FORCE)
endforeach()
# HTTPS and websockets, the only protocols the app speaks.
set(HTTP_ONLY ON CACHE BOOL "" FORCE)
# Only gzip is asked for.
set(CURL_ZSTD OFF CACHE STRING "" FORCE)
set(CURL_BROTLI OFF CACHE STRING "" FORCE)
set(CURL_CA_BUNDLE "app0:cacert.pem" CACHE STRING "" FORCE)
set(CURL_DISABLE_SOCKETPAIR ON CACHE BOOL "" FORCE)
set(CURL_USE_MBEDTLS ON CACHE BOOL "" FORCE)
set(CURL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(curl)
