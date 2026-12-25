// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../receiver/stereo_frames.h"
#include <array>
#include <cassert>
#include <iostream>
#include <memory>

namespace {
struct Image {
    struct { uint64_t frame_index; int64_t received_from_decoder; } feedback;
    struct { bool alpha; } view_info;
};
using Frame = std::shared_ptr<Image>;
using Frames = std::array<Frame, 3>;
struct Decoder {
    Frames latest_frames{};
    Frame frame(uint64_t id) const {
        auto image = latest_frames[id % latest_frames.size()];
        return image && image->feedback.frame_index == id ? image : nullptr;
    }
    void put(uint64_t id, int64_t time, bool alpha=false) {
        latest_frames[id % latest_frames.size()] = std::make_shared<Image>(Image{{id, time}, {alpha}});
    }
};
constexpr int64_t ms = 1'000'000;
}

int main() {
    std::array<Decoder, 3> rings{};
    Frames previous{};
    auto pair = [&](uint64_t id, int64_t at, bool alpha=false) {
        rings[0].put(id, at-ms, alpha);
        rings[1].put(id, at, alpha);
    };
    auto select = [&](int64_t now, uint64_t expected) {
        previous = pocketxr::take_stereo(rings, previous, now, 10*ms);
        assert(previous[0] && previous[1]);
        assert(previous[0]->feedback.frame_index == expected);
        assert(previous[1]->feedback.frame_index == expected);
        assert(!rings[0].frame(expected) && !rings[1].frame(expected));
    };
    rings[0].put(0, ms);
    rings[1].put(1, 2*ms);
    assert(!pocketxr::take_stereo(rings, previous, 3*ms, 10*ms)[0]);
    rings[1].put(0, 4*ms);
    select(5*ms, 0);
    // One eye can lap the entire ring. Reproject without mismatched views.
    for (unsigned i=2; i<=5; ++i) rings[0].put(i, i*10*ms);
    select(60*ms, 0);
    rings[1].put(5, 62*ms);
    select(62*ms, 5);
    pair(4, 65*ms);
    select(70*ms, 5);
    // A 10 FPS source is never held for another input.
    select(150*ms, 5);
    pair(6, 162*ms);
    select(162*ms, 6);
    // Two recent pairs can be displayed in order. Old backlogs are skipped.
    pair(7, 173*ms);
    pair(8, 181*ms);
    select(182*ms, 7);
    select(192*ms, 8);
    pair(9, 194*ms);
    pair(10, 210*ms);
    select(211*ms, 10);
    pair(11, 215*ms);
    pair(13, 222*ms);
    select(222*ms, 13);
    pair(14, 232*ms, true);
    select(234*ms, 13);
    rings[2].put(14, 235*ms, true);
    select(236*ms, 14);
    assert(previous[2] && previous[2]->feedback.frame_index == 14);
    rings = {};
    previous = {};
    pair(0, 240*ms);
    select(241*ms, 0);
    assert(!previous[2]);
    // The same burst can be measured under both policies. Low latency never
    // sacrifices stereo or falls back to the skipped pair on the next tick.
    using enum pocketxr::StereoPolicy;
    for (auto mode : {smooth, latest, late, smooth_wait}) {
        auto saved = previous;
        pair(1, 252*ms);
        pair(2, 260*ms);
        bool burst = false;
        previous = pocketxr::take_stereo(rings, saved, 261*ms, 10*ms, mode, &burst);
        assert(burst);
        auto id = (mode == smooth || mode == smooth_wait) ? 1u : 2u;
        assert(previous[0]->feedback.frame_index == id && previous[1]->feedback.frame_index == id);
        select(271*ms, 2);
        rings[0].put(3, 272*ms);
        assert(pocketxr::take_stereo(rings, previous, 273*ms, 10*ms, mode, &burst) == previous && !burst);
        previous = saved;
        rings = {};
    }
    for (auto mode : {smooth, latest, late, smooth_wait}) {
        assert(!pocketxr::selection_budget(10*ms,10*ms,0,mode));
        assert(!pocketxr::selection_budget(30*ms,0,0,mode));
        assert(!pocketxr::selection_budget(30*ms,21*ms,0,mode));
        assert(!pocketxr::selection_budget(14*ms,10*ms,4*ms,mode));
        const auto cap = mode == smooth_wait ? 2*ms : mode == late ? ms : 0;
        assert(pocketxr::selection_budget(17*ms,10*ms,ms,mode) == cap);
        assert(pocketxr::selection_budget(100*ms,10*ms,0,mode) == cap);
        assert(pocketxr::selection_budget(13*ms,10*ms,0,mode) == std::min(cap,ms));
    }
    using pocketxr::selection_policy;
    const auto check_comparisons = [](int64_t prediction, bool trial) {
        assert(selection_policy("compare", true, prediction) == (trial ? late : smooth));
        assert(selection_policy("compare_wait", true, prediction) == (trial ? smooth_wait : smooth));
        const auto policy = selection_policy("compare_latest", true, prediction);
        assert(policy == (trial ? latest : smooth));
        assert(!pocketxr::waits_for_pair(policy));
    };
    check_comparisons(2000*ms-1, false);
    check_comparisons(2000*ms, true);
    check_comparisons(4000*ms, true);
    check_comparisons(6000*ms-1, true);
    check_comparisons(6000*ms, false);
    check_comparisons(8000*ms, false);
    for (auto mode : {"", "smooth", "compare", "compare_wait", "compare_latest"})
        assert(selection_policy(mode, false, 2000*ms) == smooth);
    assert(selection_policy("latest", false, 2000*ms) == latest);
    assert(selection_policy("late", false, 2000*ms) == late);
    assert(selection_policy("smooth_wait", false, 2000*ms) == smooth_wait);
    for (unsigned flags=0; flags<64; ++flags)
        assert(pocketxr::reuse_projection(flags&1, flags&2, flags&4, flags&8, flags&16, flags&32)
               == (flags == 11));
    std::cout << "Receiver stereo pairing, burst and repeat handling passed\n";
}
