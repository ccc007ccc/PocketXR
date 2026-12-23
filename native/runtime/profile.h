// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
struct xrt_instance_info;
struct pocketxr_stream_profile {
    int eye_width,eye_height,refresh_hz,total_bitrate_mbps; // Encoded size per eye.
    int render_scale_percent,reference_width,reference_height;
    int backend,video_codec;
    char headset_address[64];
    char headset_model[128];
    int video_queue,keyframe_seconds,haptic_percent,stick_deadzone;
    int game_audio,headset_mic,transport_tcp,phone_preview;
    int render_width,render_height; // Recommended OpenXR / VrApi application size per eye.
    int stream_limit_percent,wivrn_decoders; // 100 for panel, 250 for headset-side scaling.
    int encoder_backend; // 0 automatic, 1 MediaCodec, 2 experimental V4L2
    int game_foveation; // 0 off, 1 low, 2 medium, 3 high, 4 high top
    int auto_bitrate_cap; // 0 selects the saved manual rate.
    int auto_bitrate_goal;
    int grip_offset_mm; // Local +Z towards the wrist.
};
void pocketxr_load_profile(const struct xrt_instance_info *);
bool pocketxr_use_surface_producer(void);
bool pocketxr_use_cached_display(void);
bool pocketxr_profile_headset(int width,int height,const char *model,int wivrn_decoders,struct pocketxr_stream_profile *preview);
int pocketxr_refresh_hz(void);
void pocketxr_clear_profile(void);
struct pocketxr_stream_profile pocketxr_current_profile(void);
struct pocketxr_stream_profile pocketxr_display_profile(void);
#ifdef __cplusplus
}
#include "resolution.h"
namespace pocketxr {
struct VideoSettings {
    int limit,hz,codec,encoder,interval;
    bool operator==(const VideoSettings &) const = default;
};
inline VideoSettings video_settings(const pocketxr_stream_profile &p) {
    return {p.stream_limit_percent,p.refresh_hz,p.video_codec,p.encoder_backend,p.keyframe_seconds};
}
// The telemetry worker records intent. Only the render thread can commit a
// decoder change, at a boundary between two stereo submissions.
void update_live(const pocketxr_stream_profile &settings);
VideoSettings requested_video();
bool resolve_video(pocketxr_stream_profile &candidate,const VideoSettings &settings,EyeSize source);
void commit_video(const pocketxr_stream_profile &candidate);
}
#endif
