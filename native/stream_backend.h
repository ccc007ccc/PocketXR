// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "codec_probe.h"
#include "stream_metrics.h"
#include "video_codec.h"
#include <mutex>
#include <openxr/openxr.h>
#include <array>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

// 0-2 remain available to isolated protocol diagnostics. The console uses
// PocketXR or Auto (PocketXR and all three compatibility clients).
enum class PocketXRProtocol { WiVRn=0, ALVR=1, ALXR=2, Auto=3, PocketXR=4 };
enum class PocketXRVideoLayout { IndependentEyes, SideBySide };
enum class PocketXRInputId : uint32_t {
    LeftTrigger,RightTrigger,LeftSqueeze,RightSqueeze,LeftStickX,LeftStickY,
    RightStickX,RightStickY,LeftStickClick,RightStickClick,A,B,X,Y,Menu
};
struct PocketXRPose {
    XrPosef pose{{0,0,0,1},{0,0,0}};
    XrVector3f linear_velocity{},angular_velocity{};
    uint32_t flags=0; // valid/tracked orientation & position, then velocity: bits 0..5
};
struct PocketXRTracking {
    int64_t timestamp_ns=0;
    uint64_t source_timestamp_ns=0;
    PocketXRPose head,grip[2],aim[2];
    XrPosef eyes[2]{{{0,0,0,1},{-.0315f,0,0}},{{0,0,0,1},{.0315f,0,0}}};
    XrFovf fov[2]{{-.85f,.85f,.85f,-.85f},{-.85f,.85f,.85f,-.85f}};
};
struct PocketXRInput {
    PocketXRInputId id;
    float value;
    int64_t timestamp_ns;
};
struct PocketXRHeadsetInfo {
    std::string model;
    uint32_t eye_width=0,eye_height=0,microphone_rate=0;
    std::vector<float> refresh_rates;
    int wivrn_decoders=0; // Zero for the packed HEVC backends.
    pocketxr::VideoEncoder encoder;
};
struct PocketXRFrameViews {
    int64_t display_time_ns=0;
    uint64_t source_timestamp_ns=0;
    XrPosef pose[2]{};
    XrFovf fov[2]{};
    uint16_t eye_width=0,eye_height=0;
};
struct PocketXRBackendCallbacks {
    std::function<void(const PocketXRTracking &)> tracking;
    std::function<void(std::span<const PocketXRInput>)> inputs;
    std::function<bool(int64_t)> recenter;
    std::function<void(bool)> connection;
    // Timestamp is a monotonically ordered source stamp, used to reject stale PCM.
    std::function<void(std::span<const uint8_t>,int64_t)> microphone;
    std::function<void(uint16_t &,uint16_t &,float &,PocketXRHeadsetInfo &)> configure_video;
    std::function<void(const PocketXRHeadsetInfo &)> commit_video;
};
struct PocketXRBackendConfig {
    std::string state_directory,journal_directory,headset_address,headset_model,pairing_pin;
    uint16_t eye_width=1548,eye_height=1656;
    float refresh_hz=72;
    int total_bitrate_mbps=30;
    int video_queue=2;
    bool game_audio=true,headset_mic=true,transport_tcp=false;
    bool operator==(const PocketXRBackendConfig &) const = default;
};
class PocketXRStreamBackend {
    mutable std::mutex encoder_mutex;
    pocketxr::VideoEncoder negotiated;
protected:
    void set_video_encoder(const pocketxr::VideoEncoder &encoder) {
        std::lock_guard lock(encoder_mutex);
        negotiated=encoder;
    }
public:
    virtual pocketxr::VideoEncoder video_encoder() const {
        std::lock_guard lock(encoder_mutex);
        return negotiated;
    }
    virtual ~PocketXRStreamBackend()=default;
    virtual std::string name() const=0;
    virtual std::string pin() const=0;
    virtual bool connected() const=0;
    virtual uint64_t generation() const=0;
    virtual PocketXRVideoLayout video_layout() const=0;
    virtual bool begin_frame(int,const PocketXRFrameViews &)=0;
    virtual void encoded(const PocketXRCodecPacket &)=0;
    virtual bool haptic(int,int64_t,float,float)=0;
    virtual void notification(std::string) {}
    virtual bool speaker(std::span<const uint8_t>,int64_t)=0;
    virtual bool microphone(bool)=0;
    // Bit i requests a sync frame for encoder i. Packed stereo uses bit 0.
    virtual unsigned take_keyframe_request()=0;
    // Discarded encoded pictures since this connection began (one per eye for WiVRn).
    virtual uint64_t video_drops() const=0;
    virtual PocketXRStreamMetrics metrics() const=0;
    virtual void set_video_queue(unsigned limit)=0;
    virtual bool reconfigure_video(const pocketxr::VideoEncoder &,uint16_t,uint16_t,int) { return false; }
    virtual void enable_audio(bool,bool) {}
    virtual void set_enabled(bool)=0;
    virtual std::string statistics() const=0;
    virtual void stop()=0;
};
std::shared_ptr<PocketXRStreamBackend> pocketxr_create_backend(
    PocketXRProtocol,const PocketXRBackendConfig &,PocketXRBackendCallbacks);
