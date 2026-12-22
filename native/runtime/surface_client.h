// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "surface_channel.h"
#include <jni.h>
#include <android/native_window.h>
#include <cstdint>

class PocketXRSurfaceEncoder;
struct comp_layer;
namespace pocketxr {
bool launch_v4l2_helper(int pipe);
// One outstanding pair, sent directly from the render worker. The registered
// Android application owns the two EGL window surfaces, never the codecs.
class SurfaceClient {
    int fd = -1;
    jobject client = nullptr;
    struct Slot { uint64_t chain = 0; uint32_t index = 0; } slots[surface_slots];
    unsigned next = 0;
public:
    SurfaceClient() = default;
    SurfaceClient(const SurfaceClient &) = delete;
    SurfaceClient &operator=(const SurfaceClient &) = delete;
    ~SurfaceClient();
    bool connect(ANativeWindow *left, ANativeWindow *right);
    bool submit(PocketXRSurfaceEncoder &encoder, int frame, const comp_layer *projection, int64_t &wait);
};
}
