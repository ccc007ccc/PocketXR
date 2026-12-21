// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview.h"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace {
std::mutex output_mutex;
PhoneOutput current;
std::atomic<bool> enabled{};
std::atomic<int> swaps{},last_mode{},last_limit{};
using Clock=std::chrono::steady_clock;
void warn(const char *text) {
    __android_log_print(ANDROID_LOG_WARN,"PocketXRPreview","%s",text);
}
}
PhoneOutput PhoneOutput::scaled(int mode,int w,int h) {
    if(mode<1 || mode>2 || w<=0 || h<=0) return {};
    float scale=std::min(512.f/w,544.f/h);
    return {{},mode,std::max(2,int(w*scale)&~1),std::max(2,int(h*scale)&~1)};
}
void pocketxr_publish_output(PhoneOutput output) {
    std::lock_guard lock(output_mutex);
    current=std::move(output);
    enabled.store(current.window!=nullptr,std::memory_order_release);
}
PhoneOutput pocketxr_phone_output() {
    if(!enabled.load(std::memory_order_acquire)) return {};
    std::lock_guard lock(output_mutex);
    return current;
}
PreviewStatistics pocketxr_take_preview_statistics() {
    int count=swaps.exchange(0);
    return {count?last_mode.load():0,count,count?last_limit.load():0};
}

struct PhonePreview::Impl {
    EGLDisplay display=EGL_NO_DISPLAY;
    EGLConfig config{};
    EGLContext source=EGL_NO_CONTEXT;
    GLuint texture=0,fbo=0;
    GLsync ready=nullptr, read_done=nullptr;
    int w=0,h=0,limit=24;
    bool fault=false,copying=false;
    Clock::time_point next{};
    std::thread thread;
    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<bool> busy{};
    std::atomic<uint64_t> shown{};
    bool stop=false,queued=false;
    PhoneOutput pending;

