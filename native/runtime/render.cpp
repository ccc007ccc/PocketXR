// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime_bridge.h"
#include "transport.h"
#include "profile.h"
#include "preview.h"
#include "codec_probe.h"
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
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <sstream>
#include <vector>

namespace {
void require(bool valid, const char *message) { if (!valid) throw std::runtime_error(message); }
GLuint shader(GLenum type, const char *source) {
    GLuint s = glCreateShader(type); glShaderSource(s, 1, &source, nullptr); glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]{}; glGetShaderInfoLog(s, sizeof(log), nullptr, log); glDeleteShader(s); throw std::runtime_error(log); }
    return s;
}
struct LayerProgram {
    GLuint id;
    GLint corners, rectangle, flip, slice, gamma, use_alpha, color_scale, color_bias;
};
LayerProgram program(bool array) {
    const char *vertex = R"(#version 300 es
        uniform vec4 corners[4]; out vec2 uv;
        void main() {
            int indices[6] = int[6](0,1,2,2,1,3);
            int i = indices[gl_VertexID];
            uv = vec2(float(i & 1), float(i >> 1)); gl_Position = corners[i];
        })";
    std::string fragment = R"(#version 300 es
        precision highp float;
        in vec2 uv; out vec4 color;
        uniform vec4 rectangle; uniform float flip, slice, gamma, use_alpha;
        uniform vec4 color_scale, color_bias;
        )";
    fragment += array ? "uniform highp sampler2DArray image;\n" : "uniform sampler2D image;\n";
    fragment += "void main() { vec2 t = rectangle.xy + vec2(uv.x, mix(uv.y, 1.0-uv.y, flip)) * rectangle.zw;\n";
    fragment += array ? "vec4 c = texture(image,vec3(t,slice));\n" : "vec4 c = texture(image,t);\n";
    fragment += "if (gamma > 0.5) c.rgb = mix(12.92*c.rgb, 1.055*pow(max(c.rgb,vec3(0.0)),vec3(1.0/2.4))-0.055, step(vec3(0.0031308),c.rgb));\n"
                "c.a = mix(1.0,c.a,use_alpha); color = c * color_scale + color_bias; }";
    GLuint vs = shader(GL_VERTEX_SHADER, vertex), fs = shader(GL_FRAGMENT_SHADER, fragment.c_str());
    GLuint p = glCreateProgram(); glAttachShader(p, vs); glAttachShader(p, fs); glLinkProgram(p);
    glDeleteShader(vs); glDeleteShader(fs); GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(p);
        throw std::runtime_error("Compositor shader link failed");
    }
    // Uniform locations and the sampler binding belong to this linked program.
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "image"), 0);
    glUseProgram(0);
    return {p, glGetUniformLocation(p, "corners"), glGetUniformLocation(p, "rectangle"),
            glGetUniformLocation(p, "flip"), glGetUniformLocation(p, "slice"),
            glGetUniformLocation(p, "gamma"), glGetUniformLocation(p, "use_alpha"),
            glGetUniformLocation(p, "color_scale"), glGetUniformLocation(p, "color_bias")};
}
struct Texture { GLuint name; EGLImageKHR image; GLenum target; AHardwareBuffer *buffer; uint64_t used; GLint format; };

