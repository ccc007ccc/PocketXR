// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../stream_metrics.h"
#include <algorithm>

namespace pocketxr {
// Targets are the combined bitrate of both eyes. The UI always retains its
// manual setting. New connections start at the user's preferred rate.
class AutoBitrate {
    int target=0, pressure=0, clear=0, preferred=0, saturated=0, light=0;
    void reset_samples() { clear=pressure=saturated=light=0; }
public:
    int update(int limit, int goal, int manual, int hz, unsigned streams, uint64_t elapsed_ns,
               const PocketXRStreamMetrics &prev, const PocketXRStreamMetrics &now,
               bool continuous, int rejected, int actual, int measured_kbps) {
        if (!limit) {
            *this={};
            return manual;
        }
        limit=std::clamp(limit,10,200);
        goal=std::clamp(goal,10,limit);
        if (!continuous || !target || preferred!=goal || now.video_sent<prev.video_sent ||
            now.feedback_packets<prev.feedback_packets) {
            reset_samples();
            preferred=goal;
            return target=goal;
        }
        if (target>limit) {
            reset_samples();
            return target=limit;
        }
        if (rejected==target && actual>=10) {
            // Avoid retrying a rejected target on every telemetry sample.
            reset_samples();
            return target=std::min(limit,actual);
        }
        const auto sent=now.video_sent-prev.video_sent;
        if (!sent || !streams || hz<1 || elapsed_ns<500'000'000 || elapsed_ns>2'000'000'000 ||
            now.feedback_packets==prev.feedback_packets) {
            reset_samples();
            return target;
        }
        // Low game fps and headset repeats do not signal congestion. Allow
        // extra delivery time for large, infrequent frames, bounded at 25 ms.
        const uint64_t period=1'000'000'000/hz;
        const auto budget=std::clamp<uint64_t>(elapsed_ns*streams/sent,period,std::max<uint64_t>(period,25'000'000));
        const auto losses=now.loss_events-std::min(now.loss_events,prev.loss_events);
        const auto drops=now.queue_drops-std::min(now.queue_drops,prev.queue_drops);
        const bool burst=losses>=2 || drops>=2;
        const bool loaded=losses || drops || now.queue_ns>budget/2 || now.send_ns>budget ||
            now.network_ns>budget*3/2 || now.decode_ns>budget*3/2;
        if (loaded) {
            clear=saturated=light=0;
            if (burst || ++pressure>=2) {
                target=std::max(10,target*(burst?75:85)/100);
                pressure=0;
            }
        } else {
            pressure=0;
            if (!now.network_ns || now.network_ns>budget || now.queue_ns>budget/4 || now.decode_ns>budget) {
                reset_samples();
            } else if (target<goal) {
                if (++clear>=3) {
                    target=std::min(goal,target+std::max(2,target/10));
                    reset_samples();
                }
            } else {
                // Only probe above the preferred rate when the encoder
                // actually uses its current budget for several seconds.
                saturated=measured_kbps>=target*900 ? saturated+1 : 0;
                light=measured_kbps<target*700 ? light+1 : 0;
                if (saturated>=4 || light>=4) {
                    if (saturated>=4) target=std::min(limit,target+std::max(2,target/20));
                    else target=std::max(goal,target-target/10);
                    reset_samples();
                }
            }
        }
        return target;
    }
};
}
