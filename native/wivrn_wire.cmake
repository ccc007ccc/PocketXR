include_guard(GLOBAL)
get_filename_component(POCKETXR_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(POCKETXR_DEPS "${POCKETXR_ROOT}/.cache/deps")
set(WIVRN_SOURCE "${POCKETXR_DEPS}/wivrn")
# The pinned UDP helper treats a short sendmmsg as success. Continue with
# the unsent datagrams while the serialized spans are still valid.
set(wire_socket "${WIVRN_SOURCE}/common/wivrn_sockets.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${wire_socket}")
file(READ "${wire_socket}" wire_source)
string(REPLACE [=[	// sendmmsg may not send all messages, just consider them as lost for UDP
	if (sendmmsg(fd, mmsgs.data(), mmsgs.size(), 0) < 0)
		throw std::system_error{errno, std::generic_category()};]=]
    [=[	for (size_t pos = 0; pos < mmsgs.size();) {
		int n = sendmmsg(fd, mmsgs.data() + pos, mmsgs.size() - pos, 0);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) throw std::system_error{n ? errno : EIO, std::generic_category()};
		pos += n;
	}]=] patched_wire "${wire_source}")
if(patched_wire STREQUAL wire_source)
    message(FATAL_ERROR "Check WiVRn UDP batching against the pinned revision")
endif()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/wivrn_sockets.cpp" CONTENT "@patched_wire@" @ONLY)
add_library(pocketxr_wivrn_wire STATIC
    "${WIVRN_SOURCE}/common/crypto.cpp"
    "${WIVRN_SOURCE}/common/secrets.cpp"
    "${WIVRN_SOURCE}/common/smp.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/wivrn_sockets.cpp")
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
