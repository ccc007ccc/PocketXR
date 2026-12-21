// PocketXR: synthetic Android Surface encoder diagnostic; run under timeout.
// This measures Surface submission -> compressed output, not VR game performance.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

#include "codec_probe.h"

using Clock = std::chrono::steady_clock;
static int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               Clock::now().time_since_epoch()).count();
}
static void start_binder_pool() {
    // A command-line process has no Java runtime to start Binder dispatch.
    // The codec input Surface relies on callbacks from its remote consumer.
    void* binder = dlopen("libbinder_ndk.so", RTLD_NOW | RTLD_LOCAL);
    if (!binder) throw std::runtime_error(std::string("libbinder_ndk: ") + dlerror());
    auto start = reinterpret_cast<void (*)()>(dlsym(binder, "ABinderProcess_startThreadPool"));
    if (!start) throw std::runtime_error("Binder thread-pool entry point unavailable");
    start();
    // Keep the library loaded while its threads are running.
    std::cerr << "Binder dispatch started\n";
}
static void media_ok(media_status_t status, const char* operation) {
    if (status != AMEDIA_OK)
        throw std::runtime_error(std::string(operation) + ": " + std::to_string(status));
}
static void egl_ok(bool ok, const char* operation) {
    if (!ok) throw std::runtime_error(std::string(operation) + ": EGL error " +
                                     std::to_string(eglGetError()));
}
static double percentile(std::vector<double> samples, double p) {
    if (samples.empty()) return -1;
    std::sort(samples.begin(), samples.end());
    return samples[static_cast<size_t>((samples.size() - 1) * p)];
}

struct Graphics {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    EGLConfig config{};
    PFNEGLPRESENTATIONTIMEANDROIDPROC presentation_time = nullptr;
    bool terminate_display = true;
    void init(bool gles3 = false) {
        display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        egl_ok(display != EGL_NO_DISPLAY, "eglGetDisplay");
        egl_ok(eglInitialize(display, nullptr, nullptr), "eglInitialize");
        const EGLint attributes[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_RENDERABLE_TYPE, gles3 ? EGL_OPENGL_ES3_BIT_KHR : EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8,
            EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_RECORDABLE_ANDROID, EGL_TRUE, EGL_NONE};
        EGLint count = 0;
        egl_ok(eglChooseConfig(display, attributes, &config, 1, &count) && count,
               "eglChooseConfig");
        const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, gles3 ? 3 : 2, EGL_NONE};
        context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
        egl_ok(context != EGL_NO_CONTEXT, "eglCreateContext");
        presentation_time = reinterpret_cast<PFNEGLPRESENTATIONTIMEANDROIDPROC>(
            eglGetProcAddress("eglPresentationTimeANDROID"));
        if (!presentation_time) throw std::runtime_error("eglPresentationTimeANDROID unavailable");
    }
    ~Graphics() {
        if (display == EGL_NO_DISPLAY) return;
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        if (terminate_display) eglTerminate(display);
    }
};

struct Encoder {
    Graphics& graphics;
    AMediaCodec* codec = nullptr;
    ANativeWindow* window = nullptr;
    EGLSurface surface = EGL_NO_SURFACE;
    bool started = false;
    std::atomic<bool> eos{false}, draining{false};
    std::thread output_thread;
    std::mutex submissions_mutex;
    std::string drain_error;
    std::string name;
    struct Submission { int64_t timestamp; int frame; };
    std::map<int64_t, Submission> submissions;
    std::vector<double> latency_ms;
    std::vector<double> steady_latency_ms;
    std::vector<double> swap_ms;
    std::atomic<int> completed_frame{-1};
    int64_t last_submission_ns=0;
    int64_t last_swap_ns=0, swap_total_ns=0, swap_max_ns=0;
    std::ofstream bitstream, packets;
    uint64_t captured_bytes = 0;
    int stream = 0, requested_fps = 0;
    const PocketXRCodecHooks* hooks = nullptr;
    bool diagnostic = false, av1 = false;
    int submitted = 0, output = 0, unmatched_pts = 0;
    int64_t bytes = 0;

