// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace pocketxr {
enum class StereoPolicy { smooth, latest, late, smooth_wait };

inline bool waits_for_pair(StereoPolicy policy)
{
    return policy == StereoPolicy::late || policy == StereoPolicy::smooth_wait;
}

// Use the OpenXR prediction clock, not arrivals or the number of new pairs.
// Otherwise the policy that drops more frames gets a longer test interval.
inline StereoPolicy comparison_policy(int64_t prediction, StereoPolicy trial = StereoPolicy::late)
{
    const auto block = (prediction / 2'000'000'000) % 4;
    return block == 1 || block == 2 ? trial : StereoPolicy::smooth;
}

inline StereoPolicy selection_policy(std::string_view mode, bool trace_enabled, int64_t prediction)
{
    if (trace_enabled) {
        if (mode == "compare") return comparison_policy(prediction);
        if (mode == "compare_wait") return comparison_policy(prediction, StereoPolicy::smooth_wait);
        // Isolate burst handling with no pending-eye wait in either arm.
        if (mode == "compare_latest") return comparison_policy(prediction, StereoPolicy::latest);
    }
    if (mode == "smooth_wait") return StereoPolicy::smooth_wait;
    if (mode == "late") return StereoPolicy::late;
    if (mode == "latest") return StereoPolicy::latest;
    return StereoPolicy::smooth;
}

// Only wait on a repeat. Leave a full refresh plus CPU/GPU headroom for
// submission and cap the wait even if the prediction jumps after a pause.
inline int64_t selection_budget(int64_t lead, int64_t period, int64_t last_cost, StereoPolicy policy)
{
    if (!waits_for_pair(policy) || period < 8'000'000 || period > 20'000'000 || lead <= period) return 0;
    const auto margin = std::clamp<int64_t>(last_cost, 2'000'000, period);
    // Longer waits caused the runtime to predict an additional refresh.
    const auto cap = policy == StereoPolicy::smooth_wait ? 2'000'000 : period / 10;
    return std::clamp<int64_t>(lead - period - margin, 0, cap);
}

// Keep a second pair for the next refresh only when two consecutive pairs
// arrived together. Never sleep or hold a lone frame waiting for another.
template<class Decoders, class Frames>
Frames take_stereo(Decoders &decoders, const Frames &previous, int64_t now, int64_t period,
                   StereoPolicy policy = StereoPolicy::smooth, bool *could_smooth = nullptr)
{
    if (could_smooth) *could_smooth = false;
    Frames latest{}, prior{};
    for (const auto &left : decoders[0].latest_frames) {
        if (!left) continue;
        const auto id = left->feedback.frame_index;
        if (previous[0] && id <= previous[0]->feedback.frame_index) continue;
        auto right = decoders[1].frame(id);
        if (!right || left->view_info.alpha != right->view_info.alpha) continue;
        auto alpha = left->view_info.alpha ? decoders[2].frame(id) : nullptr;
        if (left->view_info.alpha && !alpha) continue;
        if (!latest[0] || id > latest[0]->feedback.frame_index) {
            prior = latest;
            latest = {left, right, alpha};
        } else if (!prior[0] || id > prior[0]->feedback.frame_index) {
            prior = {left, right, alpha};
        }
    }
    if (!latest[0]) return previous;
    auto recent = [now](const Frames &pair, int64_t budget) {
        auto ready = std::max(pair[0]->feedback.received_from_decoder, pair[1]->feedback.received_from_decoder);
        return ready > 0 && now >= ready && now - ready <= budget;
    };
    const bool smooth = previous[0] && prior[0] && period > 0 && period <= 20'000'000 &&
        !latest[2] && !prior[2] && latest[0]->feedback.frame_index - prior[0]->feedback.frame_index == 1 &&
        prior[0]->feedback.frame_index - previous[0]->feedback.frame_index == 1 &&
        recent(latest, period / 3) && recent(prior, period + period / 5);
    if (could_smooth) *could_smooth = smooth;
    const bool preserve_burst = policy == StereoPolicy::smooth || policy == StereoPolicy::smooth_wait;
    const auto &selected = smooth && preserve_burst ? prior : latest;

    // Transfer ownership to the render thread under frames_mutex. The decoder
    // cannot evict these images while the renderer updates their feedback.
    const auto id = selected[0]->feedback.frame_index;
    for (unsigned i = 0; i < selected.size(); ++i) {
        if (!selected[i]) continue;
        auto &ring = decoders[i].latest_frames;
        ring[id % ring.size()].reset();
    }
    return selected;
}

inline bool reuse_projection(bool previously_drawn, bool same_swapchain, bool alpha,
                             bool hidden, bool dimmed, bool meta_foveation)
{
    return previously_drawn && same_swapchain && !alpha && hidden && !dimmed && !meta_foveation;
}
}
