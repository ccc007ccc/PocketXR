include_guard(GLOBAL)
get_filename_component(POCKETXR_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(POCKETXR_DEPS "${POCKETXR_ROOT}/.cache/deps")
set(WIVRN_SOURCE "${POCKETXR_DEPS}/wivrn")
add_library(pocketxr_wivrn_wire STATIC
    "${WIVRN_SOURCE}/common/crypto.cpp"
    "${WIVRN_SOURCE}/common/secrets.cpp"
    "${WIVRN_SOURCE}/common/smp.cpp"
    "${WIVRN_SOURCE}/common/wivrn_sockets.cpp")
target_include_directories(pocketxr_wivrn_wire SYSTEM PUBLIC
    "${WIVRN_SOURCE}/common" "${WIVRN_SOURCE}/external"
    "${POCKETXR_DEPS}/boost-pfr/include" "${POCKETXR_DEPS}/openxr-sdk/include"
    "${POCKETXR_DEPS}/openssl-android/include")
target_compile_options(pocketxr_wivrn_wire PUBLIC -fconstexpr-steps=20000000)
target_compile_features(pocketxr_wivrn_wire PUBLIC cxx_std_23)
target_link_libraries(pocketxr_wivrn_wire PUBLIC "${POCKETXR_DEPS}/openssl-android/lib/libcrypto.a" dl)

add_library(pocketxr_stream_transport STATIC "${POCKETXR_ROOT}/native/stream_server.cpp")
target_compile_definitions(pocketxr_stream_transport PRIVATE POCKETXR_STREAM_LIBRARY)
target_include_directories(pocketxr_stream_transport PUBLIC "${POCKETXR_ROOT}/native" "${POCKETXR_ROOT}/tools/android")
target_compile_features(pocketxr_stream_transport PRIVATE cxx_std_23)
target_compile_options(pocketxr_stream_transport PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)
target_link_libraries(pocketxr_stream_transport PUBLIC pocketxr_wivrn_wire log)
