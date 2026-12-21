cmake_minimum_required(VERSION 3.28)
project(PocketXRCompat LANGUAGES C CXX ASM)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
get_filename_component(POCKETXR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(POCKETXR_DEPS "${POCKETXR_ROOT}/.cache/deps")
set(V "${POCKETXR_DEPS}/venture")
set(rt "${V}/src/runtime")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
include(FetchContent)
FetchContent_Declare(openxr_sdk SOURCE_DIR "${POCKETXR_DEPS}/openxr-sdk")
include("${V}/cmake/OpenXRSdk.cmake")

# Only common code required by the native Android adapter, without the PC
# emulator, desktop launcher, HTTP client or ARM JIT.
set(VENTURE_FETCH_CACHE_DIR "${POCKETXR_DEPS}/venture-data")
include("${V}/cmake/SatelliteData.cmake")
venture_satellite_file(eye_scale_data EYE_SCALE)
file(READ "${eye_scale_data}" VENTURE_EYE_SCALE_TITLES)
configure_file("${V}/src/common/library/eye_scale_titles.h.in" "generated/eye_scale_titles.h" @ONLY)
add_library(venture_common STATIC
    "${V}/src/common/log.cpp" "${V}/src/common/environment.cpp" "${V}/src/common/paths.cpp"
    "${V}/src/common/platform/posix/paths.cpp" "${V}/src/common/platform/posix/file_ops.cpp"
    "${V}/src/common/controls.cpp" "${V}/src/common/controls_file.cpp"
    "${V}/src/common/startup_progress.cpp" "${V}/src/common/injected_modules.cpp"
    "${V}/src/common/platform/posix/injected_modules.cpp" "${V}/src/common/library/display.cpp"
    "${V}/src/common/library/eye_scale_db.cpp")
target_include_directories(venture_common PUBLIC "${V}/src" "${POCKETXR_DEPS}/nlohmann-json/include"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(venture_common PUBLIC log dl)

add_library(venture_vrapi SHARED
    diagnostics.cpp
    frame_profile.cpp
    "${V}/src/android_game/game_log.cpp"
    "${POCKETXR_ROOT}/.cache/stage/compat-src/exports.cpp" "${V}/src/android_game/vrapi/host.cpp"
    "${POCKETXR_ROOT}/.cache/stage/compat-src/host_xr.cpp" "${V}/src/android_game/vrapi/remote_input.cpp"
    "${V}/src/android_game/vrapi/runtime.cpp" "${V}/src/android_game/vrapi/swapchains.cpp"
    "${V}/src/android_game/vrapi/vulkan.cpp" "${V}/src/android_game/vrapi/xr_pc_only.cpp"
    "${rt}/hle/vrapi/remote_emulation.cpp" "${POCKETXR_ROOT}/.cache/stage/compat-src/vrapi.cpp"
    "${rt}/hle/vrapi/swapchain_common.cpp" "${rt}/hle/vrapi/input.cpp" "${rt}/hle/vrapi/haptics.cpp"
    "${POCKETXR_ROOT}/.cache/stage/compat-src/properties.cpp" "${rt}/hle/vrapi/layers.cpp"
    "${rt}/xr/session.cpp" "${rt}/xr/sanitize.cpp" "${POCKETXR_ROOT}/.cache/stage/compat-src/clock.cpp"
    "${rt}/xr/reference_spaces.cpp" "${rt}/xr/bindings.cpp" "${rt}/xr/openvr_devices.cpp"
    "${rt}/xr/hands.cpp" "${rt}/xr/haptic_output.cpp" "${rt}/xr/haptic_sequence.cpp"
    "${POCKETXR_ROOT}/.cache/stage/compat-src/menu_chord.cpp" "${rt}/xr/grip_toggle.cpp" "${rt}/xr/display_override.cpp"
    "${rt}/xr/display_memory.cpp" "${rt}/xr/eye_scale.cpp" "${POCKETXR_ROOT}/.cache/stage/compat-src/xr_clock.cpp"
    "${rt}/core/device_identity.cpp" "${rt}/core/stall_watch.cpp" "${rt}/core/thread_lifetime.cpp")
set_target_properties(venture_vrapi PROPERTIES OUTPUT_NAME vrapi)
set_property(SOURCE "${V}/src/android_game/vrapi/swapchains.cpp" APPEND PROPERTY OBJECT_DEPENDS
    "${POCKETXR_ROOT}/.cache/stage/compat-src/include/hle/vrapi/submit.h")
target_include_directories(venture_vrapi PRIVATE "${POCKETXR_ROOT}/.cache/stage/compat-src/include"
    "${CMAKE_CURRENT_SOURCE_DIR}" "${V}/src" "${rt}")
target_link_libraries(venture_vrapi PRIVATE venture_common openxr_loader OpenXR::headers GLESv3 EGL log dl)

# Venture's exception ABI bridge uses a private unwinder archive. Our NDK's
# linux-x86_64 compatibility symlink aliases linux-aarch64; choose the real host
# directory so the upstream glob does not find the same archive twice.
set(VENTURE_ANDROID_NDK "${ANDROID_NDK}")
file(READ "${V}/src/android_game/vrapi/LegacyAbi.cmake" legacy_abi)
if(IS_DIRECTORY "${ANDROID_NDK}/toolchains/llvm/prebuilt/linux-aarch64")
    string(REPLACE "prebuilt/*" "prebuilt/linux-aarch64" legacy_abi "${legacy_abi}")
endif()
string(REPLACE "\${CMAKE_CURRENT_LIST_DIR}" "${V}/src/android_game/vrapi" legacy_abi "${legacy_abi}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/LegacyAbi.cmake" "${legacy_abi}")
include("${CMAKE_CURRENT_BINARY_DIR}/LegacyAbi.cmake")
target_link_options(venture_vrapi PRIVATE -Wl,--no-undefined -Wl,--error-limit=0
    "-Wl,--version-script=${venture_vrapi_map}")
set_property(TARGET venture_vrapi APPEND PROPERTY LINK_DEPENDS "${venture_vrapi_map}")

# Platform SDK messages and handles run in the game's Bionic process. The
# initial phone provider reports unavailable account services through the real
# asynchronous ABI, so a missing Horizon service cannot abort in Meta's loader.
set(platform_generated "${CMAKE_CURRENT_BINARY_DIR}/platform")
set(platform_helpers "${POCKETXR_ROOT}/.cache/stage/platform-src/helpers.cpp")
file(GLOB platform_hle_sources CONFIGURE_DEPENDS "${rt}/hle/ovrplatform/*.cpp" "${rt}/hle/ovrplatform/*.inc")
add_custom_command(OUTPUT "${platform_generated}/exports.S" "${platform_generated}/export_names.inc" "${platform_helpers}"
    COMMAND Python3::Interpreter "${V}/tools/android/platform_exports.py" --repo "${V}"
        --asm "${platform_generated}/exports.S" --names "${platform_generated}/export_names.inc"
    COMMAND Python3::Interpreter "${POCKETXR_ROOT}/tools/build/prepare_platform_android.py"
    DEPENDS "${V}/tools/android/platform_exports.py" "${V}/tests/runtime/ovrplatform_coverage.txt"
        "${POCKETXR_ROOT}/tools/build/prepare_platform_android.py" ${platform_hle_sources}
    VERBATIM)
add_library(venture_platform_loader SHARED platform.cpp "${platform_helpers}"
    "${platform_generated}/exports.S" "${rt}/cpu/native_entry_a64.S"
    "${rt}/cpu/native_entry.cpp" "${rt}/cpu/stubs.cpp" "${rt}/cpu/guest_entry.cpp"
    "${V}/src/android_game/platform/memory.cpp" microphone.cpp
    "${rt}/hle/ovrplatform/hle.cpp" "${rt}/hle/ovrplatform/session.cpp"
    "${rt}/hle/ovrplatform/model.cpp" "${rt}/hle/ovrplatform/request_args.cpp"
    "${rt}/hle/ovrplatform/identity_iap.cpp" "${rt}/hle/ovrplatform/social.cpp"
    "${rt}/platform/posix/ovrplatform_locale.cpp")
set_target_properties(venture_platform_loader PROPERTIES OUTPUT_NAME ovrplatformloader
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_compile_definitions(venture_platform_loader PRIVATE VENTURE_PLATFORM_NATIVE_HOST)
target_include_directories(venture_platform_loader PRIVATE "${V}/src" "${rt}" "${platform_generated}")
target_link_libraries(venture_platform_loader PRIVATE venture_common log aaudio)
target_link_options(venture_platform_loader PRIVATE -Wl,--no-undefined -Wl,--exclude-libs,ALL
    "-Wl,--version-script=${V}/src/android_game/platform/exports.map")
set_property(TARGET venture_platform_loader APPEND PROPERTY LINK_DEPENDS "${V}/src/android_game/platform/exports.map")
add_executable(pocketxr_platform_probe "${POCKETXR_ROOT}/tools/android/platform_probe.cpp")
target_compile_options(pocketxr_platform_probe PRIVATE -Wall -Wextra -Werror)
target_link_libraries(pocketxr_platform_probe PRIVATE dl)

add_library(venture_vrintegration SHARED "${V}/src/android_game/vrapi/integration.cpp" "${rt}/hle/vrapi/integration.cpp")
set_target_properties(venture_vrintegration PROPERTIES OUTPUT_NAME vrintegrationloader
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(venture_vrintegration PRIVATE "${rt}" "${V}/src")
target_link_options(venture_vrintegration PRIVATE -Wl,--no-undefined -Wl,--exclude-libs,ALL)

set(POCKETXR_UNITY_PROXY_DIR "${POCKETXR_ROOT}/.cache/stage/unity-proxy")
if(EXISTS "${POCKETXR_UNITY_PROXY_DIR}/exports.S")
    add_library(pocketxr_unity_proxy SHARED unity_proxy.cpp "${POCKETXR_UNITY_PROXY_DIR}/exports.S")
    set_target_properties(pocketxr_unity_proxy PROPERTIES OUTPUT_NAME OculusXRPlugin
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    target_compile_options(pocketxr_unity_proxy PRIVATE -Wall -Wextra -Werror)
    target_include_directories(pocketxr_unity_proxy PRIVATE "${POCKETXR_UNITY_PROXY_DIR}")
    target_link_libraries(pocketxr_unity_proxy PRIVATE log dl)
    target_link_options(pocketxr_unity_proxy PRIVATE -Wl,--no-undefined -Wl,--exclude-libs,ALL
        "-Wl,--version-script=${POCKETXR_UNITY_PROXY_DIR}/exports.map")
    set_property(TARGET pocketxr_unity_proxy APPEND PROPERTY LINK_DEPENDS "${POCKETXR_UNITY_PROXY_DIR}/exports.map")
endif()
