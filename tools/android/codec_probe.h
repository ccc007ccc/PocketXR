#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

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
    struct Statistics { int submitted[2], output[2], unmatched[2]; bool eos[2]; };
    PocketXRSurfaceEncoder(int width, int height, int fps, const PocketXRCodecHooks*,
                           const char* capture_directory = nullptr, int bitrate_per_eye = 15000000,
                           bool side_by_side = false, int keyframe_seconds = 1);
    ~PocketXRSurfaceEncoder();
    void submit(int frame, const std::function<void(int)>& draw);
    void with_context(const std::function<void()>& operation);
    bool request_keyframe();
    // Call between frames on the producer thread. Both layouts take the total for two eyes.
    enum class RateUpdate { Applied, Rejected, Inconsistent };
    RateUpdate set_total_bitrate(int mbps);
    bool finish();
    Statistics statistics() const; // Call after finish, when drain threads are joined.
};
