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
    int encoder_backend; // 0 automatic, 1 MediaCodec, 2 experimental V4L2
};
void pocketxr_load_profile(const struct xrt_instance_info *);
bool pocketxr_use_surface_producer(void);
bool pocketxr_profile_headset(int width,int height,const char *model,int wivrn_decoders,struct pocketxr_stream_profile *preview);
void pocketxr_set_target_bitrate(int mbps);
void pocketxr_clear_profile(void);
struct pocketxr_stream_profile pocketxr_current_profile(void);
#ifdef __cplusplus
}
#endif
