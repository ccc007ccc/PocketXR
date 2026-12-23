// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "codec_probe.h"
#include "stream_metrics.h"
#include "video_codec.h"
#include "wivrn_packets.h"
#include <functional>
#include <memory>
#include <string>

struct PocketXRRemoteCallbacks {
    enum class Receivers { PocketXR, WiVRn, Both };
    Receivers receivers=Receivers::WiVRn;
    // Timestamps in these packets are in the headset's clock. Subtract offset
    // to obtain the server's CLOCK_MONOTONIC domain.
    std::function<void(const wivrn::from_headset::tracking &, int64_t offset)> tracking;
    std::function<void(const wivrn::from_headset::hand_tracking &, int64_t offset)> hand;
    std::function<void(const wivrn::from_headset::inputs &, int64_t offset)> inputs;
    // A single flagged packet can arrive before valid tracking or system
    // creation. Retry with the same headset request ID until it is handled.
    std::function<bool(int64_t request_id)> recenter;
    std::function<void(bool)> connection;
    std::function<void(const wivrn::audio_data &,int64_t offset)> microphone;
    bool speaker=false, allow_mic=true;
    size_t video_queue=3;
    uint16_t eye_width=1280,eye_height=1280;
    float refresh_hz=72;
    std::function<pocketxr::Codec(uint16_t &,uint16_t &,float &,
        const wivrn::from_headset::headset_info_packet &,int decoders)> configure_video;
    std::string journal_directory;
};

// A phone-side listener. It never launches or closes an application on Quest.
// The original WiVRn client connects manually; disconnected peers can reconnect.
class PocketXRStream {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    using Views = wivrn::to_headset::video_stream_data_shard::view_info_t;
    PocketXRStream(const std::string &state_directory, PocketXRRemoteCallbacks callbacks,
                   const std::string &pairing_pin = {});
    ~PocketXRStream();
    const std::string &pin() const;
    bool connected() const;
    bool pocketxr_receiver() const;
    uint64_t generation() const;
    // Use the application's actual submitted poses/FOV. display_time is in the
    // server's clock; the transport converts it for the client's reprojection.
    bool begin_frame(int index, const Views &views);
    void encoded(const PocketXRCodecPacket &packet);
    bool haptic(int hand, int64_t duration_ns, float frequency, float amplitude);
    void notification(std::string message);
    bool speaker(std::span<const uint8_t> pcm,int64_t timestamp_ns);
    bool microphone(bool enabled);
    unsigned take_keyframe_request();
    uint64_t video_drops() const;
    PocketXRStreamMetrics metrics() const;
    std::string statistics() const;
    void set_video_queue(unsigned limit);
    bool reconfigure_video(pocketxr::Codec,uint16_t width,uint16_t height,int hz);
    void enable_audio(bool speaker,bool microphone);
    void set_enabled(bool enabled);
    void stop();
};
