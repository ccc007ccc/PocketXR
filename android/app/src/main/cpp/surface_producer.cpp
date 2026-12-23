// SPDX-License-Identifier: GPL-3.0-or-later
#include "surface_channel.h"
#include "layer_program.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <chrono>

namespace {
using namespace pocketxr;
int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
void check(bool ok, const char *what) {
    if (!ok) throw std::runtime_error(what);
}
struct Image {
    AHardwareBuffer *buffer = nullptr;
    EGLImage image = EGL_NO_IMAGE;
    GLuint texture = 0;
    uint32_t layers = 0;
    bool srgb = false;
    void clear(EGLDisplay display) {
        if (texture) glDeleteTextures(1, &texture);
        if (image) eglDestroyImage(display, image);
        if (buffer) AHardwareBuffer_release(buffer);
        *this = {};
    }
    void import(EGLDisplay display, int fd) {
        clear(display);
        check(AHardwareBuffer_recvHandleFromUnixSocket(fd, &buffer) == 0 && buffer, "receive buffer");
        AHardwareBuffer_Desc d{};
        AHardwareBuffer_describe(buffer, &d);
        layers = d.layers;
        check(layers > 0 && layers <= 2 && d.width <= 8192 && d.height <= 8192, "unsupported image");
        using Storage = void (*)(GLenum, GLeglImageOES, const GLint *);
        auto storage = reinterpret_cast<Storage>(eglGetProcAddress("glEGLImageTargetTexStorageEXT"));
        auto native = reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(eglGetProcAddress("eglGetNativeClientBufferANDROID"));
        check(storage && native, "buffer extensions");
        const EGLAttrib attrs[] = {EGL_IMAGE_PRESERVED, EGL_TRUE, EGL_NONE};
        image = eglCreateImage(display,EGL_NO_CONTEXT,EGL_NATIVE_BUFFER_ANDROID,native(buffer),attrs);
        check(image != EGL_NO_IMAGE, "import EGL image");
        GLenum target = layers == 2 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
        glGenTextures(1,&texture);
        glBindTexture(target,texture);
        storage(target,image,nullptr);
        glTexParameteri(target,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(target,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(target,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        GLint format = 0;
        glGetTexLevelParameteriv(target,0,GL_TEXTURE_INTERNAL_FORMAT,&format);
        srgb = format == GL_SRGB8_ALPHA8;
        check(glGetError() == GL_NO_ERROR, "texture storage");
    }
};
struct Producer {
    ANativeWindow *windows[2]{};
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surfaces[2]{};
    LayerProgram programs[2]{};
    Image images[surface_slots];
    PFNEGLPRESENTATIONTIMEANDROIDPROC present = nullptr;
    int width = 0, height = 0;
    ~Producer() {
        if (context) {
            if (eglGetCurrentContext() == context) {
                glFinish();
                for (auto &image : images) image.clear(display);
                eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
            }
            for (auto surface : surfaces) if (surface) eglDestroySurface(display,surface);
            eglDestroyContext(display,context);
            eglReleaseThread(); // Android UI shares the process display.
        }
        for (auto window : windows) if (window) ANativeWindow_release(window);
    }
    void init(JNIEnv *env,jobject left,jobject right) {
        windows[0] = ANativeWindow_fromSurface(env,left);
        windows[1] = ANativeWindow_fromSurface(env,right);
        check(windows[0] && windows[1],"codec windows");
        display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        check(display && eglInitialize(display,nullptr,nullptr),"EGL display");
        const EGLint attrs[] = {EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,
            EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_RECORDABLE_ANDROID,EGL_TRUE,EGL_NONE};
        EGLConfig config{};
        EGLint count = 0;
        check(eglChooseConfig(display,attrs,&config,1,&count) && count,"EGL config");
        const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
        context = eglCreateContext(display,config,EGL_NO_CONTEXT,version);
        present = reinterpret_cast<PFNEGLPRESENTATIONTIMEANDROIDPROC>(eglGetProcAddress("eglPresentationTimeANDROID"));
        check(context && present,"EGL context");
        for (int eye=0;eye<2;++eye) {
            auto surface = surfaces[eye] = eglCreateWindowSurface(display,config,windows[eye],nullptr);
            check(surface && eglMakeCurrent(display,surface,surface,context),"codec EGL surface");
            int w=0,h=0;
            check(eglQuerySurface(display,surface,EGL_WIDTH,&w) && eglQuerySurface(display,surface,EGL_HEIGHT,&h)
                && w>=640 && h>=640 && w<=4096 && h<=4096 && (!eye || (width==w && height==h)),"surface size");
            width=w; height=h;
            eglSwapInterval(display,0);
        }
        programs[0] = program(false);
        programs[1] = program(true);
    }
    void draw(const SurfaceFrame &frame,const SurfaceFrame::Eye &v) {
        static constexpr GLfloat corners[] = {-1,-1,0,1, 1,-1,0,1, -1,1,0,1, 1,1,0,1};
        auto &image = images[v.slot];
        check(v.layer < image.layers,"array slice");
        auto &p = programs[image.layers == 2];
        glUseProgram(p.id);
        glBindTexture(image.layers == 2 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D,image.texture);
        glUniform4fv(p.corners,4,corners);
        glUniform4f(p.rectangle,v.x,v.y,v.w,v.h);
        glUniform2f(p.output_size,float(width),float(height));
        glUniform1f(p.flip,v.flip ? 0.f : 1.f);
        glUniform1f(p.slice,float(v.layer));
        glUniform1f(p.gamma,!v.srgb || image.srgb ? 1.f : 0.f);
        glUniform1f(p.use_alpha,frame.alpha ? 1.f : 0.f);
        glUniform4fv(p.color_scale,1,frame.scale);
        glUniform4fv(p.color_bias,1,frame.bias);
        if (frame.alpha) {
            glEnable(GL_BLEND);
            glBlendFunc(frame.straight ? GL_SRC_ALPHA : GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        } else glDisable(GL_BLEND);
        glDrawArrays(GL_TRIANGLES,0,6);
        check(glGetError()==GL_NO_ERROR,"draw eye");
    }
    void loop(int fd) {
        check(set_timeouts(fd,5000),"socket timeout");
        if (!send_message(fd,SurfaceDone{})) return;
        SurfaceFrame frame;
        while (receive_message(fd,frame) && frame.timestamp > 0) {
            SurfaceDone done{frame.timestamp};
            for (int eye=0;eye<2;++eye) {
                const auto &v = frame.eyes[eye];
                auto surface = surfaces[eye];
                check(eglMakeCurrent(display,surface,surface,context),"bind encoder");
                glViewport(0,0,width,height);
                glClearColor(0.f,0.f,0.f,1.f);
                glClear(GL_COLOR_BUFFER_BIT);
                if (v.slot != surface_slots) {
                    check(v.slot < surface_slots,"buffer slot");
                    if (v.upload) images[v.slot].import(display,fd);
                    draw(frame,v);
                }
                check(present(display,surface,frame.timestamp),"timestamp");
                auto start = now_ns();
                check(eglSwapBuffers(display,surface),"queue video");
                done.swap[eye]=now_ns()-start;
            }
            // Acknowledge only after both reads. The runtime holds both XR
            // swapchain images until this reply, including the array case.
            auto start = now_ns();
            glFinish();
            done.wait = now_ns()-start;
            if (!send_message(fd,done)) return;
        }
    }
};
}
extern "C" JNIEXPORT void JNICALL Java_org_pocketxr_VideoProducer_run(
        JNIEnv *env,jclass,jobject left,jobject right,jint fd) {
    try {
        Producer producer;
        producer.init(env,left,right);
        producer.loop(fd);
    } catch (const std::exception &error) {
        __android_log_print(ANDROID_LOG_WARN,"PocketXRRuntime","Video producer: %s",error.what());
    }
}