class Renderer {
    PocketXRCodecHooks hooks;
    std::unique_ptr<PhonePreview> preview;
    PreviewPacing preview_pacing;
    std::unique_ptr<PocketXRSurfaceEncoder> encoder;
    std::map<AHardwareBuffer *, Texture> textures;
    LayerProgram programs[2]{};
    uint64_t frames = 0, projection_frames = 0, fresh_frames = 0, trailing_repeats = 0;
    int64_t previous_source = 0;
    bool source_regressed = false;
    uint64_t stream_generation = 0;
    std::string directory, summary_directory;
    std::ofstream journal;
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
        AHardwareBuffer *buffer = nullptr;
        VkMemoryGetAndroidHardwareBufferInfoANDROID info{VK_STRUCTURE_TYPE_MEMORY_GET_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
        info.memory = sc->vkic.images[index].memory;
        require(sc->vk->vkGetMemoryAndroidHardwareBufferANDROID(sc->vk->device, &info, &buffer) == VK_SUCCESS,
                "Cannot export submitted AHardwareBuffer");
        auto existing = textures.find(buffer);
        if (existing != textures.end()) { AHardwareBuffer_release(buffer); existing->second.used = frames; return existing->second; }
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
        auto [entry, inserted] = textures.emplace(buffer, Texture{name, image, target, buffer, frames,format});
        (void)inserted; return entry->second;
    }
    void draw_image(xrt_swapchain *sc, const xrt_sub_image &sub, const xrt_layer_data &data,
                    const std::array<float, 16> &corners) {
        auto &tex = texture(sc, sub.image_index);
        auto *native = reinterpret_cast<struct comp_swapchain *>(sc);
        const auto &p = programs[tex.target == GL_TEXTURE_2D_ARRAY];
        glUseProgram(p.id);
        glActiveTexture(GL_TEXTURE0); glBindTexture(tex.target, tex.name);
        glUniform4fv(p.corners, 4, corners.data());
        auto rect = sub.norm_rect;
        glUniform4f(p.rectangle, rect.x, rect.y, rect.w, rect.h);
        // Native layer conventions are Vulkan's. Our compositor samples through GLES.
        glUniform1f(p.flip, data.flip_y ? 0.f : 1.f);
        if (p.slice >= 0) glUniform1f(p.slice, static_cast<float>(sub.array_index));
        // Native AHardwareBuffer imports can expose an sRGB swapchain as a
        // plain RGBA texture. In that case sampling already returns encoded
        // RGB: encoding it again raises midtones and washes out the image.
        const bool encoded_source=native->vkic.info.format==VK_FORMAT_R8G8B8A8_SRGB ||
                                  native->vkic.info.format==VK_FORMAT_B8G8R8A8_SRGB;
        const bool decoded_sample=tex.format==GL_SRGB8_ALPHA8;
        glUniform1f(p.gamma, !encoded_source || decoded_sample ? 1.f : 0.f);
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
        refresh_hz=profile.refresh_hz;bitrate_mbps=profile.total_bitrate_mbps;
        stream_generation=pocketxr_stream_generation();backend_name=pocketxr_stream_name();
        hooks.encoded=[generation=stream_generation,format=layout](const auto &packet) {
            if(pocketxr_stream_connected() && generation==pocketxr_stream_generation() && format==pocketxr_stream_layout())
                pocketxr_stream_encoded(packet);
        };
        segment_first_frame=frames;
        segment_directory=directory;
        if(!directory.empty() && !segments.empty()) segment_directory+="/segment-"+std::to_string(segments.size());
        if(!segment_directory.empty()) std::filesystem::create_directories(segment_directory);
        encoder = std::make_unique<PocketXRSurfaceEncoder>(profile.eye_width,profile.eye_height,profile.refresh_hz,
            &hooks,segment_directory.empty()?nullptr:segment_directory.c_str(),profile.total_bitrate_mbps*500000,
            layout==PocketXRVideoLayout::SideBySide,profile.keyframe_seconds);
        rejected_mbps=0;
        pocketxr_encoder_bitrate(bitrate_mbps,0);
        encoder->with_context([&] {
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
            metadata<<"{\"backend\":\""<<backend_name<<"\",\"layout\":\""
                <<(layout==PocketXRVideoLayout::SideBySide?"side_by_side":"independent_eyes")
                <<"\",\"eye_width\":"<<eye_width<<",\"eye_height\":"<<eye_height
                <<",\"refresh_hz\":"<<refresh_hz<<",\"capture_segment\":\""
                <<(segments.empty()?".":"segment-"+std::to_string(segments.size()))<<"\"}\n";
        }
    }
    void close_encoder() {
        if(!encoder) return;
        bool success=encoder->finish();auto stats=encoder->statistics();encoders_completed&=success;
        std::ostringstream result;
        result<<"{\"backend\":\""<<backend_name<<"\",\"layout\":\""
            <<(layout==PocketXRVideoLayout::SideBySide?"side_by_side":"independent_eyes")
            <<"\",\"capture_segment\":\""<<(segments.empty()?".":"segment-"+std::to_string(segments.size()))
            <<"\",\"first_frame\":"<<segment_first_frame<<",\"frames\":"<<frames-segment_first_frame
            <<",\"eye_width\":"<<eye_width<<",\"eye_height\":"<<eye_height
            <<",\"refresh_hz\":"<<refresh_hz<<",\"end_bitrate_mbps\":"<<bitrate_mbps
            <<",\"encoder_completed\":"<<(success?"true":"false")<<",\"streams\":[";
        for(int index=0;index<(layout==PocketXRVideoLayout::SideBySide?1:2);++index) {
            if(index) result<<',';
            result<<"{\"submitted\":"<<stats.submitted[index]<<",\"output\":"<<stats.output[index]
                <<",\"unmatched_pts\":"<<stats.unmatched[index]<<",\"eos\":"<<(stats.eos[index]?"true":"false")<<'}';
        }
        result<<"]}";if (!summary_directory.empty()) segments.push_back(result.str());
        if(!segment_directory.empty()) {std::ofstream output(segment_directory+"/encoder-summary.json");output<<result.str()<<'\n';}
        encoder->with_context([&] {
            preview.reset();
            for(auto &[key,value]:textures) delete_texture(value);
            glUseProgram(0);
            for (auto &p : programs) { glDeleteProgram(p.id); p = {}; }
        });
        textures.clear();encoder.reset();pocketxr_encoder_bitrate(0,0);
    }
    void render(const comp_layer_accum &layers) {
        if(!pocketxr_offline_test() && !pocketxr_stream_connected()) {close_encoder();return;}
        auto profile=pocketxr_current_profile();
        if(encoder && (layout!=pocketxr_stream_layout() || stream_generation!=pocketxr_stream_generation() ||
            eye_width!=profile.eye_width || eye_height!=profile.eye_height || refresh_hz!=profile.refresh_hz)) close_encoder();
        const int requested=profile.total_bitrate_mbps;
        if(encoder && requested!=rejected_mbps && (requested!=bitrate_mbps || rejected_mbps)) {
            using Update=PocketXRSurfaceEncoder::RateUpdate;
            auto result=encoder->set_total_bitrate(requested);
            if(result==Update::Inconsistent) {
                close_encoder(); // Only a failed rollback requires a fresh encoder pair.
            } else {
                if(result==Update::Applied) { bitrate_mbps=requested; rejected_mbps=0; }
                else rejected_mbps=requested;
                pocketxr_encoder_bitrate(bitrate_mbps,rejected_mbps);
                __android_log_print(result==Update::Applied?ANDROID_LOG_INFO:ANDROID_LOG_WARN,
                    "PocketXRRuntime","HEVC target %d Mbps, rejected %d",bitrate_mbps,rejected_mbps);
            }
        }
        if(!encoder) create_encoder();
        if (pocketxr_stream_keyframe_requested()) {
            if (!encoder->request_keyframe()) __android_log_print(ANDROID_LOG_WARN,"PocketXRRuntime","Encoder did not accept keyframe request");
        }
        pocketxr_stream_frame(static_cast<int>(frames),layers);
        const comp_layer *projection = nullptr;
        for (uint32_t i = 0; i < layers.layer_count; ++i) {
            auto type = layers.layers[i].data.type;
            if (type == XRT_LAYER_PROJECTION || type == XRT_LAYER_PROJECTION_DEPTH) {
                if (!projection) projection = &layers.layers[i];
            } else if (type != XRT_LAYER_QUAD) throw std::runtime_error("Unsupported compositor layer type");
        }
        static constexpr std::array<float,16> fullscreen{-1,-1,0,1, 1,-1,0,1, -1,1,0,1, 1,1,0,1};
        const auto output=pocketxr_phone_output();
        using Clock=std::chrono::steady_clock;
        const auto start=output.window?Clock::now():Clock::time_point{};
        bool copy=false;
        encoder->submit(static_cast<int>(frames), [&](int eye) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
            if(layout==PocketXRVideoLayout::SideBySide) {glEnable(GL_SCISSOR_TEST);glScissor(eye*eye_width,0,eye_width,eye_height);}
            glClearColor(0.f,0.f,0.f,1.f); glClear(GL_COLOR_BUFFER_BIT);
            for (uint32_t i = 0; i < layers.layer_count; ++i) {
                const auto &layer = layers.layers[i];
                auto type = layer.data.type;
                if (type == XRT_LAYER_PROJECTION || type == XRT_LAYER_PROJECTION_DEPTH) {
                    const auto &view = type == XRT_LAYER_PROJECTION ? layer.data.proj.v[eye] : layer.data.depth.v[eye];
                    draw_image(layer.sc_array[eye], view.sub, layer.data, fullscreen);
                } else if (projection) {
                    const auto &quad = layer.data.quad;
                    if ((quad.visibility == XRT_LAYER_EYE_VISIBILITY_LEFT_BIT && eye == 1) ||
                        (quad.visibility == XRT_LAYER_EYE_VISIBILITY_RIGHT_BIT && eye == 0)) continue;
                    const auto &view = projection->data.type == XRT_LAYER_PROJECTION ? projection->data.proj.v[eye] : projection->data.depth.v[eye];
                    draw_image(layer.sc_array[0], quad.sub, layer.data, quad_corners(quad, view));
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
        });
        // The multi-compositor may release and reuse source images on return.
        // Wait for our GPU reads before allowing that reuse.
        encoder->with_context([&] {
            glFinish();
            if(copy) preview->publish();
            else if(!output.window && preview) preview.reset();
            while (textures.size() > 32) {
                auto old = std::min_element(textures.begin(), textures.end(), [](const auto &a, const auto &b) { return a.second.used < b.second.used; });
                delete_texture(old->second); textures.erase(old);
            }
        });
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
                    << ",\"layer_count\":" << layers.layer_count << "}\n";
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
                        << ",\"fresh_frames\":" << fresh_frames << ",\"trailing_repeats\":" << trailing_repeats
                        << ",\"source_regressed\":" << (source_regressed ? "true" : "false")
                        << ",\"encoder_completed\":" << (encoders_completed && !failed && !segments.empty() ? "true" : "false") << ",\"segments\":[";
                for(size_t i=0;i<segments.size();++i) {if(i) summary<<',';summary<<segments[i];}
                summary << "]}\n";
            }
        } catch (const std::exception &error) { __android_log_print(ANDROID_LOG_ERROR, "PocketXRRuntime", "Render shutdown: %s", error.what()); }
    }
};
std::unique_ptr<Renderer> renderer;
}
extern "C" xrt_result_t pocketxr_render_layers(const comp_layer_accum *layers) {
    try { if (!renderer) renderer = std::make_unique<Renderer>(); renderer->render(*layers); return XRT_SUCCESS; }
    catch (const std::exception &error) {
        if (renderer) renderer->mark_failed();
        __android_log_print(ANDROID_LOG_ERROR, "PocketXRRuntime", "Render: %s", error.what()); return XRT_ERROR_VULKAN;
    }
}
extern "C" void pocketxr_render_shutdown() { renderer.reset(); }
