// SPDX-License-Identifier: GPL-3.0-or-later
#include "v4l2_encoder.h"
#include "v4l2_gpu_timer.h"
#include "v4l2_channel.h"
#include "surface_client.h"
#include "layer_program.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <sys/system_properties.h>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

namespace pocketxr {
namespace {
using namespace v4l2;
using namespace std::chrono_literals;
using Clock=std::chrono::steady_clock;
std::string option(const char *name) {
    char value[PROP_VALUE_MAX]{};
    __system_property_get(name,value);
    return value;
}
int64_t timestamp() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}
// Pack four luma samples on two rows and two averaged chroma pairs at a
// time. GL's lower-left origin is inverted for top-down NV12.
std::string conversion_shader(bool direct,bool array=false) {
    std::string source=R"gl(#version 310 es
precision highp float;
precision highp int;
layout(local_size_x=16,local_size_y=8) in;
layout(std430,binding=0) writeonly buffer YUV { uint dst[]; };
uniform int pitch,rows;
uniform vec2 output_size;
)gl";
    if(direct) {
        source+="uniform float flip,gamma,slice,use_alpha,straight; uniform vec4 rectangle,scale,bias;\n";
        source+=array ?
            "layout(binding=0) uniform highp sampler2DArray image; vec4 sampleEye(vec2 p){return textureLod(image,vec3(p,slice),0.);}\n" :
            "layout(binding=0) uniform highp sampler2D image; vec4 sampleEye(vec2 p){return textureLod(image,p,0.);}\n";
        source+=layer_filter;
        // Preserve the intermediate RGBA8 quantization before chroma averaging.
        source+=R"gl(
vec3 pixel(ivec2 p) {
    vec4 c=filterLayer((vec2(p)+.5)/output_size);
    c.a=mix(1.,c.a,use_alpha);
    c=clamp(c*scale+bias,0.,1.);
    // GL_ONE (premultiplied) or GL_SRC_ALPHA over a black destination.
    return roundEven(c.rgb*mix(1.,c.a,straight)*255.)/255.;
})gl";
    } else source+=R"gl(
layout(binding=0) uniform highp sampler2D image;
vec3 pixel(ivec2 p) { return texelFetch(image,p,0).rgb; }
)gl";
    source+=R"gl(
float luma(vec3 c) { return (16.+219.*dot(c,vec3(.2126,.7152,.0722)))/255.; }
vec2 chroma(vec3 c) {
    return (vec2(128.)+224.*vec2(dot(c,vec3(-.114572,-.385428,.5)),dot(c,vec3(.5,-.454153,-.045847))))/255.;
}
)gl";
    if(direct) source+=R"gl(
// Run the expensive projection filter once per lane. The first 16 lanes
// pack the 16x8 tile. Partial edge groups must all reach the barrier.
shared vec3 tile[128];
void main() {
    ivec2 size=ivec2(output_size);
    int i=int(gl_LocalInvocationIndex);
    ivec2 p=ivec2(gl_GlobalInvocationID.xy);
    if(p.x<size.x && p.y<size.y) tile[i]=pixel(ivec2(p.x,size.y-1-p.y));
    barrier();
    if(i>=16) return;
    int x=int(gl_WorkGroupID.x)*4+(i%4), y=int(gl_WorkGroupID.y)*4+(i/4);
    if(x*4>=size.x || y*2>=size.y) return;
    int j=(i/4)*32+(i%4)*4;
    vec3 a=tile[j], b=tile[j+1], e=tile[j+16], f=tile[j+17];
    if(x*4+2<size.x) j+=2;
    vec3 c=tile[j], d=tile[j+1], g=tile[j+16], h=tile[j+17];
)gl";
    else source+=R"gl(
