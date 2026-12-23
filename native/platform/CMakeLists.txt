cmake_minimum_required(VERSION 3.28)
project(PocketXRPlatform LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-ffunction-sections -fdata-sections)
get_filename_component(POCKETXR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(V "${POCKETXR_ROOT}/.cache/deps/venture")
set(rt "${V}/src/runtime")
include(FetchContent)
# Android HTTPS uses the OS's trust store through Venture's Java bridge.
# The pinned libcurl supplies URL handling; no external TLS backend is used.
set(BUILD_CURL_EXE OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(HTTP_ONLY ON CACHE BOOL "" FORCE)
set(CURL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
set(CURL_ENABLE_SSL OFF CACHE BOOL "" FORCE)
set(CURL_USE_OPENSSL OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBPSL OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBSSH2 OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBSSH OFF CACHE BOOL "" FORCE)
set(CURL_USE_GSSAPI OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBIDN2 OFF CACHE BOOL "" FORCE)
set(CURL_ZLIB OFF CACHE BOOL "" FORCE)
set(CURL_BROTLI OFF CACHE BOOL "" FORCE)
set(CURL_ZSTD OFF CACHE BOOL "" FORCE)
set(USE_NGHTTP2 OFF CACHE BOOL "" FORCE)
set(CURL_DISABLE_LDAP ON CACHE BOOL "" FORCE)
set(CURL_DISABLE_LDAPS ON CACHE BOOL "" FORCE)
set(CURL_DISABLE_WEBSOCKETS ON CACHE BOOL "" FORCE)
set(BUILD_LIBCURL_DOCS OFF CACHE BOOL "" FORCE)
set(BUILD_MISC_DOCS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(curl SOURCE_DIR "${POCKETXR_ROOT}/.cache/deps/curl")
FetchContent_MakeAvailable(curl)
add_library(pocketxr_platform_core SHARED account.cpp quest_components.cpp
    "${V}/src/common/android/native_host.cpp"
    "${V}/src/common/log.cpp" "${V}/src/common/environment.cpp"
    "${V}/src/common/paths.cpp" "${V}/src/common/platform/posix/paths.cpp"
    "${V}/src/common/platform/posix/file_ops.cpp"
    "${V}/src/common/digest.cpp" "${V}/src/common/sha256_portable.cpp"
    "${V}/src/common/platform/android/digest.cpp"
    "${V}/src/common/platform/android/jni.cpp"
    "${V}/src/common/platform/android/http_transfer.cpp"
    "${V}/src/common/platform/android/secret_store.cpp"
    "${V}/src/common/http/client.cpp" "${V}/src/common/meta/auth.cpp"
    "${V}/src/common/meta/accounts.cpp" "${V}/src/common/meta/store.cpp"
    "${V}/src/common/meta/commerce.cpp"
    "${rt}/hle/ovrplatform/provider.cpp" "${rt}/hle/ovrplatform/http.cpp"
    "${rt}/hle/ovrplatform/account_store.cpp" "${rt}/hle/ovrplatform/diagnostics.cpp"
    "${rt}/hle/ovrplatform/identity_iap.cpp" "${rt}/hle/ovrplatform/model.cpp"
    "${rt}/hle/ovrplatform/request_args.cpp" "${rt}/hle/ovrplatform/social.cpp"
    platform_reads.cpp)
set_target_properties(pocketxr_platform_core PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(pocketxr_platform_core PRIVATE "${POCKETXR_ROOT}/.cache/stage/platform-src"
    "${V}/src" "${rt}"
    "${POCKETXR_ROOT}/.cache/deps/nlohmann-json/include")
target_link_libraries(pocketxr_platform_core PRIVATE CURL::libcurl log dl)
target_link_options(pocketxr_platform_core PRIVATE -Wl,--no-undefined -Wl,--gc-sections -Wl,--exclude-libs,ALL
    "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
set_property(TARGET pocketxr_platform_core APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
