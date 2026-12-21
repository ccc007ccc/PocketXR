// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../stream_metrics.h"
#include <algorithm>
#include <cstdint>

namespace pocketxr {
// WiVRn counts each eye separately. Compare feedback to delivered video
// cadence so a slow application does not bias automatic protocol selection.
inline bool congested_link(const PocketXRStreamMetrics &m,const PocketXRStreamMetrics &prev,
                           int hz,uint64_t elapsed,unsigned streams) {
    if(m.video_sent<=prev.video_sent || hz<=0) return false;
    const uint64_t period=1'000'000'000/hz;
    const uint64_t cadence=std::max(period,elapsed*streams/(m.video_sent-prev.video_sent));
    return m.queue_drops>prev.queue_drops || m.loss_events>prev.loss_events ||
           m.queue_ns>cadence || m.send_ns>cadence ||
           (m.frame_interval_ns>cadence+cadence/2 && (m.network_ns>period || m.decode_ns>cadence));
}
}
