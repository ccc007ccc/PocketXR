// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace pocketxr {
constexpr int eye_pixels(int base, int percent) {
    // Round to the nearest pixel, then round odd sides up for YUV 4:2:0.
    return ((base * percent + 50) / 100 + 1) & ~1;
}

// Shared by the settings preview, cached profile and headset negotiation.
// Keep the XR view at the requested size. Only the final compositor viewport
// shrinks to fit both independent encoders or a single side-by-side one.
constexpr int video_scale(int width, int height, int render_percent, int hz) {
    if (render_percent < 50 || render_percent > 250 ||
        width < 640 || height < 640 || width > 16384 || height > 16384 ||
        (hz != 72 && hz != 80 && hz != 90 && hz != 120)) return 0;
    if (eye_pixels(width, render_percent) > 8192 || eye_pixels(height, render_percent) > 8192) return 0;

    // Stereo throughput budget verified on the SM8750 at all four rates.
    // At 90 Hz 6192x3312 starts, but 6604x3534 fails at MediaCodec.start().
    constexpr long long stereo_pixels_per_second = 1'850'000'000;
    for (int scale = render_percent; scale > 0; --scale) {
        const int w = eye_pixels(width, scale), h = eye_pixels(height, scale);
        if (w < 640 || h < 640) break;
        if (w <= 4096 && h <= 4096 && 2LL * w * h * hz <= stereo_pixels_per_second) return scale;
    }
    return 0;
}

struct EyeSize {
    int width{},height{};
    constexpr bool operator==(EyeSize other) const { return width==other.width && height==other.height; }
    constexpr bool operator!=(EyeSize other) const { return !(*this==other); }
};

// Debounce only game-driven viewport changes. The compositor may receive
// repeated frames or skip submissions, so frame counts are not a clock.
class StableSource {
    EyeSize current{},pending{};
    int64_t since_ns=0;
public:
    EyeSize size() const { return current; }
    void observe(EyeSize next,int64_t now_ns) {
        if(next.width<640 || next.height<640 || next==current) {
            pending={};
            return;
        }
        if(next!=pending) { pending=next; since_ns=now_ns; }
        if(!current.width || now_ns-since_ns>=300'000'000) {
            current=next;
            pending={};
        }
    }
};

// A stream limit is relative to the panel, not a multiplier on the game.
// The submitted viewport may be smaller than the XR recommendation.
constexpr EyeSize stream_size(int width,int height,int render_percent,int limit,int hz,EyeSize source) {
    if(limit<50 || limit>250 || render_percent<50 || render_percent>250) return {};
    const int scale=video_scale(width,height,std::min(render_percent,limit),hz);
    if(!scale) return {};
    return {std::min(eye_pixels(width,scale),source.width & ~1),
            std::min(eye_pixels(height,scale),source.height & ~1)};
}
} // namespace pocketxr
