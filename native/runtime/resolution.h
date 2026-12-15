// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace pocketxr {
constexpr int eye_pixels(int base, int percent) {
    // Round to the nearest pixel, then round odd sides up for YUV 4:2:0.
    return ((base * percent + 50) / 100 + 1) & ~1;
}

// Shared by the settings preview, cached profile and headset negotiation.
// Keep the XR view at the requested size. Only the final compositor viewport
// shrinks to fit both independent HEVC encoders or a single side-by-side one.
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
} // namespace pocketxr
