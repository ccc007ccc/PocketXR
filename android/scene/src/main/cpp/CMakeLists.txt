cmake_minimum_required(VERSION 3.28)
project(PocketXRScene LANGUAGES CXX)
get_filename_component(POCKETXR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
add_library(openxr_loader STATIC IMPORTED)
set_target_properties(openxr_loader PROPERTIES
    IMPORTED_LOCATION "${POCKETXR_ROOT}/.cache/build/runtime-android/openxr-sdk/src/loader/libopenxr_loader.a"
    INTERFACE_INCLUDE_DIRECTORIES "${POCKETXR_ROOT}/.cache/deps/openxr-sdk/include")
add_library(pocketxr_scene SHARED scene_jni.cpp)
target_include_directories(pocketxr_scene PRIVATE "${POCKETXR_ROOT}/.cache/deps/venture/src/runtime")
target_compile_features(pocketxr_scene PRIVATE cxx_std_17)
target_compile_definitions(pocketxr_scene PRIVATE XR_USE_PLATFORM_ANDROID XR_USE_GRAPHICS_API_OPENGL_ES XR_USE_TIMESPEC)
target_compile_options(pocketxr_scene PRIVATE -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers)
target_link_libraries(pocketxr_scene PRIVATE openxr_loader EGL GLESv3 android log dl)
