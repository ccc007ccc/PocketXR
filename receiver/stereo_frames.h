// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace pocketxr {
// Keep a second pair for the next refresh only when two consecutive pairs
// arrived together. Never sleep or hold a lone frame waiting for another.
template<class Decoders, class Frames>
Frames take_stereo(Decoders &decoders, const Frames &previous, int64_t now, int64_t period)
{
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
    const auto &selected = smooth ? prior : latest;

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