    explicit Encoder(Graphics& g, int index, const PocketXRCodecHooks* observer)
        : graphics(g), stream(index), hooks(observer) {}
    void stop_drainer() {
        draining = false;
        if (output_thread.joinable()) output_thread.join();
    }
    ~Encoder() {
        stop_drainer();
        eglMakeCurrent(graphics.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (surface != EGL_NO_SURFACE) eglDestroySurface(graphics.display, surface);
        if (codec) {
            if (started) AMediaCodec_stop(codec);
            AMediaCodec_delete(codec);
        }
        if (window) ANativeWindow_release(window);
    }
    void init(const char* mime, int width, int height, int fps, const char* capture_directory = nullptr, int bitrate = 15000000, bool stereo = false, int keyframe_seconds = 1, const char *component = nullptr) {
        requested_fps = fps;
        av1 = std::string(mime)=="video/av01";
        if (const char* directory = capture_directory ? capture_directory : std::getenv("POCKETXR_CODEC_OUTPUT_DIR")) {
            const std::string base = std::string(directory) + (stereo?"/stereo":"/eye-" + std::to_string(stream));
            const std::string format(mime);
            bitstream.open(base + (format=="video/hevc" ? ".hevc" : format=="video/av01" ? ".obu" : ".h264"), std::ios::binary);
            packets.open(base + "-packets.jsonl");
            if (!bitstream || !packets) throw std::runtime_error("Cannot open codec capture files");
        }
        codec = component && *component ? AMediaCodec_createCodecByName(component) : AMediaCodec_createEncoderByType(mime);
        if (!codec) throw std::runtime_error(std::string("No encoder for ") + mime);
        char* codec_name = nullptr;
        media_ok(AMediaCodec_getName(codec, &codec_name), "AMediaCodec_getName");
        name = codec_name ? codec_name : "unknown";
        if (codec_name) AMediaCodec_releaseName(codec, codec_name);
        std::unique_ptr<AMediaFormat, decltype(&AMediaFormat_delete)> format(
            AMediaFormat_new(), AMediaFormat_delete);
        AMediaFormat_setString(format.get(), AMEDIAFORMAT_KEY_MIME, mime);
        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_WIDTH, width);
        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_HEIGHT, height);
        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_COLOR_FORMAT, 0x7f000789);
        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_BIT_RATE, bitrate);
        AMediaFormat_setInt32(format.get(), "color-standard", 1); // BT.709
        AMediaFormat_setInt32(format.get(), "color-range", 2); // limited video range
        AMediaFormat_setInt32(format.get(), "color-transfer", 3); // SDR video
        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_FRAME_RATE, fps);
        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, keyframe_seconds);
        AMediaFormat_setInt32(format.get(), "max-bframes", 0);
        AMediaFormat_setInt32(format.get(), "priority", 0);
        AMediaFormat_setInt32(format.get(), "bitrate-mode", 2);
        AMediaFormat_setInt32(format.get(), "latency", 0);
        media_ok(AMediaCodec_configure(codec, format.get(), nullptr, nullptr,
                                      AMEDIACODEC_CONFIGURE_FLAG_ENCODE), "configure");
        media_ok(AMediaCodec_createInputSurface(codec, &window), "createInputSurface");
        media_ok(AMediaCodec_start(codec), "start");
        started = true;
        // Consume output independently: eglSwapBuffers can block when the
        // codec's output queue fills, so draining on the producer thread stalls.
        draining = true;
        output_thread = std::thread([this] {
            try {
                while (draining) {
                    drain();
                }
            } catch (const std::exception& exception) {
                drain_error = exception.what();
                draining = false;
            }
        });
    }
    void bind_surface() {
        surface = eglCreateWindowSurface(graphics.display, graphics.config, window, nullptr);
        egl_ok(surface != EGL_NO_SURFACE, "eglCreateWindowSurface");
    }
    void render(int frame, int eye, int width, int height, const std::function<void(int)>& draw = {}, bool stereo = false) {
        if (frame == 0) std::cerr << "eye[" << eye << "]: binding Surface\n";
        egl_ok(eglMakeCurrent(graphics.display, surface, surface, graphics.context), "eglMakeCurrent");
        // The synthetic integrity probe requires every input. Leave its
        // Surface in blocking mode so a scheduler pause cannot drop a buffer.
        if (!diagnostic) egl_ok(eglSwapInterval(graphics.display, 0), "eglSwapInterval");
        if (frame == 0) std::cerr << "eye[" << eye << "]: drawing GLES\n";
        glViewport(0, 0, width, height);
        glDisable(GL_SCISSOR_TEST);
        if (draw) {
            if(stereo) {
                for(int view=0;view<2;++view) {
                    glViewport(view*width,0,width,height);
                    glEnable(GL_SCISSOR_TEST);glScissor(view*width,0,width,height);
                    draw(view);
                }
            } else draw(eye);
        } else {
        glClearColor(eye ? 0.08f : 0.22f, 0.12f, eye ? 0.22f : 0.08f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        const int cell = std::max(1, width / 8);
        glScissor((frame * 17) % (width - cell + 1), height / 3, cell, height / 3);
        glClearColor(0.8f, (frame % 72) / 72.0f, 0.3f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        }
        if (glGetError() != GL_NO_ERROR) throw std::runtime_error("GLES render failed");
    }
    void present(int frame,int eye) {
        // Use a microsecond-aligned timestamp so output PTS can be matched exactly.
        const int64_t timestamp = (now_ns() / 1000) * 1000;
        egl_ok(graphics.presentation_time(graphics.display, surface, timestamp), "presentationTime");
        register_input(frame,timestamp);
        if (frame == 0) std::cerr << "eye[" << eye << "]: swapping Surface\n";
        const auto swap_start=now_ns();
        egl_ok(eglSwapBuffers(graphics.display, surface), "eglSwapBuffers");
        record_swap(now_ns()-swap_start);
    }
    void register_input(int frame,int64_t timestamp) {
        last_submission_ns=timestamp;
        {
            std::lock_guard<std::mutex> lock(submissions_mutex);
            submissions[timestamp / 1000] = {timestamp, frame};
            // An encoder may drop input without ever returning that timestamp.
            if (submissions.size() > 512) submissions.erase(submissions.begin());
        }
    }
    void record_swap(int64_t elapsed) {
        last_swap_ns=elapsed;
        swap_total_ns+=last_swap_ns;
        swap_max_ns=std::max(swap_max_ns,last_swap_ns);
        if (diagnostic) swap_ms.push_back(last_swap_ns/1e6);
        ++submitted;
        if (diagnostic && (submitted == 2 || submitted % 72 == 0))
            std::cerr << "eye[" << stream << "]: submitted " << submitted << " frames\n";
    }
    void drain() {
        for (int iteration = 0; iteration < 128; ++iteration) {
            AMediaCodecBufferInfo info{};
            // Wait for output instead of waking every millisecond. Drain the ready batch immediately.
            const ssize_t index = AMediaCodec_dequeueOutputBuffer(codec, &info, iteration == 0 ? 10000 : 0);
            if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return;
            if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                std::unique_ptr<AMediaFormat, decltype(&AMediaFormat_delete)> format(
                    AMediaCodec_getOutputFormat(codec), AMediaFormat_delete);
                if (format) std::cerr << "Output format: " << AMediaFormat_toString(format.get()) << '\n';
                continue;
            }
            if (index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
            if (index < 0) throw std::runtime_error("dequeueOutputBuffer: " + std::to_string(index));
            const int64_t received = now_ns();
            int frame = -1;
            int64_t encode_begin = info.presentationTimeUs * 1000;
            if (info.size > 0 && !(info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG)) {
                ++output;
                bytes += info.size;
                std::lock_guard<std::mutex> lock(submissions_mutex);
                const auto it = submissions.find(info.presentationTimeUs);
                if (it != submissions.end()) {
                    const int64_t duration = received - it->second.timestamp;
                    const double latency = duration / 1e6;
                    if (diagnostic) latency_ms.push_back(latency);
                    frame = it->second.frame;
                    // With B frames disabled a newer PTS retires missing input
                    // as well. A lost Surface buffer must not consume a slot forever.
                    completed_frame.store(frame,std::memory_order_relaxed);
                    encode_begin = it->second.timestamp;
                    if (diagnostic && frame >= requested_fps) steady_latency_ms.push_back(latency);
                    submissions.erase(it);
                } else ++unmatched_pts;
            }
            if ((bitstream.is_open() || (hooks && hooks->encoded)) && info.size > 0) {
                size_t capacity = 0;
                uint8_t* buffer = AMediaCodec_getOutputBuffer(codec, index, &capacity);
                if (!buffer || info.offset < 0 || info.size < 0 ||
                    static_cast<size_t>(info.offset) > capacity ||
                    static_cast<size_t>(info.size) > capacity - static_cast<size_t>(info.offset))
                    throw std::runtime_error("Invalid encoded output buffer");
                // Android AV1 CSD can be an AV1CodecConfigurationRecord. Only
                // the optional configOBUs after its four-byte header belong in
                // the elementary stream. Raw OBU headers have bit 7 clear.
                if (av1 && (info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) &&
                    info.size>=4 && buffer[info.offset]==0x81) {
                    info.offset+=4;
                    info.size-=4;
                }
                if (info.size && bitstream.is_open()) {
                    bitstream.write(reinterpret_cast<const char*>(buffer + info.offset), info.size);
                    packets << "{\"frame\":" << frame << ",\"pts_us\":" << info.presentationTimeUs
                            << ",\"received_ns\":" << received << ",\"offset\":" << captured_bytes
                            << ",\"bytes\":" << info.size << ",\"flags\":" << info.flags << "}\n";
                    captured_bytes += info.size;
                    if (!bitstream || !packets) throw std::runtime_error("Codec capture write failed");
                }
                if (info.size && hooks && hooks->encoded)
                    hooks->encoded({stream, frame, info.presentationTimeUs, encode_begin, received,
                                    info.flags, buffer + info.offset, static_cast<size_t>(info.size)});
            }
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) eos = true;
            media_ok(AMediaCodec_releaseOutputBuffer(codec, index, false), "releaseOutputBuffer");
        }
    }
};

