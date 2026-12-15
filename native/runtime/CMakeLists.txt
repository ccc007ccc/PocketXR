cmake_minimum_required(VERSION 3.28)
project(PocketXRRuntime VERSION 25.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
get_filename_component(POCKETXR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(POCKETXR_MONADO "${POCKETXR_ROOT}/.cache/deps/monado")

# Build the Android OpenXR and image-sharing substrate. The null compositor is
# only a source of reusable allocation/lifetime code; it is not our renderer.
include("${POCKETXR_MONADO}/cmake/MonadoSetOptions.cmake")
monado_set_options(
    ENABLE XRT_HAVE_VULKAN XRT_HAVE_OPENGLES XRT_HAVE_EGL
           XRT_MODULE_AUX_RENDER XRT_MODULE_AUX_SHADERS
           XRT_MODULE_COMPOSITOR XRT_MODULE_COMPOSITOR_CLIENT
           XRT_MODULE_COMPOSITOR_UTIL XRT_MODULE_COMPOSITOR_NULL
           XRT_MODULE_COMPOSITOR_MULTI XRT_MODULE_OPENXR_STATE_TRACKER
           XRT_FEATURE_AHARDWARE_BUFFER
    KEEP_SET OPENXR_FEATURES)
set(XRT_MODULE_AUX_HTC OFF)
set(XRT_BUILD_SAMPLES OFF)
set(XRT_ANDROID_PACKAGE "org.pocketxr")
set(GIT_DESC "8b259763fdd23c46592fd4cdd30b4eea997d4b70-pocketxr")
add_subdirectory("${POCKETXR_MONADO}" monado EXCLUDE_FROM_ALL)
# This pinned Android JNI header relies on an indirect <vector> include that
# newer libc++ no longer provides. Keep the compatibility fix local to it.
target_compile_options(aux_android PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include vector>")

include("${POCKETXR_ROOT}/native/stream_backend.cmake")
add_library(pocketxr_spaces STATIC spaces.cpp)
target_compile_features(pocketxr_spaces PUBLIC cxx_std_23)
target_link_libraries(pocketxr_spaces PUBLIC base PRIVATE log)
target_compile_options(pocketxr_spaces PRIVATE -Wall -Wextra -Werror)
add_library(pocketxr_openxr SHARED instance.cpp render.cpp preview.cpp phone_panel.cpp transport.cpp audio.cpp profile.cpp pocketxr_compositor.c app_pacing.cpp
    "${POCKETXR_ROOT}/tools/android/codec_probe.cpp")
target_compile_features(pocketxr_openxr PRIVATE cxx_std_23)
target_compile_definitions(pocketxr_openxr PRIVATE POCKETXR_CODEC_LIBRARY)
target_include_directories(pocketxr_openxr PRIVATE "${POCKETXR_ROOT}/tools/android" "${POCKETXR_ROOT}/native")
target_link_libraries(pocketxr_openxr PRIVATE pocketxr_spaces pocketxr_stream_backend st_oxr comp_client comp_util comp_multi
    base aux_android xrt-external-jni-wrap xrt-external-jnipp aux_math aux_vk aux_os aux_util mediandk EGL GLESv3 android log dl)
# JNI methods and jnipp thread-local destructors can outlive xrDestroyInstance.
# The Android loader still closes its handle normally; keep their code mapped
# until process exit so a Java worker can safely return after runtime teardown.
target_link_options(pocketxr_openxr PRIVATE -u xrNegotiateLoaderRuntimeInterface
    -Wl,--no-undefined -Wl,-z,nodelete)

# Build the unmodified Khronos Android loader for the independent sample app.
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
set(BUILD_LOADER ON CACHE BOOL "" FORCE)
set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
set(BUILD_WITH_SYSTEM_JSONCPP OFF CACHE BOOL "" FORCE)
add_subdirectory("${POCKETXR_ROOT}/.cache/deps/openxr-sdk" openxr-sdk EXCLUDE_FROM_ALL)

add_executable(pocketxr_recenter_probe recenter_probe.cpp)
target_compile_features(pocketxr_recenter_probe PRIVATE cxx_std_23)
target_compile_options(pocketxr_recenter_probe PRIVATE -Wall -Wextra -Werror)
target_link_libraries(pocketxr_recenter_probe PRIVATE pocketxr_spaces aux_math aux_os OpenXR::headers)
