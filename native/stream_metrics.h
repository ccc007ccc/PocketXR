// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

// Also used by the ALVR C ABI. Counters restart on connection. Timings are
// smoothed nanoseconds, zero when unavailable. Depth is per video stream.
struct PocketXRStreamMetrics {
    uint64_t queue_drops, queue_depth, video_sent, feedback_packets, loss_events;
    uint64_t queue_ns, send_ns, network_ns, decode_ns, decoder_queue_ns;
    uint64_t render_ns, vsync_ns, pipeline_ns, frame_interval_ns, rtt_ns;
    uint64_t stereo_displays;
};