struct PocketXRSurfaceEncoder::Impl {
    Graphics graphics;
    std::vector<std::unique_ptr<Encoder>> encoders;
    bool external=false;
    int width, height;
    bool stereo;
    int per_stream_bps;
    bool finished = false, succeeded = false;
    Impl(int w, int h, int fps, const PocketXRCodecHooks* hooks, const char* directory, int bitrate,bool sbs,int keyframe,
         const char *mime,const char *component) : width(w), height(h),stereo(sbs),per_stream_bps(sbs?bitrate*2:bitrate) {
        // The compositor shares the process display with the application's EGL.
        graphics.terminate_display = false;
        graphics.init(true);
        for (int eye = 0; eye < (stereo?1:2); ++eye) {
            encoders.emplace_back(std::make_unique<Encoder>(graphics, eye, hooks));
            encoders.back()->init(mime, stereo?w*2:w, h, fps, directory, per_stream_bps,stereo,keyframe,component);
        }
        if (!stereo && hooks && hooks->connect_surfaces)
            external = hooks->connect_surfaces(encoders[0]->window, encoders[1]->window);
        if (!external) for (auto &encoder : encoders) encoder->bind_surface();
    }
    void detach() { eglMakeCurrent(graphics.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); }
};

PocketXRSurfaceEncoder::PocketXRSurfaceEncoder(int w, int h, int fps, const PocketXRCodecHooks* hooks,
                                             const char* directory, int bitrate,bool stereo,int keyframe,
                                             const char *mime,const char *component)
    : impl(std::make_unique<Impl>(w, h, fps, hooks, directory, bitrate,stereo,keyframe,mime,component)) {}
