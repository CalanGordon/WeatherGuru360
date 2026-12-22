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
