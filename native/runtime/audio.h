// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include "stream_backend.h"
struct xrt_instance_info;
int pocketxr_open_audio_pipe(const xrt_instance_info *info);
void pocketxr_start_audio(const xrt_instance_info *info,const std::shared_ptr<PocketXRStreamBackend> &stream);
void pocketxr_stop_audio();
void pocketxr_audio_settings(bool speaker,bool mic);
void pocketxr_audio_connection(bool connected);
void pocketxr_audio_microphone(std::span<const uint8_t> pcm,int64_t timestamp);
std::string pocketxr_audio_statistics();
extern "C" {
bool pocketxr_microphone_start();
void pocketxr_microphone_stop();
std::size_t pocketxr_microphone_available();
std::size_t pocketxr_microphone_read_float(float *output,std::size_t count);
std::size_t pocketxr_microphone_read_pcm16(std::int16_t *output,std::size_t count);
}
