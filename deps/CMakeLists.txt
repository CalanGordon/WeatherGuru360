# libcurl and Mbed TLS for the console, built once by .github/workflows/build.yml and kept in its cache: the same
# set-up as curl-xenon's own check title (curl-xenon:tests/xsdk/CMakeLists.txt), which runs on the console.
#   cmake -S deps -B <build> -G Ninja -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake -DXSDK_TOOLCHAIN=<prefix> \
#     -DCMAKE_BUILD_TYPE=Release -DMBEDTLS_XENON_DIR=<mbedtls-xenon> -DCURL_XENON_DIR=<curl-xenon>
#   cmake --build <build>
# The workflow then gathers the libraries, curl's headers and Mozilla's roots for the app's own build.
cmake_minimum_required(VERSION 3.25)
project(deps C)

set(MBEDTLS_XENON_DIR "" CACHE PATH "mbedtls-xenon's checkout, with its submodules")
set(CURL_XENON_DIR "" CACHE PATH "curl-xenon's checkout")

# Mbed TLS with its locks, which xsdk's ports leave out. curl's Mbed TLS backend has one random generator for
# every connection (curl-xenon:lib/vtls/mbedtls.c, `rng`) and reseeds it for every number asked of it, which
# frees and makes again a hash context of its one entropy context (mbedtls_entropy_func); the app makes
# connections from fifteen threads. Without MBEDTLS_THREADING_C nothing keeps two of them out of it at once:
# a context freed twice, and a fault in malloc a few seconds into a run (CLAUDE.md, "TLS is used from many
# threads"). The locks are pthreads' mutexes, which xsdk has. Both libraries are compiled with the definitions,
# as Mbed TLS's structures have a lock in them with it and curl holds some of them by value.
add_compile_definitions(MBEDTLS_THREADING_C MBEDTLS_THREADING_PTHREAD)

set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${MBEDTLS_XENON_DIR}" mbedtls)

# curl takes mbedtls-xenon's own targets, which carry the configuration Mbed TLS is built with.
set(MBEDTLS_INCLUDE_DIR "${MBEDTLS_XENON_DIR}/include" CACHE PATH "")
set(MBEDTLS_LIBRARY mbedtls CACHE STRING "")
set(MBEDX509_LIBRARY mbedx509 CACHE STRING "")
set(MBEDCRYPTO_LIBRARY mbedcrypto CACHE STRING "")
set(CURL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
add_subdirectory("${CURL_XENON_DIR}" curl)
