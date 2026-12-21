// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace pocketxr {
// Stable settings IDs and capability bits shared with VideoCodecs.java.
enum class Codec { Auto=0, HEVC=1, AVC=2, AV1=4 };
constexpr int bit(Codec codec) { return static_cast<int>(codec); }
constexpr Codec choose_codec(int preference,int encoders,int decoders) {
    const int common=encoders & decoders;
    if((preference==1 || preference==2 || preference==4) && (common & preference))
        return static_cast<Codec>(preference);
    // Keep the proven low-latency path on phones that support it.
    for(auto codec:{Codec::HEVC,Codec::AV1,Codec::AVC})
        if(common & bit(codec)) return codec;
    return Codec::Auto; // No common format. Do not announce an unusable stream.
}
struct VideoEncoder {
    Codec codec=Codec::HEVC;
    std::string name;
    const char *mime() const {
        switch(codec) {
            case Codec::AV1: return "video/av01";
            case Codec::AVC: return "video/avc";
            case Codec::HEVC: return "video/hevc";
            default: return nullptr;
        }
    }
};
}