void main() {
    ivec2 size=ivec2(output_size);
    int x=int(gl_GlobalInvocationID.x), y=int(gl_GlobalInvocationID.y);
    if(x*4>=size.x || y*2>=size.y) return;
    ivec2 p=ivec2(x*4,size.y-1-y*2);
    vec3 a=pixel(p), b=pixel(p+ivec2(1,0));
    vec3 e=pixel(p+ivec2(0,-1)), f=pixel(p+ivec2(1,-1));
    p.x=min(p.x+2,size.x-2);
    vec3 c=pixel(p), d=pixel(p+ivec2(1,0));
    vec3 g=pixel(p+ivec2(0,-1)), h=pixel(p+ivec2(1,-1));
)gl";
    return source+R"gl(
    dst[2*y*pitch+x]=packUnorm4x8(vec4(luma(a),luma(b),luma(c),luma(d)));
    dst[(2*y+1)*pitch+x]=packUnorm4x8(vec4(luma(e),luma(f),luma(g),luma(h)));
    dst[(rows+y)*pitch+x]=packUnorm4x8(vec4(chroma((a+b+e+f)*.25),chroma((c+d+g+h)*.25)));
})gl";
}

class V4L2Encoder final : public V4L2VideoEncoder {
    struct Timing {
        int64_t draw=0,dispatch=0,wait=0,ready=0,submitted=0;
        unsigned depth=0,limit=0;
        bool direct=false,fenced=false;
    };
    struct Slot {
        GLuint storage=0;
        AHardwareBuffer *buffer=nullptr;
        bool queued=false;
        int64_t pts=0;
        Timing timing;
        unsigned frame=0;
        ~Slot() { if(buffer) AHardwareBuffer_release(buffer); }
    } buffers[2][slots];
    EGLDisplay display=EGL_NO_DISPLAY;
    EGLContext context=EGL_NO_CONTEXT;
    EGLSurface surface=EGL_NO_SURFACE;
    GLuint rgba=0,fbo=0,program=0;
    struct Input {
        GLuint program=0;
        GLint rectangle=-1,flip=-1,gamma=-1,slice=-1,alpha=-1,straight=-1,scale=-1,bias=-1;
    } inputs[2];
    unsigned pitch=0,rows=0;
    bool direct=false,allow_direct=false,compile_failed=false;
    const std::string fusion_mode=option("debug.pocketxr.fuse");
    Config config;
    Fd channel;
    std::thread output;
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::string failure;
    Kind rate=Applied;
    bool force[2]{},finished=false,done=false;
    unsigned pending[2]{};
    Backlog backlog[2];
    const std::string fence_mode=option("debug.pocketxr.fence");
    bool capture=false;
    V4L2GpuTimer gpu;
    const std::string queue_mode=option("debug.pocketxr.queue");
    const std::string operating_mode=option("debug.pocketxr.oprate");
    Statistics stats{};
    std::ofstream video[2],journal[2];
    uint64_t offset[2]{};
    const PocketXRCodecHooks &hooks;

