// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>

// A private SOCK_SEQPACKET pair is passed through Binder once, alongside the
// codec surfaces. Only the first use of a slot carries a hardware buffer.
namespace pocketxr {
struct SurfaceFrame {
    int64_t timestamp = 0;
    float scale[4]{1,1,1,1}, bias[4]{};
    uint32_t alpha=0, straight=0;
    struct Eye {
        uint32_t slot = 0, upload = 0, layer = 0, flip = 0, srgb = 0;
        float x = 0, y = 0, w = 0, h = 0;
    } eyes[2];
};
struct SurfaceDone {
    int64_t timestamp = 0, swap[2]{}, wait = 0;
};
constexpr unsigned surface_slots = 16;
inline bool set_timeouts(int fd, int millis) {
    timeval tv{millis/1000, (millis%1000)*1000};
    return setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv)) == 0 &&
           setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv)) == 0;
}
template<class T> bool send_message(int fd, const T &value) {
    return TEMP_FAILURE_RETRY(send(fd,&value,sizeof(value),MSG_NOSIGNAL)) == sizeof(value);
}
template<class T> bool receive_message(int fd, T &value) {
    return TEMP_FAILURE_RETRY(recv(fd,&value,sizeof(value),MSG_TRUNC)) == sizeof(value);
}
}
