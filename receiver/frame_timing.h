// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "stereo_frames.h"
#include <android/log.h>
#include <sys/system_properties.h>
#include <cinttypes>
#include <string>

namespace pocketxr {
inline std::string diagnostic_property(const char *name)
{
    char value[PROP_VALUE_MAX]{};
    __system_property_get(name, value);
    return value;
}
inline const std::string &selection_mode()
{
    static const auto mode = diagnostic_property("debug.pocketxr.pick");
    return mode;
}

inline bool may_wait_for_pair()
{
    const auto &mode = selection_mode();
    return mode == "late" || mode == "smooth_wait" || mode == "compare" || mode == "compare_wait";
}

// CPU timestamps use the OpenXR clock. The Vulkan interval becomes available
// after the next fence wait. Join by prediction since video ids may repeat.
struct FrameTiming {
    bool enabled = diagnostic_property("debug.pocketxr.trace") == "1";
    StereoPolicy policy = StereoPolicy::smooth;
    void choose_policy(int64_t prediction)
    {
        waited = false;
        policy = selection_policy(selection_mode(), enabled, prediction);
    }
    int64_t wait_start{}, wait_end{}, begin_start{}, begin_end{}, select_start{}, select_end{};
    int64_t acquire{}, wait_image{}, image_ready{}, submit{}, submitted{}, end_start{}, end_done{};
    bool burst{}, waited{};
    void report(int64_t prediction, int64_t period, uint64_t frame, bool repeat, bool reuse, bool blur) const
    {
        if (!enabled) return;
        __android_log_print(ANDROID_LOG_INFO, "PocketXRFrame",
            "xr %" PRId64 " %" PRId64 " %" PRIu64 " %d %d %d %d"
            " %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64
            " %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 " %d %d",
            prediction, period, frame, int(policy), burst, repeat, reuse,
            wait_start, wait_end, begin_start, begin_end, select_start, select_end,
            reuse ? 0 : acquire, reuse ? 0 : wait_image, reuse ? 0 : image_ready,
            reuse ? 0 : submit, reuse ? 0 : submitted, end_start, end_done, waited, blur);
    }
    void post(int64_t prediction, int64_t send_begin, int64_t send_end,
              int64_t actions_begin, int64_t actions_end) const
    {
        // A skipped or failed send has no complete interval.
        __android_log_print(ANDROID_LOG_INFO, "PocketXRFrame",
            "post %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64,
            prediction, send_end ? send_begin : 0, send_end, actions_begin, actions_end);
    }
    void gpu(int64_t prediction, int64_t start, int64_t end, float seconds) const
    {
        if (enabled && prediction)
            __android_log_print(ANDROID_LOG_INFO, "PocketXRFrame",
                "gpu %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64,
                prediction, start, end, int64_t(seconds * 1e9));
    }
};
inline thread_local FrameTiming timing;
}
