// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "runtime_bridge.h"
#include "codec_probe.h"
#include "stream_backend.h"
struct xrt_instance_info;
struct comp_layer_accum;
void pocketxr_start_stream(const xrt_instance_info *info);
void pocketxr_stop_stream(bool allow_probe_handoff=false);
void pocketxr_finish_probe(bool resume);
void pocketxr_encoder_backend(int backend);
void pocketxr_video_rejected(bool rejected);
bool pocketxr_change_stream(const pocketxr::VideoEncoder &,int width,int height,int hz);
void pocketxr_encoder_bitrate(int active,int rejected);
void pocketxr_note_submit(int64_t swap_ns,int64_t fence_wait_ns);
void pocketxr_note_skipped_frame();
uint64_t pocketxr_broker_replies();
bool pocketxr_stream_frame(int index, const comp_layer_accum &layers,const pocketxr_tracking &state);
void pocketxr_stream_encoded(const PocketXRCodecPacket &packet);
void pocketxr_note_projection(bool fresh);
void pocketxr_note_source(int width,int height);
uint64_t pocketxr_stream_generation();
bool pocketxr_stream_connected();
PocketXRVideoLayout pocketxr_stream_layout();
pocketxr::VideoEncoder pocketxr_video_encoder();
std::string pocketxr_stream_name();
unsigned pocketxr_stream_keyframe_requested();
xrt_result_t pocketxr_stream_haptic(int hand, int64_t duration, float frequency, float amplitude);
