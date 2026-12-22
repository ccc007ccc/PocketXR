#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

struct ANativeWindow;

struct PocketXRCodecPacket {
    int eye;
    int frame;
    int64_t pts_us;
    int64_t encode_begin_ns;
    int64_t encode_end_ns;
    uint32_t flags;
    const uint8_t* data;
    size_t bytes;
};

struct PocketXRCodecHooks {
    // Called on the render thread after pacing, before either eye is drawn.
    std::function<bool(int)> begin_frame;
    // Called on an output thread. Copy bytes before returning; never block
    // on network I/O while the codec's output buffer is still held.
    std::function<void(const PocketXRCodecPacket&)> encoded;
    // Optional external producer. Called once before any EGL surface is bound.
    std::function<bool(ANativeWindow*,ANativeWindow*)> connect_surfaces;
};

// The Android APK already has Binder dispatch from its Java runtime.
int pocketxr_run_codec_probe(int argc, char** argv, bool initialize_binder,
                            const PocketXRCodecHooks* hooks = nullptr);

// The compositor uses one encoder per session, on its own GLES context.
class PocketXRVideoEncoder {
public:
    virtual ~PocketXRVideoEncoder() = default;
    struct Statistics {
        int submitted[2], output[2], unmatched[2];
        bool eos[2];
        int64_t swap_total_ns[2], swap_max_ns[2];
    };
    enum class RateUpdate { Applied, Rejected, Inconsistent };
    virtual void submit(int frame, const std::function<void(int)>& draw) = 0;
    virtual void with_context(const std::function<void()>& operation) = 0;
    virtual bool can_submit(int frame) const = 0;
    virtual int64_t swap_wait_ns(int stream) const = 0;
    virtual bool request_keyframe(unsigned stream) = 0;
    virtual RateUpdate set_total_bitrate(int mbps) = 0;
    virtual bool finish(bool disconnected=false) = 0;
    virtual Statistics statistics() const = 0;
};

class PocketXRSurfaceEncoder final : public PocketXRVideoEncoder {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    PocketXRSurfaceEncoder(int width, int height, int fps, const PocketXRCodecHooks*,
                           const char* capture_directory = nullptr, int bitrate_per_eye = 15000000,
                           bool side_by_side = false, int keyframe_seconds = 1,
                           const char *mime = "video/hevc", const char *component = nullptr);
    ~PocketXRSurfaceEncoder() override;
    void submit(int frame, const std::function<void(int)>& draw) override;
    void with_context(const std::function<void()>& operation) override;
    // Register both timestamps before the external producer can queue either eye.
    int64_t reserve_external(int frame);
    void complete_external(const int64_t (&swap)[2]);
    // Called by the single producer, before reserving a wire frame number.
    bool can_submit(int frame) const override;
    int64_t swap_wait_ns(int stream) const override;
    bool request_keyframe(unsigned stream) override;
    // Call between frames on the producer thread. Both layouts take the total for two eyes.
    RateUpdate set_total_bitrate(int mbps) override;
    bool finish(bool disconnected=false) override;
    Statistics statistics() const override; // Call after finish, when drain threads are joined.
};
