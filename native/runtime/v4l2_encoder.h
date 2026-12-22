// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "codec_probe.h"
#include "profile.h"
#include <stdexcept>
#include <string>

namespace pocketxr {
struct EncoderDisconnected : std::runtime_error { using std::runtime_error::runtime_error; };
std::unique_ptr<PocketXRVideoEncoder> create_v4l2_encoder(const pocketxr_stream_profile &profile,
    const PocketXRCodecHooks &hooks,const std::string &directory,bool hevc);
}