PocketXRSurfaceEncoder::~PocketXRSurfaceEncoder() { try { finish(); } catch (...) {} }
void PocketXRSurfaceEncoder::with_context(const std::function<void()>& operation) {
    auto& e = *impl->encoders[0];
    egl_ok(eglMakeCurrent(impl->graphics.display, e.surface, e.surface, impl->graphics.context), "encoder context");
    try { operation(); } catch (...) { impl->detach(); throw; }
    impl->detach();
}
void PocketXRSurfaceEncoder::submit(int frame, const std::function<void(int)>& draw) {
    if (impl->finished) throw std::runtime_error("Encoder already finished");
    try {
        for (int eye = 0; eye < static_cast<int>(impl->encoders.size()); ++eye) {
            auto& encoder = *impl->encoders[eye];
            if (!encoder.draining) throw std::runtime_error("Encoder output drainer stopped");
            encoder.render(frame, eye, impl->width, impl->height, draw,impl->stereo);
            encoder.present(frame, eye);
        }
    } catch (...) {
        // A draw or swap may have failed before the caller could fence its
        // source reads. Complete any queued reads before unwinding ownership.
        if (eglGetCurrentContext()==impl->graphics.context) glFinish();
        impl->detach();
        throw;
    }
    impl->detach();
}
int64_t PocketXRSurfaceEncoder::reserve_external(int frame) {
    if (!impl->external || impl->finished) throw std::runtime_error("No external codec surfaces");
    const int64_t timestamp = now_ns() / 1000 * 1000;
    for (auto &encoder : impl->encoders) encoder->register_input(frame,timestamp);
    return timestamp;
}
void PocketXRSurfaceEncoder::complete_external(const int64_t (&swap)[2]) {
    for (int eye=0;eye<2;++eye) impl->encoders[eye]->record_swap(swap[eye]);
}
bool PocketXRSurfaceEncoder::can_submit(int frame) const {
    const auto now=now_ns();
    for(const auto &e:impl->encoders) {
        if(!e->draining) throw std::runtime_error("Encoder output drainer stopped");
        if(!e->submitted) continue;
        const int completed=e->completed_frame.load(std::memory_order_relaxed);
        const int outstanding=completed<0 ? e->submitted : frame-1-completed;
        // Gate both eyes together. Permit occasional input on a stalled codec
        // so a lost output or a codec with deeper lookahead can make progress.
        if(outstanding>=3 && now-e->last_submission_ns<100'000'000) return false;
    }
    return true;
}
int64_t PocketXRSurfaceEncoder::swap_wait_ns(int stream) const {
    return impl->encoders.at(stream)->last_swap_ns;
}
bool PocketXRSurfaceEncoder::request_keyframe() {
    if (impl->finished) return false;
    std::unique_ptr<AMediaFormat,decltype(&AMediaFormat_delete)> parameters(AMediaFormat_new(),AMediaFormat_delete);
    if (!parameters) return false;
    AMediaFormat_setInt32(parameters.get(),"request-sync",0);
    bool ok=true;
    for (auto &encoder : impl->encoders)
        ok=(AMediaCodec_setParameters(encoder->codec,parameters.get())==AMEDIA_OK) && ok;
    return ok;
}
PocketXRSurfaceEncoder::RateUpdate PocketXRSurfaceEncoder::set_total_bitrate(int mbps) {
    if (impl->finished || mbps<10 || mbps>200) return RateUpdate::Rejected;
    const int target=mbps*(impl->stereo ? 1000000 : 500000);
    if (target==impl->per_stream_bps) return RateUpdate::Applied;
    std::unique_ptr<AMediaFormat,decltype(&AMediaFormat_delete)> params(AMediaFormat_new(),AMediaFormat_delete);
    if (!params) return RateUpdate::Rejected;
    auto set=[&](size_t index,int bps) {
        AMediaFormat_setInt32(params.get(),"video-bitrate",bps);
        return AMediaCodec_setParameters(impl->encoders[index]->codec,params.get())==AMEDIA_OK;
    };
    for (size_t i=0;i<impl->encoders.size();++i) {
        if (set(i,target)) continue;
        // Undo a partial update so the left and right encoders keep equal budgets.
        while (i>0) if (!set(--i,impl->per_stream_bps)) return RateUpdate::Inconsistent;
        return RateUpdate::Rejected;
    }
    impl->per_stream_bps=target;
    return RateUpdate::Applied;
}
bool PocketXRSurfaceEncoder::finish(bool disconnected) {
    if (impl->finished) return impl->succeeded;
    impl->finished = true;
    bool success = true;
    for (auto& encoder : impl->encoders)
        success = AMediaCodec_signalEndOfInputStream(encoder->codec) == AMEDIA_OK && success;
    // A dead external producer can leave one eye with a missing buffer. Do
    // not wait for the normal three-second EOS timeout on the render worker.
    auto deadline = Clock::now() + std::chrono::milliseconds(disconnected ? 50 : 3000);
    while (Clock::now() < deadline && !std::all_of(impl->encoders.begin(),impl->encoders.end(),[](const auto &e) {return e->eos.load();}))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    for (auto& encoder : impl->encoders) {
        encoder->stop_drainer();
        success = success && encoder->eos && encoder->drain_error.empty() && encoder->unmatched_pts == 0 &&
                  encoder->submitted == encoder->output;
    }
    impl->succeeded = success;
    return success;
}
PocketXRSurfaceEncoder::Statistics PocketXRSurfaceEncoder::statistics() const {
    Statistics stats{};
    for (int eye = 0; eye < static_cast<int>(impl->encoders.size()); ++eye) {
        const auto& e = *impl->encoders[eye];
        stats.submitted[eye] = e.submitted; stats.output[eye] = e.output;
        stats.unmatched[eye] = e.unmatched_pts; stats.eos[eye] = e.eos;
        stats.swap_total_ns[eye]=e.swap_total_ns; stats.swap_max_ns[eye]=e.swap_max_ns;
    }
    return stats;
}