    bool init() {
        display=eglGetCurrentDisplay();
        source=eglGetCurrentContext();
        EGLint id=0,count=0;
        if(!eglQueryContext(display,source,EGL_CONFIG_ID,&id)) return false;
        EGLint config_args[]={EGL_CONFIG_ID,id,EGL_NONE};
        if(!eglChooseConfig(display,config_args,&config,1,&count) || !count) return false;
        glGenFramebuffers(1,&fbo);
        glGenTextures(1,&texture);
        try { thread=std::thread([this]{present();}); }
        catch(...) { return false; }
        return true;
    }
    ~Impl() {
        { std::lock_guard lock(mutex); stop=true; }
        changed.notify_one();
        if(thread.joinable()) thread.join();
        if(ready) glDeleteSync(ready);
        if(read_done) glDeleteSync(read_done);
        if(fbo) glDeleteFramebuffers(1,&fbo);
        if(texture) glDeleteTextures(1,&texture);
    }
    // Only this thread touches the preview window or waits on its buffer queue.
    void present() {
        const EGLint attrs[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
        EGLContext gl=eglCreateContext(display,config,source,attrs);
        EGLSurface surface=EGL_NO_SURFACE;
        std::shared_ptr<ANativeWindow> window;
        GLuint read=0;
        auto release=[&] {
            if(surface!=EGL_NO_SURFACE) {
                eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
                eglDestroySurface(display,surface);
                surface=EGL_NO_SURFACE;
            }
            window.reset();
        };
        if(gl==EGL_NO_CONTEXT) { warn("Shared EGL context unavailable"); eglReleaseThread(); return; }
        while(true) {
            std::unique_lock lock(mutex);
            changed.wait(lock,[&]{return stop || queued;});
            if(stop) break;
            queued=false;
            PhoneOutput target=std::move(pending);
            lock.unlock();
            if(window!=target.window) {
                release();
                if(target.window) {
                    window=target.window;
                    surface=eglCreateWindowSurface(display,config,window.get(),nullptr);
                    if(surface==EGL_NO_SURFACE || !eglMakeCurrent(display,surface,surface,gl)) {
                        warn("Cannot attach preview window");
                        release();
                    } else {
                        eglSwapInterval(display,0);
                        if(!read) glGenFramebuffers(1,&read);
                    }
                }
            }
            if(window) {
                if(ready) glWaitSync(ready,0,GL_TIMEOUT_IGNORED);
                EGLint width=0,height=0;
                eglQuerySurface(display,surface,EGL_WIDTH,&width);
                eglQuerySurface(display,surface,EGL_HEIGHT,&height);
                glBindFramebuffer(GL_READ_FRAMEBUFFER,read);
                glFramebufferTexture2D(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
                glBlitFramebuffer(0,0,w,h,0,0,width,height,GL_COLOR_BUFFER_BIT,GL_LINEAR);
                read_done=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
                if(read_done) glFlush();
                else glFinish(); // Driver failed to allocate a fence.
                if(glGetError()==GL_NO_ERROR && eglSwapBuffers(display,surface)) {
                    ++shown;
                    last_mode=target.mode; last_limit=limit; ++swaps;
                }
                else release();
            }
            busy.store(false,std::memory_order_release);
        }
        release();
        eglDestroyContext(display,gl);
        eglReleaseThread();
    }
};
PhonePreview::PhonePreview():impl(std::make_unique<Impl>()) {}
PhonePreview::~PhonePreview()=default;
bool PhonePreview::begin(const PhoneOutput& output,int fps) {
    auto &p=*impl;
    if(p.fault || !output.window || p.busy.load(std::memory_order_acquire)) return false;
    auto now=Clock::now();
    if(now<p.next) return false;
    if(p.read_done) {
        // Skip a preview if the phone GPU is still reading the shared texture.
        auto status=glClientWaitSync(p.read_done,0,0);
        if(status==GL_TIMEOUT_EXPIRED) return false;
        if(status==GL_WAIT_FAILED) {
            glGetError();
            p.fault=true;
            warn("Preview fence unavailable");
            return false;
        }
        glDeleteSync(p.read_done);
        p.read_done=nullptr;
    }
    if(p.ready) { glDeleteSync(p.ready); p.ready=nullptr; }
    p.limit=std::clamp(fps,1,24);
    const auto interval=std::chrono::nanoseconds(1000000000/p.limit);
    p.next=(now-p.next>=interval?now:p.next)+interval;
    if(!p.fbo && !p.init()) { p.fault=true; warn("Preview disabled"); return false; }
    if(p.w!=output.width*output.mode || p.h!=output.height) {
        p.w=output.width*output.mode;
        p.h=output.height;
        GLint bound=0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&bound);
        glBindTexture(GL_TEXTURE_2D,p.texture);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,p.w,p.h,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
        glBindTexture(GL_TEXTURE_2D,bound);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,p.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,p.texture,0);
        bool ok=glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
        if(glGetError()!=GL_NO_ERROR || !ok) { p.fault=true; warn("Preview framebuffer unavailable"); return false; }
    }
    p.pending=output;
    p.copying=true;
    return true;
}
void PhonePreview::copy_eye(int eye,int width,int height,bool side_by_side) {
    auto &p=*impl;
    if(!p.copying || (eye==0 && p.pending.mode==1)) return;
    const int src=side_by_side?eye*width:0;
    const int dst=p.pending.mode==2?eye*p.pending.width:0;
    // The encoder draw callback leaves the fully composited eye in the default
    // framebuffer. In side-by-side mode its scissor would clip the smaller copy.
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,p.fbo);
    glBlitFramebuffer(src,0,src+width,height,dst,0,dst+p.pending.width,p.h,GL_COLOR_BUFFER_BIT,GL_LINEAR);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    if(glGetError()!=GL_NO_ERROR) { p.copying=false; p.fault=true; warn("Preview blit failed"); }
}
void PhonePreview::publish() {
    auto &p=*impl;
    if(!p.copying) return;
    p.copying=false;
    p.ready=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
    if(p.ready) glFlush();
    else { glGetError(); glFinish(); }
    p.busy.store(true,std::memory_order_release);
    { std::lock_guard lock(p.mutex); p.queued=true; }
    p.changed.notify_one();
}
uint64_t PhonePreview::presented() const { return impl->shown.load(); }
