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
# Monado 8b259763 unlocks use_mutex twice when the last reader leaves.
# Generate a corrected copy for this build without changing the dependency.
set(swapchain_file "${POCKETXR_MONADO}/src/xrt/compositor/util/comp_swapchain.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${swapchain_file}")
file(READ "${swapchain_file}" swapchain_source)
string(REPLACE [=[		os_mutex_unlock(&sc->images[index].use_mutex);
		pthread_cond_broadcast]=] [=[		pthread_cond_broadcast]=] fixed_swapchain "${swapchain_source}")
if(fixed_swapchain STREQUAL swapchain_source)
    message(FATAL_ERROR "Check Monado image release against the pinned revision")
endif()
string(REPLACE "u_threading_stack_push(&sc->cscs->destroy_swapchains, sc);"
    "pocketxr_forget_foveation(sc->base.limited_unique_id.data);\n\tu_threading_stack_push(&sc->cscs->destroy_swapchains, sc);"
    fixed_swapchain "${fixed_swapchain}")
string(PREPEND fixed_swapchain "#include \"game_foveation.h\"\n")
target_include_directories(comp_util PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/comp_swapchain.c" CONTENT "@fixed_swapchain@" @ONLY)
# Extend the fake pacer at its owner thread without resetting frame IDs.
get_target_property(util_sources aux_util SOURCES)
list(REMOVE_ITEM util_sources u_pacing_compositor_fake.c)
set_property(TARGET aux_util PROPERTY SOURCES ${util_sources} "${CMAKE_CURRENT_SOURCE_DIR}/live_pacer.c")
get_target_property(comp_sources comp_util SOURCES)
list(REMOVE_ITEM comp_sources comp_swapchain.c)
set_property(TARGET comp_util PROPERTY SOURCES ${comp_sources} "${CMAKE_CURRENT_BINARY_DIR}/comp_swapchain.c")
# Only a submitted projection identifies an eye texture, its layer and its FOV.
# Keep UI quad swapchains and the Vulkan client out of the GLES extension path.
set(gl_client "${POCKETXR_MONADO}/src/xrt/compositor/client/comp_gl_client.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${gl_client}")
file(READ "${gl_client}" gl_source)
foreach(call xrt_comp_layer_projection xrt_comp_layer_projection_depth)
    if(NOT gl_source MATCHES "return ${call}\\(xcn, xdev, xscn,")
        message(FATAL_ERROR "Check Monado projection handoff for ${call}")
    endif()
    string(REPLACE "return ${call}(xcn, xdev, xscn,"
        "pocketxr_game_projection(xc, xsc, &d);\n\treturn ${call}(xcn, xdev, xscn,"
        gl_source "${gl_source}")
endforeach()
string(PREPEND gl_source "#include \"game_foveation.h\"\n")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/comp_gl_client.c" CONTENT "@gl_source@" @ONLY)
# Adreno shares texture parameters but enables the scaled bin path in the
# calling context only. Retain the app's binding to check it at submission.
set(egl_client "${POCKETXR_MONADO}/src/xrt/compositor/client/comp_egl_client.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${egl_client}")
file(READ "${egl_client}" egl_source)
string(REPLACE "xret = create_context(display, config, context,"
    "EGLContext app_context = context;\n\txret = create_context(display, config, context,"
    egl_source "${egl_source}")
string(REPLACE "*out_xc = &ceglc->base.base;"
    "*out_xc = &ceglc->base.base;\n\tpocketxr_foveation_context(*out_xc, app_context);"
    egl_source "${egl_source}")
string(REPLACE "client_gl_compositor_fini(&ceglc->base);"
    "pocketxr_foveation_context(xc, NULL);\n\tclient_gl_compositor_fini(&ceglc->base);"
    egl_source "${egl_source}")
string(PREPEND egl_source "#include \"game_foveation.h\"\n")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/comp_egl_client.c" CONTENT "@egl_source@" @ONLY)
get_target_property(client_sources comp_client SOURCES)
list(REMOVE_ITEM client_sources comp_gl_client.c comp_egl_client.c)
set_property(TARGET comp_client PROPERTY SOURCES ${client_sources}
    "${CMAKE_CURRENT_BINARY_DIR}/comp_gl_client.c" "${CMAKE_CURRENT_BINARY_DIR}/comp_egl_client.c")
target_include_directories(comp_client PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
# This pinned Android JNI header relies on an indirect <vector> include that
# newer libc++ no longer provides. Keep the compatibility fix local to it.
target_compile_options(aux_android PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include vector>")

include("${POCKETXR_ROOT}/native/stream_backend.cmake")
add_library(pocketxr_spaces STATIC spaces.cpp)
target_compile_features(pocketxr_spaces PUBLIC cxx_std_23)
target_link_libraries(pocketxr_spaces PUBLIC base PRIVATE log)
target_compile_options(pocketxr_spaces PRIVATE -Wall -Wextra -Werror)
add_library(pocketxr_openxr SHARED instance.cpp encoder_selection.cpp render.cpp game_foveation.cpp v4l2_encoder.cpp surface_client.cpp preview.cpp phone_panel.cpp transport.cpp audio.cpp profile.cpp pocketxr_compositor.c app_pacing.cpp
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

add_executable(pocketxr_input_probe input_probe.cpp)
target_compile_features(pocketxr_input_probe PRIVATE cxx_std_23)
target_compile_options(pocketxr_input_probe PRIVATE -Wall -Wextra -Werror)
target_link_libraries(pocketxr_input_probe PRIVATE pocketxr_spaces pocketxr_wivrn_wire aux_math aux_os)
