// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime_bridge.h"
#include "source_timing.h"
#include "keyframes.h"
#include "transport.h"
#include "profile.h"
#include "preview.h"
#include "layer_program.h"
#include "surface_client.h"
#include "codec_probe.h"
#include "v4l2_encoder.h"
#include "encoder_selection.h"
#include "util/comp_layer_accum.h"
#include "util/comp_swapchain.h"
#include "math/m_api.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <stdexcept>
#include <sstream>
#include <thread>
#include <vector>

namespace {
using Clock=std::chrono::steady_clock;
int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}
void require(bool valid, const char *message) { if (!valid) throw std::runtime_error(message); }

// A swapchain reference keeps the Vulkan allocation alive. Its image-use
// count also prevents xrWaitSwapchainImage from returning a writable image
// while the encoder's GLES context is sampling it.
struct SourceFrame {
    struct Image {
        xrt_swapchain *chain=nullptr;
        uint32_t index=0;
        ~Image() {
            if(!chain) return;
            xrt_swapchain_dec_image_use(chain,index);
            xrt_swapchain_reference(&chain,nullptr);
        }
    };
    std::array<Image,2*XRT_MAX_LAYERS> images{};
    comp_layer_accum layers{};
    uint64_t generation=0;
    int64_t queued_ns=0;
    pocketxr::SelectedSource timing;
    pocketxr::LatchSample latch;
    SourceFrame(const SourceFrame &)=delete;
    SourceFrame &operator=(const SourceFrame &)=delete;
    explicit SourceFrame(const comp_layer_accum &source) {
        generation=pocketxr_stream_generation();
        queued_ns=now_ns();
        timing=pocketxr::source_latch.take(source.data.frame_id);
        latch=pocketxr::latch_trial.result(source.data.frame_id);
        layers.data=source.data;
        size_t count=0;
        auto hold=[&](xrt_swapchain *chain,uint32_t index) {
            require(chain && index<chain->image_count,"Invalid source image");
            for(size_t i=0;i<count;++i)
                if(images[i].chain==chain && images[i].index==index) return;
            auto &image=images[count++];
            image.index=index;
            require(xrt_swapchain_inc_image_use(chain,index)==XRT_SUCCESS,"Cannot retain source image");
            xrt_swapchain_reference(&image.chain,chain);
        };
        require(source.layer_count<=XRT_MAX_LAYERS,"Too many layers");
        for(uint32_t i=0;i<source.layer_count;++i) {
            const auto &layer=source.layers[i];
            const auto &d=layer.data;
            if(d.type==XRT_LAYER_QUAD) hold(layer.sc_array[0],d.quad.sub.image_index);
            else if(d.type==XRT_LAYER_CYLINDER) hold(layer.sc_array[0],d.cylinder.sub.image_index);
            else if(d.type==XRT_LAYER_EQUIRECT2) hold(layer.sc_array[0],d.equirect2.sub.image_index);
            else if(d.type==XRT_LAYER_EQUIRECT1) hold(layer.sc_array[0],d.equirect1.sub.image_index);
            else {
                require(d.type==XRT_LAYER_PROJECTION || d.type==XRT_LAYER_PROJECTION_DEPTH,
                        "Unsupported compositor layer type");
                for(int eye=0;eye<2;++eye) {
                    auto &v=d.type==XRT_LAYER_PROJECTION ? d.proj.v[eye] : d.depth.v[eye];
                    hold(layer.sc_array[eye],v.sub.image_index);
                }
            }
            layers.layers[layers.layer_count++]=layer;
        }
    }
};

// Place the fence after the last source read, before the final Surface
// swap. The swap flushes it and often overlaps the entire GPU read.
struct SourceFence {
    EGLDisplay display=EGL_NO_DISPLAY;
    EGLSync sync=EGL_NO_SYNC;
    int64_t wait_ns=0;
    void insert() {
        display=eglGetCurrentDisplay();
        sync=eglCreateSync(display,EGL_SYNC_FENCE,nullptr);
        if(sync==EGL_NO_SYNC) {
            eglGetError();
            const auto start=now_ns();
            glFinish();
            wait_ns=now_ns()-start;
        }
    }
    void wait(PocketXRVideoEncoder &encoder) {
        if(sync==EGL_NO_SYNC) return;
        const auto start=now_ns();
        if(eglClientWaitSync(display,sync,0,EGL_FOREVER)!=EGL_CONDITION_SATISFIED)
            encoder.with_context([]{glFinish();});
        wait_ns=now_ns()-start;
    }
    ~SourceFence() { if(sync!=EGL_NO_SYNC) eglDestroySync(display,sync); }
};
using pocketxr::LayerProgram;
using pocketxr::program;
struct Texture { GLuint name; EGLImageKHR image; GLenum target; AHardwareBuffer *buffer; uint64_t used; GLint format; };

