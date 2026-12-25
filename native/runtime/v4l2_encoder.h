// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "codec_probe.h"
#include "profile.h"
#include <array>
#include <stdexcept>
#include <string>

namespace pocketxr {
struct EncoderDisconnected : std::runtime_error { using std::runtime_error::runtime_error; };
class V4L2VideoEncoder : public PocketXRVideoEncoder {
public:
    struct Projection {
        unsigned texture, slice;
        bool array, flip, gamma, alpha=false, straight=false;
        std::array<float,4> rect{0,0,1,1}, scale{1,1,1,1}, bias{};
    };
    // Only one projection over a black clear. With multiple layers or a
    // preview the compositor must still render into the RGBA framebuffer.
    virtual bool accepts_projection() const=0;
    virtual bool projection(const Projection &source)=0;
};
std::unique_ptr<V4L2VideoEncoder> create_v4l2_encoder(const pocketxr_stream_profile &profile,
    const PocketXRCodecHooks &hooks,const std::string &directory,bool hevc);
}
