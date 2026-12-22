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

// MediaCodec backend used by the compositor. The caller supplies the actual
// application image drawing, on the encoder's GLES 3 context.
class PocketXRSurfaceEncoder {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    struct Statistics {
        int submitted[2], output[2], unmatched[2];
        bool eos[2];
        int64_t swap_total_ns[2], swap_max_ns[2];
    };
    PocketXRSurfaceEncoder(int width, int height, int fps, const PocketXRCodecHooks*,
                           const char* capture_directory = nullptr, int bitrate_per_eye = 15000000,
                           bool side_by_side = false, int keyframe_seconds = 1,
                           const char *mime = "video/hevc", const char *component = nullptr);
    ~PocketXRSurfaceEncoder();
    void submit(int frame, const std::function<void(int)>& draw);
    void with_context(const std::function<void()>& operation);
    // Register both timestamps before the external producer can queue either eye.
    int64_t reserve_external(int frame);
    void complete_external(const int64_t (&swap)[2]);
    // Called by the single producer, before reserving a wire frame number.
    bool can_submit(int frame) const;
    int64_t swap_wait_ns(int stream) const;
    bool request_keyframe(unsigned stream);
    // Call between frames on the producer thread. Both layouts take the total for two eyes.
    enum class RateUpdate { Applied, Rejected, Inconsistent };
    RateUpdate set_total_bitrate(int mbps);
    bool finish(bool disconnected=false);
    Statistics statistics() const; // Call after finish, when drain threads are joined.
};