int pocketxr_run_codec_probe(int argc, char** argv, bool initialize_binder, const PocketXRCodecHooks* hooks) {
    try {
        if (argc != 1 && argc != 7 && argc != 8) {
            std::cerr << "Usage: codec-probe [MIME WIDTH HEIGHT FPS SECONDS STREAMS [TOTAL_MBPS]]\n";
            return 2;
        }
        const char* mime = argc >= 7 ? argv[1] : "video/hevc";
        std::cerr << "codec-probe pid=" << getpid() << '\n';
        const int width = argc >= 7 ? std::stoi(argv[2]) : 1280;
        const int height = argc >= 7 ? std::stoi(argv[3]) : 1280;
        const int fps = argc >= 7 ? std::stoi(argv[4]) : 72;
        const int seconds = argc >= 7 ? std::stoi(argv[5]) : 6;
        const int streams = argc >= 7 ? std::stoi(argv[6]) : 2;
        if (width < 128 || width > 4096 || height < 128 || height > 4096 ||
            fps < 1 || fps > 120 || seconds < 1 || seconds > (hooks ? 300 : 30) || streams < 1 || streams > 2)
            throw std::runtime_error("Arguments out of bounded diagnostic range");
        const int mbps=argc==8 ? std::stoi(argv[7]) : 15*streams;
        if(mbps<10 || mbps>200) throw std::runtime_error("Total bitrate must be 10..200 Mbps");
        if (initialize_binder) start_binder_pool();
        Graphics graphics;
        graphics.init();
        std::vector<std::unique_ptr<Encoder>> encoders;
        for (int eye = 0; eye < streams; ++eye) {
            encoders.emplace_back(std::make_unique<Encoder>(graphics, eye, hooks));
            encoders.back()->diagnostic = true;
            encoders.back()->init(mime, width, height, fps, nullptr, mbps*1000000/streams);
            encoders.back()->bind_surface();
            std::cerr << "encoder[" << eye << "]=" << encoders.back()->name << '\n';
        }
        const auto begin = Clock::now();
        auto origin = begin;
        const auto period = std::chrono::nanoseconds(1000000000LL / fps);
        const int total_frames = fps * seconds;
        for (int frame = 0; frame < total_frames; ++frame) {
            const auto due = origin + period * frame;
            std::this_thread::sleep_until(due);
            // Preserve the real elapsed duration in the report. Don't submit
            // a burst of all missed deadlines after Android resumes the probe.
            const auto late = Clock::now() - due;
            if (late > period) origin += late;
            if (hooks && hooks->begin_frame && !hooks->begin_frame(frame)) break;
            for (int eye = 0; eye < streams; ++eye) {
                encoders[eye]->render(frame, eye, width, height);
                encoders[eye]->present(frame, eye);
            }
        }
        const double submission_seconds = std::chrono::duration<double>(Clock::now() - begin).count();
        std::cerr << "Input frames submitted; requesting EOS\n";
        for (auto& encoder : encoders)
            media_ok(AMediaCodec_signalEndOfInputStream(encoder->codec), "signalEndOfInputStream");
        const auto deadline = Clock::now() + std::chrono::seconds(3);
        while (Clock::now() < deadline) {
            bool complete = true;
            for (auto& encoder : encoders) {
                complete = complete && encoder->eos;
            }
            if (complete) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const double total_seconds = std::chrono::duration<double>(Clock::now() - begin).count();
        std::cerr << "Stopping output drainers\n";
        for (auto& encoder : encoders) encoder->stop_drainer();
        bool success = true;
        for (int eye = 0; eye < streams; ++eye) {
            const auto& encoder = *encoders[eye];
            if (!encoder.drain_error.empty()) std::cerr << encoder.drain_error << '\n';
            success = success && encoder.submitted == total_frames && encoder.drain_error.empty() && encoder.eos && encoder.output == encoder.submitted &&
                      encoder.unmatched_pts == 0;
            std::cout << "{\"eye\":" << eye << ",\"codec\":\"" << encoder.name
                << "\",\"mime\":\"" << mime << "\",\"width\":" << width
                << ",\"height\":" << height << ",\"requested_fps\":" << fps
                << ",\"total_bitrate_mbps\":" << mbps
                << ",\"submitted\":" << encoder.submitted << ",\"output\":" << encoder.output
                << ",\"unmatched_pts\":" << encoder.unmatched_pts << ",\"eos\":"
                << (encoder.eos ? "true" : "false") << ",\"submission_seconds\":" << submission_seconds
                << ",\"total_seconds\":" << total_seconds << ",\"output_fps_including_drain\":"
                << encoder.output / total_seconds << ",\"compressed_bytes\":" << encoder.bytes
                << ",\"submit_to_output_p50_ms\":" << percentile(encoder.latency_ms, 0.50)
                << ",\"submit_to_output_p95_ms\":" << percentile(encoder.latency_ms, 0.95)
                << ",\"submit_to_output_p99_ms\":" << percentile(encoder.latency_ms, 0.99)
                << ",\"steady_samples\":" << encoder.steady_latency_ms.size()
                << ",\"steady_p50_ms\":" << percentile(encoder.steady_latency_ms, 0.50)
                << ",\"steady_p95_ms\":" << percentile(encoder.steady_latency_ms, 0.95)
                << ",\"swap_p95_ms\":" << percentile(encoder.swap_ms, 0.95)
                << ",\"captured_bytes\":" << encoder.captured_bytes
                << "}\n";
            std::cout.flush();
        }
        return success ? 0 : 1;
    } catch (const std::exception& exception) {
        std::cerr << "codec-probe failed: " << exception.what() << '\n';
        return 1;
    }
}

#ifndef POCKETXR_CODEC_LIBRARY
int main(int argc, char** argv) {
    return pocketxr_run_codec_probe(argc, argv, true);
}
#endif
