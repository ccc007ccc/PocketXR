include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/wivrn_wire.cmake")
add_library(pocketxr_alvr_wire STATIC IMPORTED)
set_target_properties(pocketxr_alvr_wire PROPERTIES IMPORTED_LOCATION
    "${POCKETXR_ROOT}/.cache/build/alvr-rust/aarch64-linux-android/release/libpocketxr_alvr.a")
add_library(pocketxr_stream_backend STATIC "${POCKETXR_ROOT}/native/stream_backend.cpp")
target_compile_features(pocketxr_stream_backend PUBLIC cxx_std_23)
target_compile_options(pocketxr_stream_backend PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)
target_link_libraries(pocketxr_stream_backend PUBLIC pocketxr_stream_transport pocketxr_alvr_wire log dl m)