    GLuint make_program(bool fused,bool array=false) {
        GLuint cs=shader(GL_COMPUTE_SHADER,conversion_shader(fused,array).c_str());
        GLuint id=glCreateProgram(); glAttachShader(id,cs); glLinkProgram(id); glDeleteShader(cs);
        GLint linked=0; glGetProgramiv(id,GL_LINK_STATUS,&linked);
        if(!linked) { glDeleteProgram(id); throw std::runtime_error("NV12 compute shader link failed"); }
        glUseProgram(id);
        glUniform1i(glGetUniformLocation(id,"pitch"),pitch);
        glUniform1i(glGetUniformLocation(id,"rows"),rows);
        glUniform2f(glGetUniformLocation(id,"output_size"),config.width,config.height);
        return id;
    }
    void setup_gl() {
        display=eglGetDisplay(EGL_DEFAULT_DISPLAY);
        EGLConfig cfg{}; EGLint count=0;
        const EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT|EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,
            EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
        require(eglInitialize(display,nullptr,nullptr) && eglChooseConfig(display,attrs,&cfg,1,&count) && count,"No EGL pbuffer config");
        const EGLint ctx[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
        const EGLint pbuffer[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE};
        context=eglCreateContext(display,cfg,EGL_NO_CONTEXT,ctx);
        surface=eglCreatePbufferSurface(display,cfg,pbuffer);
        require(context && surface,"Cannot create V4L2 GL context");
        with_context([&]{
            glGenTextures(1,&rgba); glBindTexture(GL_TEXTURE_2D,rgba);
            glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,config.width,config.height);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glGenFramebuffers(1,&fbo); glBindFramebuffer(GL_FRAMEBUFFER,fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,rgba,0);
            require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE && !glGetError(),"V4L2 render target unavailable");
        });
    }
    void allocate(const Message &layout) {
        const auto stride=layout.frame;
        rows=layout.flags;
        require(layout.kind==Layout && stride>=config.width && !(stride%4) && rows>=config.height &&
            rows<=4096 && uint64_t(stride)*rows*3/2<=layout.bytes && layout.bytes<=max_bytes,"Invalid NV12 layout");
        auto native=reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(eglGetProcAddress("eglGetNativeClientBufferANDROID"));
        auto storage=reinterpret_cast<PFNGLBUFFERSTORAGEEXTERNALEXTPROC>(eglGetProcAddress("glBufferStorageExternalEXT"));
        require(native && storage,"Missing external buffer extensions");
        pitch=stride/4;
        program=make_program(false);
        for(auto &eye:buffers) for(auto &slot:eye) {
            AHardwareBuffer_Desc desc{};
            desc.width=layout.bytes; desc.height=desc.layers=1; desc.format=AHARDWAREBUFFER_FORMAT_BLOB;
            desc.usage=AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER|AHARDWAREBUFFER_USAGE_CPU_READ_RARELY;
            require(!AHardwareBuffer_allocate(&desc,&slot.buffer),"Cannot allocate GPU NV12 buffer");
            glGenBuffers(1,&slot.storage); glBindBuffer(GL_SHADER_STORAGE_BUFFER,slot.storage);
            storage(GL_SHADER_STORAGE_BUFFER,0,layout.bytes,native(slot.buffer),0);
            require(!glGetError(),"Cannot import GPU NV12 buffer");
            require(!AHardwareBuffer_sendHandleToUnixSocket(slot.buffer,channel.value),"Cannot send DMA-BUF to helper");
        }
    }
    void drain() {
        try {
            std::vector<uint8_t> bytes;
            for(;;) {
                auto m=next(channel.value);
                if(m.kind==Done) {
                    std::lock_guard lock(mutex);
                    done=true; changed.notify_all(); return;
                }
                if(m.kind==Applied || m.kind==Rejected) {
                    std::lock_guard lock(mutex);
                    rate=m.kind; changed.notify_all(); continue;
                }
                require(m.eye<2 && m.slot<slots,"Invalid V4L2 slot");
                auto &slot=buffers[m.eye][m.slot];
                if(m.kind==Release) {
                    std::lock_guard lock(mutex);
                    slot.queued=false; changed.notify_all(); continue;
                }
                require(m.kind==Encoded && m.bytes && m.bytes<=max_bytes,"Invalid V4L2 output");
                bytes.resize(m.bytes); receive(channel.value,bytes.data(),m.bytes);
                const auto end=timestamp();
                Timing timing;
                {
                    std::lock_guard lock(mutex);
                    if(!slot.pts || slot.pts!=m.pts || slot.frame!=m.frame) {
                        ++stats.unmatched[m.eye]; throw std::runtime_error("V4L2 output does not match input");
                    }
                    timing=slot.timing;
                    require(timing.submitted<=m.qbuf_ns && m.qbuf_ns<=m.dqbuf_ns && m.dqbuf_ns<=end,
                            "Invalid V4L2 helper timing");
                    backlog[m.eye].observe(end-timing.submitted,1'000'000'000/config.hz,timing.depth);
                    slot.pts=0; --pending[m.eye]; ++stats.output[m.eye]; changed.notify_all();
                }
                if(hooks.encoded) hooks.encoded({int(m.eye),int(m.frame),m.pts,m.pts*1000,end,m.flags,bytes.data(),m.bytes});
                if(video[m.eye].is_open()) {
                    video[m.eye].write(reinterpret_cast<const char *>(bytes.data()),m.bytes);
                    journal[m.eye]<<"{\"frame\":"<<m.frame<<",\"pts_us\":"<<m.pts<<",\"received_ns\":"<<end
                        <<",\"draw_ns\":"<<timing.draw<<",\"dispatch_ns\":"<<timing.dispatch
                        <<",\"wait_ns\":"<<timing.wait<<",\"ready_ns\":"<<timing.ready<<",\"submitted_ns\":"<<timing.submitted
                        <<",\"qbuf_ns\":"<<m.qbuf_ns<<",\"dqbuf_ns\":"<<m.dqbuf_ns<<",\"depth\":"<<timing.depth
                        <<",\"limit\":"<<timing.limit<<",\"fenced\":"<<timing.fenced<<",\"direct\":"<<timing.direct
                        <<",\"operating_hz\":"<<m.operating_hz
                        <<",\"offset\":"<<offset[m.eye]<<",\"bytes\":"<<m.bytes<<",\"flags\":"<<m.flags<<"}\n";
                    offset[m.eye]+=m.bytes;
                    require(video[m.eye] && journal[m.eye],"V4L2 capture write failed");
                }
            }
        } catch(const std::exception &e) {
            std::lock_guard lock(mutex);
            failure=e.what(); changed.notify_all();
            __android_log_print(ANDROID_LOG_WARN,"PocketXRV4L2","Output: %s",e.what());
        }
    }
    unsigned limit(unsigned eye) const {
        if(queue_mode.empty() || queue_mode=="adaptive") return backlog[eye].capacity();
        return queue_mode=="2" ? 2 : 3;
    }
    int available(unsigned eye) const {
        if(pending[eye]>=limit(eye)) return -1;
        for(unsigned i=0;i<slots;++i) if(!buffers[eye][i].queued && !buffers[eye][i].pts) return int(i);
        return -1;
    }
public:
    V4L2Encoder(const pocketxr_stream_profile &p,const PocketXRCodecHooks &observer,bool hevc)
        :config{.width=uint32_t(p.eye_width),.height=uint32_t(p.eye_height),.hz=uint32_t(p.refresh_hz),
                .mbps=uint32_t(p.total_bitrate_mbps),.seconds=uint32_t(p.keyframe_seconds),.hevc=hevc},hooks(observer) {}
    void start(const std::string &directory) {
        require(config.valid(),"V4L2 settings out of range");
        capture=!directory.empty();
        setup_gl();
        {
            int pair[2];
            require(!socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,pair),"V4L2 socketpair failed");
            channel.value=pair[0]; Fd remote; remote.value=pair[1];
            timeouts(channel.value,3000);
            require(launch_v4l2_helper(remote.value),"PocketXR rejected the V4L2 helper request");
        }
        transfer(channel.value,&config,sizeof(config));
        auto layout=next(channel.value);
        with_context([&]{
            allocate(layout);
            if(capture) gpu.open(directory,option("debug.pocketxr.gputime"));
        });
        require(next(channel.value).kind==Ready,"V4L2 helper did not start both eyes");
        ControlReport controls[2];
        receive(channel.value,controls,sizeof(controls));
        if(!directory.empty()) {
            std::ofstream log(directory+"/v4l2-controls.jsonl");
            for(unsigned i=0;i<2;++i) {
                auto record=[&](const char *name,int expected,const ControlResult &c) {
                    log<<"{\"eye\":"<<i<<",\"control\":\""<<name<<"\",\"requested\":"<<expected
                       <<",\"set_errno\":"<<c.set_error<<",\"get_errno\":"<<c.get_error<<",\"actual\":"<<c.value
                       <<",\"verified\":"<<(c.verified(expected)?"true":"false")<<"}\n";
                };
                record("PRIORITY",0,controls[i].priority);
                record("LOWLATENCY_MODE",1,controls[i].low_latency);
            }
            require(bool(log),"Cannot write V4L2 control report");
        }
        if(!directory.empty()) for(int i=0;i<2;++i) {
            auto base=directory+"/eye-"+std::to_string(i);
            video[i].open(base+(config.hevc?".hevc":".h264"),std::ios::binary);
            journal[i].open(base+"-packets.jsonl");
            require(video[i] && journal[i],"Cannot open V4L2 capture files");
        }
        timeouts(channel.value,500);
        timeval idle{32,0};
        require(!setsockopt(channel.value,SOL_SOCKET,SO_RCVTIMEO,&idle,sizeof(idle)),"V4L2 receive timeout setup");
        output=std::thread([this]{drain();});
    }
    ~V4L2Encoder() override {
        finish();
        if(surface) eglDestroySurface(display,surface);
        if(context) eglDestroyContext(display,context);
    }
    void with_context(const std::function<void()> &operation) override {
        require(eglMakeCurrent(display,surface,surface,context),"Cannot bind V4L2 context");
        try { operation(); }
        catch(...) { glFinish(); eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT); throw; }
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    }
    bool can_submit(int) const override {
        std::lock_guard lock(mutex);
        if(!failure.empty()) throw EncoderDisconnected(failure);
        // Bound the wait even if a hung helper keeps the socket open. A
        // completed picture and a released DMA slot are separate events.
        const auto now=timestamp();
        for(const auto &eye:buffers) for(const auto &slot:eye)
            if((slot.queued || slot.pts) && now-slot.timing.submitted>1'000'000'000)
                throw EncoderDisconnected("V4L2 failed to return a buffer within one second");
        return available(0)>=0 && available(1)>=0;
    }
    bool accepts_projection() const override { return allow_direct; }
    bool projection(const Projection &source) override {
        if(!allow_direct) return false;
        auto &in=inputs[source.array];
        if(!in.program) {
            try { in.program=make_program(true,source.array); }
            catch(const std::runtime_error &e) {
                __android_log_print(ANDROID_LOG_WARN,"PocketXRV4L2","Using RGBA path: %s",e.what());
                allow_direct=false; compile_failed=true; return false;
            }
            in.rectangle=glGetUniformLocation(in.program,"rectangle");
            in.flip=glGetUniformLocation(in.program,"flip");
            in.gamma=glGetUniformLocation(in.program,"gamma");
            in.slice=glGetUniformLocation(in.program,"slice");
            in.alpha=glGetUniformLocation(in.program,"use_alpha");
            in.straight=glGetUniformLocation(in.program,"straight");
            in.scale=glGetUniformLocation(in.program,"scale");
            in.bias=glGetUniformLocation(in.program,"bias");
        }
        glUseProgram(in.program);
        glActiveTexture(GL_TEXTURE0); glBindTexture(source.array?GL_TEXTURE_2D_ARRAY:GL_TEXTURE_2D,source.texture);
        glUniform4fv(in.rectangle,1,source.rect.data());
        glUniform4fv(in.scale,1,source.scale.data()); glUniform4fv(in.bias,1,source.bias.data());
        glUniform1f(in.flip,source.flip); glUniform1f(in.gamma,source.gamma); glUniform1f(in.slice,source.slice);
        glUniform1f(in.alpha,source.alpha); glUniform1f(in.straight,source.alpha && source.straight);
        direct=true;
        return true;
    }
    void submit(int frame,const std::function<void(int)> &draw) override {
        // Diagnostic ABBA blocks share the connection, scene and thermal state.
        const int block=(frame/32)%4;
        const bool alternate=capture && (block==1 || block==2);
        const bool timed=gpu.enabled(alternate);
        const bool pipeline=capture && fence_mode=="compare" ? alternate : fence_mode!="0";
        allow_direct=!compile_failed && (fusion_mode=="1" || (fusion_mode=="compare" && alternate));
        Message messages[2];
        {
            std::unique_lock lock(mutex);
            if(!changed.wait_for(lock,1s,[&]{return !failure.empty() || (available(0)>=0 && available(1)>=0);}))
                throw EncoderDisconnected("V4L2 input timeout");
            if(!failure.empty()) throw EncoderDisconnected(failure);
            for(unsigned i=0;i<2;++i) messages[i]={Frame,i,unsigned(available(i)),unsigned(frame),force[i]};
        }
        with_context([&]{
            struct Completion {
                GLsync sync=nullptr;
                ~Completion() { if(sync) glDeleteSync(sync); }
            } completion[2];
            Timing timing[2];
            for(auto &m:messages) {
                auto &t=timing[m.eye];
                m.operating_hz=operating_request(operating_mode,config.hz,capture,alternate);
                t.fenced=pipeline;
                t.draw=timestamp();
                if(timed) gpu.mark(3*m.eye);
                glBindFramebuffer(GL_FRAMEBUFFER,fbo);
                glViewport(0,0,config.width,config.height);
                direct=false;
                draw(m.eye);
                t.direct=direct;
                m.pts=timestamp()/1000;
                glBindFramebuffer(GL_FRAMEBUFFER,0);
                if(timed) gpu.mark(3*m.eye+1);
                if(!direct) {
                    glUseProgram(program); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,rgba);
                }
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,buffers[m.eye][m.slot].storage);
                if(direct) glDispatchCompute((config.width+15)/16,(config.height+7)/8,1);
                else glDispatchCompute((config.width+63)/64,(config.height+15)/16,1);
                glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT|GL_BUFFER_UPDATE_BARRIER_BIT);
                if(timed) gpu.mark(3*m.eye+2);
                t.dispatch=timestamp();
                if(pipeline) {
                    completion[m.eye].sync=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
                    if(!completion[m.eye].sync) throw EncoderDisconnected("Cannot fence NV12 output");
                    glFlush();
                }
            }
            if(glGetError()) throw EncoderDisconnected("GPU NV12 conversion failed");
            // Queue both GPU jobs first. Hand each DMA-BUF to the driver only
            // after its own writes complete. Keep source images until both do.
            for(auto &m:messages) {
                auto &t=timing[m.eye];
                t.wait=timestamp();
                if(pipeline) {
                    const auto status=glClientWaitSync(completion[m.eye].sync,0,1'000'000'000);
                    if(status!=GL_ALREADY_SIGNALED && status!=GL_CONDITION_SATISFIED)
                        throw EncoderDisconnected("NV12 GPU fence wait failed");
                } else if(!m.eye) glFinish();
                t.ready=timestamp();
                if(glGetError()) throw EncoderDisconnected("GPU NV12 synchronization failed");
                {
                    std::lock_guard lock(mutex);
                    auto &slot=buffers[m.eye][m.slot];
                    slot.queued=true; slot.pts=m.pts; slot.frame=m.frame;
                    t.depth=++pending[m.eye]; t.limit=limit(m.eye);
                    t.submitted=timestamp(); slot.timing=t;
                    ++stats.submitted[m.eye]; force[m.eye]=false;
                }
                try { post(channel.value,m); }
                catch(const std::exception &e) { throw EncoderDisconnected(e.what()); }
            }
            if(capture) gpu.record(frame,alternate);
        });
    }
    bool request_keyframe(unsigned eye) override {
        if(eye>=2 || finished) return false;
        force[eye]=true; return true;
    }
    int64_t swap_wait_ns(int) const override { return 0; }
    RateUpdate set_total_bitrate(int mbps) override {
        if(finished || mbps<10 || mbps>200) return RateUpdate::Rejected;
        std::unique_lock lock(mutex);
        rate=Rate;
        lock.unlock();
        try { post(channel.value,{Rate,0,0,0,0,unsigned(mbps)}); }
        catch(const std::exception &e) { throw EncoderDisconnected(e.what()); }
        lock.lock();
        if(!changed.wait_for(lock,500ms,[&]{return rate!=Rate || !failure.empty();}))
            throw EncoderDisconnected("V4L2 bitrate acknowledgement timeout");
        if(!failure.empty()) throw EncoderDisconnected(failure);
        return rate==Applied?RateUpdate::Applied:RateUpdate::Rejected;
    }
    bool finish(bool disconnected=false) override {
        if(!finished && output.joinable()) {
            try {
                post(channel.value,{Stop});
                std::unique_lock lock(mutex);
                changed.wait_for(lock,disconnected?50ms:1500ms,[&]{return done || !failure.empty();});
            } catch(...) {}
            shutdown(channel.value,SHUT_RDWR);
            output.join();
            for(int i=0;i<2;++i) stats.eos[i]=done && stats.submitted[i]==stats.output[i] && !stats.unmatched[i];
        }
        finished=true;
        return stats.eos[0] && stats.eos[1];
    }
    Statistics statistics() const override { return stats; }
};
}
std::unique_ptr<V4L2VideoEncoder> create_v4l2_encoder(const pocketxr_stream_profile &profile,
    const PocketXRCodecHooks &hooks,const std::string &directory,bool hevc) {
    auto encoder=std::make_unique<V4L2Encoder>(profile,hooks,hevc);
    encoder->start(directory);
    return encoder;
}
}