class Renderer {
    PocketXRCodecHooks hooks;
    std::unique_ptr<PhonePreview> preview;
    PreviewPacing preview_pacing;
    pocketxr::Keyframes keyframes;
    std::unique_ptr<PocketXRVideoEncoder> encoder;
    bool v4l2=false, v4l2_failed=false, reserved=false;
    int requested_backend=0;
    pocketxr::VideoSettings last_request{};
    pocketxr::StableSource source;
    pocketxr::EyeSize last_source{};
    int active_codec=0,limit_percent=0,keyframe_seconds=0;
    uint64_t request_generation=0;
    const char *encoder_name() const { return v4l2?"v4l2":"mediacodec"; }
    std::unique_ptr<pocketxr::SurfaceClient> producer;
    bool local_only=false;
    int64_t last_producer_failure_ns=0;
    uint64_t retry_after_reply=0;
    std::map<std::pair<uint64_t,uint32_t>, Texture> textures;
    LayerProgram programs[4]{};
    uint64_t frames = 0, projection_frames = 0, fresh_frames = 0, trailing_repeats = 0;
    int64_t previous_source = 0;
    int64_t last_single_projection=0, last_submission_ns=0;
    uint64_t coalesced=0, codec_busy=0;
    bool source_regressed = false;
    uint64_t stream_generation = 0;
    std::string directory, summary_directory;
    std::ofstream journal, latch_journal;
    bool failed = false;
    PocketXRVideoLayout layout=PocketXRVideoLayout::IndependentEyes;
    int eye_width=0,eye_height=0,refresh_hz=0,bitrate_mbps=0,rejected_mbps=0;
    std::string backend_name,segment_directory;
    uint64_t segment_first_frame=0;
    std::vector<std::string> segments;
    bool encoders_completed=true;
    PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC get_buffer = nullptr;
    PFNEGLCREATEIMAGEKHRPROC create_image = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC destroy_image = nullptr;
    using ImageStorage = void (*)(GLenum, GLeglImageOES, const GLint *);
    ImageStorage image_storage = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_texture = nullptr;

    void delete_texture(Texture &t) {
        glDeleteTextures(1, &t.name); destroy_image(eglGetCurrentDisplay(), t.image); AHardwareBuffer_release(t.buffer);
    }
    Texture &texture(xrt_swapchain *swapchain, uint32_t index) {
        auto *sc = reinterpret_cast<struct comp_swapchain *>(swapchain);
        require(index < sc->vkic.image_count, "Invalid submitted image index");
        // Monado assigns process-unique swapchain IDs. Avoid exporting the
        // same Vulkan allocation again for each eye and repeated projection.
        auto key=std::pair{sc->base.limited_unique_id.data,index};
        auto existing=textures.find(key);
        if(existing!=textures.end()) {existing->second.used=frames;return existing->second;}
        AHardwareBuffer *buffer = nullptr;
        VkMemoryGetAndroidHardwareBufferInfoANDROID info{VK_STRUCTURE_TYPE_MEMORY_GET_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
        info.memory = sc->vkic.images[index].memory;
        require(sc->vk->vkGetMemoryAndroidHardwareBufferANDROID(sc->vk->device, &info, &buffer) == VK_SUCCESS,
                "Cannot export submitted AHardwareBuffer");
        AHardwareBuffer_Desc desc{}; AHardwareBuffer_describe(buffer, &desc);
        GLenum target = desc.layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
        EGLint attributes[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
        EGLImageKHR image = create_image(eglGetCurrentDisplay(), EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, get_buffer(buffer), attributes);
        if (image == EGL_NO_IMAGE_KHR) { AHardwareBuffer_release(buffer); throw std::runtime_error("AHardwareBuffer EGL import failed"); }
        GLuint name = 0; glGenTextures(1, &name); glBindTexture(target, name);
        if (image_storage) image_storage(target, image, nullptr);
        else { require(target == GL_TEXTURE_2D && image_texture, "Driver lacks array image import"); image_texture(target, image); }
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        GLint format=0;
        glGetTexLevelParameteriv(target,0,GL_TEXTURE_INTERNAL_FORMAT,&format);
        require(glGetError() == GL_NO_ERROR, "Submitted AHardwareBuffer texture setup failed");
        __android_log_print(ANDROID_LOG_INFO,"PocketXRColor","Imported image: source=%ux%u Vulkan format=%d GLES format=0x%x",
            sc->vkic.info.width,sc->vkic.info.height,sc->vkic.info.format,format);
        auto [entry, inserted] = textures.emplace(key, Texture{name, image, target, buffer, frames,format});
        (void)inserted; return entry->second;
    }
    static bool needs_gamma(xrt_swapchain *sc, const Texture &tex) {
        // Native AHardwareBuffer imports can expose an sRGB swapchain as a
        // plain RGBA texture. Avoid applying sRGB twice in either shader.
        const auto format=reinterpret_cast<struct comp_swapchain *>(sc)->vkic.info.format;
        const bool srgb=format==VK_FORMAT_R8G8B8A8_SRGB || format==VK_FORMAT_B8G8R8A8_SRGB;
        return !srgb || tex.format==GL_SRGB8_ALPHA8;
    }
    void draw_image(xrt_swapchain *sc, const xrt_sub_image &sub, const xrt_layer_data &data,
                    const std::array<float, 16> &corners, const xrt_layer_projection_view_data *view=nullptr) {
        auto &tex = texture(sc, sub.image_index);
        const bool array=tex.target==GL_TEXTURE_2D_ARRAY;
        auto &p = programs[(view ? 2 : 0) + int(array)];
        if(!p.id) p=program(array,true);
        glUseProgram(p.id);
        if(view) {
            constexpr float pi=std::numbers::pi_v<float>;
            float radius,angle=2*pi,bottom=-pi/2,top=pi/2;
            xrt_pose pose;
            xrt_vec2 scale{1,1},bias{};
            if(data.type==XRT_LAYER_CYLINDER) {
                const auto &layer=data.cylinder;
                pose=layer.pose; radius=layer.radius; angle=layer.central_angle;
                top=0.5f*angle/layer.aspect_ratio; bottom=-top;
            } else if(data.type==XRT_LAYER_EQUIRECT2) {
                const auto &layer=data.equirect2;
                pose=layer.pose; radius=layer.radius; angle=layer.central_horizontal_angle;
                bottom=layer.lower_vertical_angle; top=layer.upper_vertical_angle;
            } else {
                const auto &layer=data.equirect1;
                pose=layer.pose; radius=layer.radius; scale=layer.scale; bias=layer.bias;
            }
            if(!(angle>0 && top>bottom && std::isfinite(top))) return;
            xrt_pose inverse{},relative{};
            math_pose_invert(&pose,&inverse);
            math_pose_transform(&inverse,&view->pose,&relative);
            xrt_matrix_4x4 transform{};
            math_matrix_4x4_isometry_from_pose(&relative,&transform);
            const auto &f=view->fov;
            glUniformMatrix4fv(p.eye_to_layer,1,GL_FALSE,transform.v);
            glUniform4f(p.tangents,std::tan(f.angle_left),std::tan(f.angle_down),std::tan(f.angle_right),std::tan(f.angle_up));
            glUniform4f(p.surface,radius>0 ? 1.f/radius : 0.f,angle,bottom,top);
            glUniform1i(p.cylinder,data.type==XRT_LAYER_CYLINDER);
            glUniform4f(p.scale_bias,scale.x,scale.y,bias.x,1.f-scale.y-bias.y);
        }
        glActiveTexture(GL_TEXTURE0); glBindTexture(tex.target, tex.name);
        glUniform4fv(p.corners, 4, corners.data());
        auto rect = sub.norm_rect;
        glUniform4f(p.rectangle, rect.x, rect.y, rect.w, rect.h);
        const bool projection=data.type==XRT_LAYER_PROJECTION || data.type==XRT_LAYER_PROJECTION_DEPTH;
        glUniform2f(p.output_size,projection?float(eye_width):0.f,projection?float(eye_height):0.f);
        // Native layer conventions are Vulkan's. Our compositor samples through GLES.
        glUniform1f(p.flip, data.flip_y ? 0.f : 1.f);
        if (p.slice >= 0) glUniform1f(p.slice, static_cast<float>(sub.array_index));
        glUniform1f(p.gamma,needs_gamma(sc,tex) ? 1.f : 0.f);
        bool alpha = data.flags & XRT_LAYER_COMPOSITION_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        glUniform1f(p.use_alpha, alpha ? 1.f : 0.f);
        // These fields are zeroed when the optional color-scale extension is
        // absent. Apply its values only when Monado sets the corresponding flag.
        if (data.flags & XRT_LAYER_COMPOSITION_COLOR_BIAS_SCALE) {
            glUniform4f(p.color_scale, data.color_scale.r, data.color_scale.g, data.color_scale.b, data.color_scale.a);
            glUniform4f(p.color_bias, data.color_bias.r, data.color_bias.g, data.color_bias.b, data.color_bias.a);
        } else {
            glUniform4f(p.color_scale, 1.f, 1.f, 1.f, 1.f);
            glUniform4f(p.color_bias, 0.f, 0.f, 0.f, 0.f);
        }
        if (alpha) {
            glEnable(GL_BLEND); glBlendFunc(data.flags & XRT_LAYER_COMPOSITION_UNPREMULTIPLIED_ALPHA_BIT ? GL_SRC_ALPHA : GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        } else glDisable(GL_BLEND);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }
    static std::array<float, 16> quad_corners(const xrt_layer_quad_data &quad,
                                             const xrt_layer_projection_view_data &view) {
        xrt_pose inverse{}; math_pose_invert(&view.pose, &inverse);
        float l = std::tan(view.fov.angle_left), r = std::tan(view.fov.angle_right);
        float d = std::tan(view.fov.angle_down), u = std::tan(view.fov.angle_up);
        std::array<float, 16> corners{};
        for (int i = 0; i < 4; ++i) {
            xrt_vec3 point{(i & 1 ? 0.5f : -0.5f) * quad.size.x, (i & 2 ? 0.5f : -0.5f) * quad.size.y, 0.f};
            xrt_vec3 world{}, eye{};
            math_pose_transform_point(&quad.pose, &point, &world); math_pose_transform_point(&inverse, &world, &eye);
            corners[4*i] = (2.f*eye.x + (r+l)*eye.z)/(r-l);
            corners[4*i+1] = (2.f*eye.y + (u+d)*eye.z)/(u-d);
            corners[4*i+2] = -0.999f*eye.z; corners[4*i+3] = -eye.z;
        }
        return corners;
    }
public:
    Renderer() : directory(pocketxr_capture_directory()), summary_directory(directory) {
        // Compare with no capture, GPU readback or frame logs in the offline Scene.
        if (summary_directory.empty() && pocketxr_offline_test() && std::getenv("POCKETXR_SCENE_PACING")) {
            if (auto *dir = std::getenv("POCKETXR_SCENE_INFO_DIR")) summary_directory = dir;
        }
        if (!directory.empty()) {
            std::filesystem::create_directories(directory);
            journal.open(directory + "/compositor-frames.jsonl");
            require(static_cast<bool>(journal), "Cannot open compositor frame journal");
        }
    }
    void create_encoder() {
        auto profile=pocketxr_current_profile();
        layout=pocketxr_stream_layout();eye_width=profile.eye_width;eye_height=profile.eye_height;
        refresh_hz=profile.refresh_hz;
        bitrate_mbps=profile.total_bitrate_mbps;
        stream_generation=pocketxr_stream_generation();backend_name=pocketxr_stream_name();
        keyframes.reset(!pocketxr_offline_test() && layout==PocketXRVideoLayout::IndependentEyes
                        ? refresh_hz*profile.keyframe_seconds : 0);
        hooks.encoded=[this,generation=stream_generation,format=layout](const auto &packet) {
            if(packet.flags&1) keyframes.encoded(packet.eye,packet.frame);
            if(pocketxr_stream_connected() && generation==pocketxr_stream_generation() && format==pocketxr_stream_layout())
                pocketxr_stream_encoded(packet);
        };
        segment_first_frame=frames;
        segment_directory=directory;
        if(!directory.empty() && !segments.empty()) segment_directory+="/segment-"+std::to_string(segments.size());
        if(!segment_directory.empty()) std::filesystem::create_directories(segment_directory);
        hooks.connect_surfaces={};
        if(!local_only && !profile.phone_preview && !pocketxr_offline_test() && pocketxr_use_surface_producer()) {
            hooks.connect_surfaces=[this](ANativeWindow *left,ANativeWindow *right) {
                auto remote=std::make_unique<pocketxr::SurfaceClient>();
                if(!remote->connect(left,right)) {
                    __android_log_print(ANDROID_LOG_WARN,"PocketXRRuntime","Using local video producer");
                    return false;
                }
                __android_log_print(ANDROID_LOG_INFO,"PocketXRRuntime","Codec surfaces connected to PocketXR process");
                producer=std::move(remote);
                return true;
            };
        }
        const auto selected=pocketxr_video_encoder();
        active_codec=bit(selected.codec);
        limit_percent=profile.stream_limit_percent;
        keyframe_seconds=profile.keyframe_seconds;
        requested_backend=profile.encoder_backend;
        v4l2=false;
        if(requested_backend==2 && !v4l2_failed) {
            try {
                require(layout==PocketXRVideoLayout::IndependentEyes,"Packed stereo requires MediaCodec");
                require(selected.codec==pocketxr::Codec::HEVC || selected.codec==pocketxr::Codec::AVC,
                    "Negotiated codec requires MediaCodec");
                encoder=pocketxr::create_v4l2_encoder(profile,hooks,segment_directory,selected.codec==pocketxr::Codec::HEVC);
                v4l2=true;
            } catch(const std::exception &e) {
                v4l2_failed=true;
                __android_log_print(ANDROID_LOG_WARN,"PocketXRV4L2","Using MediaCodec: %s",e.what());
            }
        }
        if(!encoder) encoder=std::make_unique<PocketXRSurfaceEncoder>(eye_width,eye_height,refresh_hz,
            &hooks,segment_directory.empty()?nullptr:segment_directory.c_str(),bitrate_mbps*500000,
            layout==PocketXRVideoLayout::SideBySide,profile.keyframe_seconds,selected.mime(),selected.name.c_str());
        pocketxr_encoder_backend(v4l2?2:1);
        __android_log_print(ANDROID_LOG_INFO,"PocketXRRuntime","requested_encoder=%d encoder_backend=%s mime=%s",
            requested_backend,encoder_name(),selected.mime());
        rejected_mbps=0;
        last_single_projection=last_submission_ns=0;
        pocketxr_encoder_bitrate(bitrate_mbps,0);
        if(!producer) encoder->with_context([&] {
            get_buffer = reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(eglGetProcAddress("eglGetNativeClientBufferANDROID"));
            create_image = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
            destroy_image = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
            image_storage = reinterpret_cast<ImageStorage>(eglGetProcAddress("glEGLImageTargetTexStorageEXT"));
            image_texture = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
            require(get_buffer && create_image && destroy_image, "Driver lacks AHardwareBuffer EGL import");
            programs[0] = program(false); programs[1] = program(true);
        });
        if(!directory.empty()) {
            std::ofstream metadata(directory+"/active-backend.json");
            metadata<<"{\"requested_encoder\":"<<requested_backend<<",\"encoder_backend\":\""<<encoder_name()<<"\",\"active_codec\":"<<bit(selected.codec)<<",\"backend\":\""<<backend_name<<"\",\"layout\":\""
                <<(layout==PocketXRVideoLayout::SideBySide?"side_by_side":"independent_eyes")
                <<"\",\"eye_width\":"<<eye_width<<",\"eye_height\":"<<eye_height
                <<",\"refresh_hz\":"<<refresh_hz<<",\"capture_segment\":\""
                <<(segments.empty()?".":"segment-"+std::to_string(segments.size()))<<"\"}\n";
        }
    }
    void close_encoder(bool disconnected=false) {
        if(!encoder) return;
        // A new stream must submit its own projection before a repeat is eligible.
        pocketxr::last_trial_projection.store(0,std::memory_order_relaxed);
        bool success=encoder->finish(disconnected);auto stats=encoder->statistics();encoders_completed&=success;
        std::ostringstream result;
        result<<"{\"backend\":\""<<backend_name<<"\",\"layout\":\""
            <<(layout==PocketXRVideoLayout::SideBySide?"side_by_side":"independent_eyes")
            <<"\",\"capture_segment\":\""<<(segments.empty()?".":"segment-"+std::to_string(segments.size()))
            <<"\",\"first_frame\":"<<segment_first_frame<<",\"frames\":"<<frames-segment_first_frame
            <<",\"eye_width\":"<<eye_width<<",\"eye_height\":"<<eye_height
            <<",\"stream_limit_percent\":"<<limit_percent<<",\"active_codec\":"<<active_codec
            <<",\"keyframe_seconds\":"<<keyframe_seconds
            <<",\"refresh_hz\":"<<refresh_hz<<",\"end_bitrate_mbps\":"<<bitrate_mbps
            <<",\"encoder_completed\":"<<(success?"true":"false")<<",\"requested_encoder\":"<<requested_backend
            <<",\"encoder_backend\":\""<<encoder_name()<<"\",\"streams\":[";
        for(int index=0;index<(layout==PocketXRVideoLayout::SideBySide?1:2);++index) {
            if(index) result<<',';
            result<<"{\"submitted\":"<<stats.submitted[index]<<",\"output\":"<<stats.output[index]
                <<",\"swap_total_ns\":"<<stats.swap_total_ns[index]<<",\"swap_max_ns\":"<<stats.swap_max_ns[index]
                <<",\"unmatched_pts\":"<<stats.unmatched[index]<<",\"eos\":"<<(stats.eos[index]?"true":"false")<<'}';
        }
        result<<"]}";if (!summary_directory.empty()) segments.push_back(result.str());
        if(!segment_directory.empty()) {std::ofstream output(segment_directory+"/encoder-summary.json");output<<result.str()<<'\n';}
        if(producer) producer.reset();
        else encoder->with_context([&] {
            preview.reset();
            for(auto &[key,value]:textures) delete_texture(value);
            glUseProgram(0);
            for (auto &p : programs) { glDeleteProgram(p.id); p = {}; }
        });
        textures.clear();encoder.reset();pocketxr_encoder_backend(0);pocketxr_encoder_bitrate(0,0);
    }
    void observe_source(const comp_layer &layer) {
        const auto *views=layer.data.type==XRT_LAYER_PROJECTION ? layer.data.proj.v : layer.data.depth.v;
        const auto left=views[0].sub.rect.extent,right=views[1].sub.rect.extent;
        const pocketxr::EyeSize size{std::min(left.w,right.w)&~1,std::min(left.h,right.h)&~1};
        source.observe(size,now_ns());
        pocketxr_note_source(size.width,size.height);
    }
    void apply_video_settings(const pocketxr_stream_profile &before) {
        using namespace pocketxr;
        auto request=requested_video();
        const bool independent=layout==PocketXRVideoLayout::IndependentEyes;
        if(!independent) {
            const int interval=request.interval;
            request=video_settings(before);
            request.interval=interval;
        }
        const auto bound=independent ? source.size() : EyeSize{};
        if(request_generation==stream_generation && request==last_request && bound==last_source) return;
        request_generation=stream_generation;
        last_request=request;
        last_source=bound;
        pocketxr_video_rejected(false);
        const auto previous=pocketxr_video_encoder();
        auto candidate=before;
        auto selected=previous;
        bool committed=false;
        try {
            require(resolve_video(candidate,request,bound),"Invalid live video settings");
            if(request==video_settings(before) && candidate.eye_width==before.eye_width &&
               candidate.eye_height==before.eye_height) return;
            if(independent && (before.eye_width!=candidate.eye_width || before.eye_height!=candidate.eye_height ||
                before.video_codec!=candidate.video_codec)) {
                selected=select_encoder(candidate.eye_width,candidate.eye_height,candidate.video_codec,before.wivrn_decoders);
                // A saved preference may already have fallen back at handshake.
                // Do not let that stale preference block a resolution change.
                require(candidate.video_codec==before.video_codec || !candidate.video_codec ||
                        candidate.video_codec==bit(selected.codec),"Requested codec is unavailable");
            }
            const bool rebuild=selected.codec!=previous.codec || candidate.eye_width!=before.eye_width ||
                candidate.eye_height!=before.eye_height || candidate.refresh_hz!=before.refresh_hz ||
                candidate.keyframe_seconds!=before.keyframe_seconds ||
                (candidate.encoder_backend==2)!=(before.encoder_backend==2);
            if(rebuild) {
                close_encoder();
                if(!pocketxr_stream_connected() || pocketxr_stream_generation()!=request_generation) return;
                if(independent) require(pocketxr_change_stream(selected,candidate.eye_width,candidate.eye_height,
                    candidate.refresh_hz),"Headset or video sender rejected stream settings");
            }
            commit_video(candidate);
            committed=true;
            requested_backend=candidate.encoder_backend;
            limit_percent=candidate.stream_limit_percent;
            // A failed high-resolution session must not pin the original, working
            // size to MediaCodec after a downshift. Retry only on an actual change.
            if(before.encoder_backend!=candidate.encoder_backend || selected.codec!=previous.codec ||
               before.eye_width!=candidate.eye_width || before.eye_height!=candidate.eye_height ||
               before.refresh_hz!=candidate.refresh_hz) v4l2_failed=false;
            if(rebuild) create_encoder();
            __android_log_print(ANDROID_LOG_INFO,"PocketXRRuntime","Live video %dx%d %d Hz %s GOP %ds",
                candidate.eye_width,candidate.eye_height,candidate.refresh_hz,selected.mime(),candidate.keyframe_seconds);
        } catch(const std::exception &error) {
            __android_log_print(ANDROID_LOG_WARN,"PocketXRRuntime","Live video update rejected: %s",error.what());
            pocketxr_video_rejected(true);
            if(!committed) return;
            close_encoder(true);
            if(!pocketxr_stream_connected() || pocketxr_stream_generation()!=request_generation) return;
            if(independent) require(pocketxr_change_stream(previous,before.eye_width,before.eye_height,before.refresh_hz),
                "Cannot restore previous stream description");
            commit_video(before);
            v4l2_failed=false;
        }
    }
    void render(const SourceFrame &frame) {
        reserved=false;
        try { render_frame(frame); }
        catch(const pocketxr::EncoderDisconnected &e) {
            __android_log_print(ANDROID_LOG_WARN,"PocketXRV4L2","Switching to MediaCodec: %s",e.what());
            v4l2_failed=true;
            close_encoder(true);
            // Never reuse an ID whose pose has already been sent to the transport.
            if(reserved) ++frames;
            pocketxr_note_skipped_frame();
        }
    }
    void render_frame(const SourceFrame &frame) {
        const bool offline=pocketxr_offline_test();
        if(!offline && !pocketxr_stream_connected()) {close_encoder();return;}
        if(!offline && frame.generation!=pocketxr_stream_generation()) return;
        const auto &layers=frame.layers;
        const comp_layer *projection = nullptr;
        for (uint32_t i = 0; i < layers.layer_count; ++i) {
            auto type = layers.layers[i].data.type;
            if (type == XRT_LAYER_PROJECTION || type == XRT_LAYER_PROJECTION_DEPTH) {
                if (!projection) projection = &layers.layers[i];
            }
        }
        const auto input_ns=now_ns()-frame.queued_ns;
        auto profile=pocketxr_current_profile();
        if(encoder && (layout!=pocketxr_stream_layout() || stream_generation!=pocketxr_stream_generation() ||
            eye_width!=profile.eye_width || eye_height!=profile.eye_height || refresh_hz!=profile.refresh_hz)) close_encoder();
        if(!offline) {
            if(!encoder) {
                layout=pocketxr_stream_layout();
                stream_generation=frame.generation;
            }
            if(projection) observe_source(*projection);
            apply_video_settings(profile);
            if(frame.generation!=pocketxr_stream_generation() || !pocketxr_stream_connected()) return;
            profile=pocketxr_current_profile();
        }
        const auto now=now_ns();
        // A cold provider can be unavailable immediately after process death.
        // Keep streaming locally until two successful telemetry replies, then
        // try once. Never tear down working encoders on a periodic timer.
        if(retry_after_reply && !local_only && pocketxr_broker_replies()>=retry_after_reply &&
           !profile.phone_preview && layers.layer_count==1 &&
           (layers.layers[0].data.type==XRT_LAYER_PROJECTION || layers.layers[0].data.type==XRT_LAYER_PROJECTION_DEPTH)) {
            retry_after_reply=0;
            if(encoder && !producer && layout==PocketXRVideoLayout::IndependentEyes) close_encoder();
        }
        if(encoder && !offline) {
            const int requested=profile.total_bitrate_mbps;
            if(requested!=bitrate_mbps && requested!=rejected_mbps) {
                using Update=PocketXRSurfaceEncoder::RateUpdate;
                auto result=encoder->set_total_bitrate(requested);
                if(result==Update::Inconsistent) {
                    close_encoder(); // Only a failed rollback requires a fresh encoder pair.
                } else {
                    if(result==Update::Applied) { bitrate_mbps=requested; rejected_mbps=0; }
                    else rejected_mbps=requested;
                    pocketxr_encoder_bitrate(bitrate_mbps,rejected_mbps);
                    __android_log_print(result==Update::Applied?ANDROID_LOG_INFO:ANDROID_LOG_WARN,
                        "PocketXRRuntime","Encoder target %d Mbps, rejected %d",bitrate_mbps,rejected_mbps);
                }
            } else if(rejected_mbps && profile.total_bitrate_mbps==bitrate_mbps) {
                rejected_mbps=0;
                pocketxr_encoder_bitrate(bitrate_mbps,0);
            }
        }
        if(!encoder) {
            create_encoder();
            if(producer) retry_after_reply=0;
        }
        if(!offline && (frame.generation!=stream_generation || !pocketxr_stream_connected())) return;
        const auto single=projection && layers.layer_count==1 ? projection->data.timestamp : 0;
        if(frame.latch.period && !directory.empty()) {
            // Log before coalescing, including repeats where the candidate missed.
            if(!latch_journal.is_open()) latch_journal.open(directory+"/latch-trial.jsonl");
            latch_journal << "{\"system\":" << layers.data.frame_id << ",\"display_ns\":" << layers.data.display_time_ns
                          << ",\"period_ns\":" << frame.latch.period << ",\"trial\":" << frame.latch.trial
                          << ",\"candidate\":" << frame.latch.candidate << ",\"selected\":" << frame.timing.app.id
                          << ",\"wait_ns\":" << frame.latch.wait << "}\n";
            require(static_cast<bool>(latch_journal),"Cannot write latch trial journal");
        }
        const auto output=pocketxr_phone_output();
        if(producer && (output.window || (layers.layer_count && (!projection || layers.layer_count!=1)))) {
            local_only=true;
            close_encoder();
            create_encoder();
        }
        if(!offline) {
            keyframes.request(pocketxr_stream_keyframe_requested());
            // WiVRn can reproject the last decoded pair locally. Retain a 10 Hz
            // heartbeat, changes to other layers, and explicit recovery requests.
            if(layout==PocketXRVideoLayout::IndependentEyes && (single>0 || layers.layer_count==0) &&
               (single>0 ? single : -1)==last_single_projection &&
               !keyframes.needed() && now-last_submission_ns<100'000'000) {
                ++coalesced;
                return;
            }
            if(!encoder->can_submit(static_cast<int>(frames))) {
                ++codec_busy;
                pocketxr_note_skipped_frame();
                return;
            }
        }
        // A media player may present only curved panels, without projection
        // views. Render both eyes and submit their poses from the same sample.
        pocketxr_tracking tracking{};
        pocketxr_get_tracking(&tracking);
        if(!offline && ((!projection && !tracking.connected) ||
           !pocketxr_stream_frame(static_cast<int>(frames),layers,tracking))) {
            pocketxr_note_skipped_frame();
            return;
        }
        reserved=!offline;
        if(!offline) keyframes.before_submit(static_cast<int>(frames),now,[&](unsigned stream) {
            return encoder->request_keyframe(stream);
        });
        static constexpr std::array<float,16> fullscreen{-1,-1,0,1, 1,-1,0,1, -1,1,0,1, 1,1,0,1};
        const auto start=output.window?Clock::now():Clock::time_point{};
        bool copy=false;
        SourceFence fence;
        if(producer) {
            if(!producer->submit(static_cast<PocketXRSurfaceEncoder &>(*encoder),static_cast<int>(frames),projection,fence.wait_ns)) {
                // Recreate both surfaces together. Try the replacement process
                // once, then stay local if it also dies in quick succession.
                local_only=last_producer_failure_ns && now-last_producer_failure_ns<30'000'000'000LL;
                last_producer_failure_ns=now;
                retry_after_reply=local_only ? 0 : pocketxr_broker_replies()+2;
                __android_log_print(ANDROID_LOG_WARN,"PocketXRRuntime","Video producer disconnected, %s",
                    local_only ? "restarting locally" : "reconnecting");
                close_encoder(true);
                ++frames;
                pocketxr_note_skipped_frame();
                return;
            }
        } else encoder->submit(static_cast<int>(frames), [&](int eye) {
            bool direct=false;
            auto *nv12=v4l2 ? static_cast<pocketxr::V4L2VideoEncoder *>(encoder.get()) : nullptr;
            if(nv12 && nv12->accepts_projection() && !output.window && projection && layers.layer_count==1) {
                const auto &data=projection->data;
                const auto &sub=(data.type==XRT_LAYER_PROJECTION ? data.proj.v[eye] : data.depth.v[eye]).sub;
                auto *sc=projection->sc_array[eye];
                auto &tex=texture(sc,sub.image_index);
                const auto &r=sub.norm_rect;
                pocketxr::V4L2VideoEncoder::Projection input{
                    .texture=tex.name, .slice=sub.array_index, .array=tex.target==GL_TEXTURE_2D_ARRAY,
                    .flip=!data.flip_y, .gamma=needs_gamma(sc,tex),
                    .alpha=bool(data.flags & XRT_LAYER_COMPOSITION_BLEND_TEXTURE_SOURCE_ALPHA_BIT),
                    .straight=bool(data.flags & XRT_LAYER_COMPOSITION_UNPREMULTIPLIED_ALPHA_BIT),
                    .rect={r.x,r.y,r.w,r.h}};
                if(data.flags & XRT_LAYER_COMPOSITION_COLOR_BIAS_SCALE) {
                    const auto &s=data.color_scale, &b=data.color_bias;
                    input.scale={s.r,s.g,s.b,s.a}; input.bias={b.r,b.g,b.b,b.a};
                }
                direct=nv12->projection(input);
            }
            if(!v4l2) glBindFramebuffer(GL_FRAMEBUFFER,0);
            glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
            if(layout==PocketXRVideoLayout::SideBySide) {glEnable(GL_SCISSOR_TEST);glScissor(eye*eye_width,0,eye_width,eye_height);}
            if(!direct) { glClearColor(0.f,0.f,0.f,1.f); glClear(GL_COLOR_BUFFER_BIT); }
            for (uint32_t i = 0; !direct && i < layers.layer_count; ++i) {
                const auto &layer = layers.layers[i];
                auto type = layer.data.type;
                if (type == XRT_LAYER_PROJECTION || type == XRT_LAYER_PROJECTION_DEPTH) {
                    const auto &view = type == XRT_LAYER_PROJECTION ? layer.data.proj.v[eye] : layer.data.depth.v[eye];
                    draw_image(layer.sc_array[eye], view.sub, layer.data, fullscreen);
                } else {
                    xrt_layer_projection_view_data view{};
                    if(projection) {
                        view=projection->data.type==XRT_LAYER_PROJECTION ? projection->data.proj.v[eye] : projection->data.depth.v[eye];
                        if(projection->data.flags & XRT_LAYER_COMPOSITION_VIEW_SPACE_BIT) {
                            auto local=view.pose;
                            math_pose_transform(&tracking.head.pose,&local,&view.pose);
                        }
                    } else {
                        view.fov=tracking.fov[eye];
                        math_pose_transform(&tracking.head.pose,&tracking.eyes[eye],&view.pose);
                    }
                    if(layer.data.flags & XRT_LAYER_COMPOSITION_VIEW_SPACE_BIT) view.pose=tracking.eyes[eye];
                    auto panel=[&](const auto &data) {
                        if(!(data.visibility & (1u<<eye))) return;
                        if constexpr(std::is_same_v<std::decay_t<decltype(data)>,xrt_layer_quad_data>)
                            draw_image(layer.sc_array[0],data.sub,layer.data,quad_corners(data,view));
                        else draw_image(layer.sc_array[0],data.sub,layer.data,fullscreen,&view);
                    };
                    if(type==XRT_LAYER_QUAD) panel(layer.data.quad);
                    else if(type==XRT_LAYER_CYLINDER) panel(layer.data.cylinder);
                    else if(type==XRT_LAYER_EQUIRECT2) panel(layer.data.equirect2);
                    else if(type==XRT_LAYER_EQUIRECT1) panel(layer.data.equirect1);
                }
            }
            require(glGetError() == GL_NO_ERROR, "Compositor GLES drawing failed");
            if(output.window) {
                if(eye==0) {
                    if(!preview) { preview=std::make_unique<PhonePreview>(); preview_pacing={}; }
                    copy=preview->begin(output,preview_pacing.fps());
                }
                if(copy) preview->copy_eye(eye,eye_width,eye_height,layout==PocketXRVideoLayout::SideBySide);
            }
            if(eye!=1) return;
            // V4L2 waits for both NV12 writes, including direct source reads,
            // before returning from submit. Surface swaps need their own fence.
            if(!v4l2) fence.insert();
            if(copy) preview->publish();
            else if(!output.window && preview) preview.reset();
            while (textures.size() > 32) {
                auto old = std::min_element(textures.begin(), textures.end(), [](const auto &a, const auto &b) { return a.second.used < b.second.used; });
                delete_texture(old->second); textures.erase(old);
            }
        });
        fence.wait(*encoder);
        last_single_projection=layers.layer_count==0 ? -1 : single;
        if(frame.latch.period) pocketxr::last_trial_projection.store(single,std::memory_order_relaxed);
        last_submission_ns=now;
        const auto left_swap=encoder->swap_wait_ns(0);
        const auto right_swap=layout==PocketXRVideoLayout::SideBySide ? 0 : encoder->swap_wait_ns(1);
        const auto swap_ns=left_swap+right_swap;
        if(!offline) pocketxr_note_submit(swap_ns,fence.wait_ns);
        int64_t submit_ns=0;
        if(output.window) {
            submit_ns=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
            preview_pacing.sample(submit_ns,refresh_hz);
        }
        if (journal.is_open()) {
            journal << "{\"frame\":" << frames << ",\"compositor_frame_id\":" << layers.data.frame_id
                    << ",\"display_time_ns\":" << layers.data.display_time_ns
                    << ",\"source_display_time_ns\":" << (projection ? projection->data.timestamp : 0)
                    << ",\"preview_mode\":" << (copy?output.mode:0)
                    << ",\"preview_submit_ns\":" << submit_ns
                    << ",\"input_queue_ns\":" << input_ns
                    << ",\"external_producer\":" << (producer?"true":"false")
                    << ",\"left_swap_ns\":" << left_swap << ",\"right_swap_ns\":" << right_swap
                    << ",\"swap_ns\":" << swap_ns << ",\"fence_wait_ns\":" << fence.wait_ns
                    << ",\"encoder_target\":" << bitrate_mbps
                    << ",\"game_foveation\":" << profile.game_foveation
                    << ",\"source_width\":" << source.size().width << ",\"source_height\":" << source.size().height
                    << ",\"layer_count\":" << layers.layer_count;
            const auto &selected=frame.timing;
            if(projection && selected.app.id>=0 && selected.app.display==projection->data.timestamp) {
                journal << ",\"app_frame_id\":" << selected.app.id
                        << ",\"app_delivered_ns\":" << selected.app.delivered
                        << ",\"app_ready_ns\":" << selected.app.ready
                        << ",\"app_latched_ns\":" << selected.latched
                        << ",\"latest_app_frame_id\":" << selected.latest.id
                        << ",\"latest_app_delivered_ns\":" << selected.latest.delivered
                        << ",\"latest_app_ready_ns\":" << selected.latest.ready;
            }
            journal << "}\n";
            require(static_cast<bool>(journal), "Cannot write compositor frame journal");
        }
        ++frames;
        if (projection) {
            ++projection_frames;
            const auto source = projection->data.timestamp;
            const bool fresh = source != previous_source;
            source_regressed |= source < previous_source;
            previous_source = source;
            fresh_frames += fresh;
            trailing_repeats = fresh ? 0 : trailing_repeats + 1;
            if (stream_generation) pocketxr_note_projection(fresh);
        }
    }
    void mark_failed() { failed = true; }
    ~Renderer() {
        try {
            close_encoder();
            if (!summary_directory.empty()) {
                std::ofstream summary(summary_directory + "/compositor-summary.json");
                summary << "{\"compositor_frames\":" << frames << ",\"projection_frames\":" << projection_frames
                        << ",\"repeats_avoided\":" << coalesced << ",\"encoder_busy_skips\":" << codec_busy
                        << ",\"fresh_frames\":" << fresh_frames << ",\"trailing_repeats\":" << trailing_repeats
                        << ",\"source_regressed\":" << (source_regressed ? "true" : "false")
                        << ",\"encoder_completed\":" << (encoders_completed && !failed && !segments.empty() ? "true" : "false") << ",\"segments\":[";
                for(size_t i=0;i<segments.size();++i) {if(i) summary<<',';summary<<segments[i];}
                summary << "]}\n";
            }
        } catch (const std::exception &error) { __android_log_print(ANDROID_LOG_ERROR, "PocketXRRuntime", "Render shutdown: %s", error.what()); }
    }
};
// Keep at most one waiting stereo submission. Superseding a frame before
// encoding cannot break either HEVC reference chain or create a wire ID gap.
class RenderQueue {
    Renderer renderer;
    std::mutex mutex;
    std::condition_variable changed;
    std::unique_ptr<SourceFrame> pending;
    bool stopping=false,failed=false;
    std::thread worker;
    void run() {
        pthread_setname_np(pthread_self(),"PocketXR-encode");
        for(;;) {
            std::unique_lock lock(mutex);
            changed.wait(lock,[&]{return stopping || pending;});
            if(!pending) break;
            auto frame=std::move(pending);
            lock.unlock();
            try {
                renderer.render(*frame);
            } catch(const std::exception &error) {
                renderer.mark_failed();
                __android_log_print(ANDROID_LOG_ERROR,"PocketXRRuntime","Render: %s",error.what());
                lock.lock();
                failed=true;
                pending.reset();
                break;
            }
        }
    }
public:
    RenderQueue():worker([this]{run();}) {}
    ~RenderQueue() {
        { std::lock_guard lock(mutex); stopping=true; }
        changed.notify_one();
        worker.join();
    }
    xrt_result_t submit(const comp_layer_accum &layers) {
        auto next=std::make_unique<SourceFrame>(layers);
        {
            std::lock_guard lock(mutex);
            if(failed) return XRT_ERROR_VULKAN;
            pending.swap(next);
        }
        if(next) pocketxr_note_skipped_frame();
        changed.notify_one();
        return XRT_SUCCESS;
    }
};
std::unique_ptr<RenderQueue> renderer;
}
extern "C" xrt_result_t pocketxr_render_layers(const comp_layer_accum *layers) {
    try {
        if (!renderer) renderer = std::make_unique<RenderQueue>();
        return renderer->submit(*layers);
    }
    catch (const std::exception &error) {
        __android_log_print(ANDROID_LOG_ERROR, "PocketXRRuntime", "Render: %s", error.what()); return XRT_ERROR_VULKAN;
    }
}
extern "C" void pocketxr_render_shutdown() { renderer.reset(); }
