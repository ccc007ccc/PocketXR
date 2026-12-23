// SPDX-License-Identifier: GPL-3.0-or-later
// Android device test: render the same synthetic source with the compositor's
// pass-through and downsample paths. No game assets, encoder or network.
#include "../../native/runtime/layer_program.h"
#include <EGL/egl.h>
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace pocketxr;
constexpr int W=2064,H=2208;
static double now_ms() {
    return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void compare(bool array, int w,int h) {
    auto p=program(array);
    std::vector<unsigned char> pattern(size_t(w)*h*4);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        int sample=128;
        if (y<h/4) sample=(x+y)%2 ? 220 : 36; // above the output Nyquist limit
        else if (y<h/2) sample=128+int(64*std::sin(2*M_PI*(x+.5)/6));
        else if (y<h*3/4) sample=128+int(64*std::sin(2*M_PI*(x+.5)/4));
        else if (x>w/2) sample=200;
        auto pixel=pattern.data()+(size_t(y)*w+x)*4;
        pixel[0]=pixel[1]=pixel[2]=sample; pixel[3]=255;
    }
    GLuint tex;
    glGenTextures(1,&tex);
    GLenum target=array ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    glBindTexture(target,tex);
    if(array) {
        glTexStorage3D(target,1,GL_RGBA8,w,h,2);
        glTexSubImage3D(target,0,0,0,1,w,h,1,GL_RGBA,GL_UNSIGNED_BYTE,pattern.data());
    } else glTexImage2D(target,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,pattern.data());
    glTexParameteri(target,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(target,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(target,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glUseProgram(p.id);
    constexpr float corners[]={-1,-1,0,1,1,-1,0,1,-1,1,0,1,1,1,0,1};
    glUniform4fv(p.corners,4,corners);
    glUniform4f(p.rectangle,0,0,1,1);
    glUniform1f(p.slice,1);
    glUniform4f(p.color_scale,1,1,1,1);
    glViewport(0,0,W,H);
    auto draw=[&](bool enabled) {
        glUniform2f(p.output_size,enabled?W:0,enabled?H:0);
        glDrawArrays(GL_TRIANGLES,0,6);
        glFinish();
        assert(glGetError()==GL_NO_ERROR);
    };
    std::vector<unsigned char> rows[2];
    double levels[2][3]{};
    for(int mode=0;mode<2;mode++) {
        draw(mode);
        rows[mode].resize(W*4*4);
        for(int i=0;i<4;i++) {
            auto data=rows[mode].data()+i*W*4;
            glReadPixels(0,(2*i+1)*H/8,W,1,GL_RGBA,GL_UNSIGNED_BYTE,data);
            assert(glGetError()==GL_NO_ERROR);
            if(i==3) {
                assert(data[0]==128 && data[4*(W-1)]==200);
                continue;
            }
            double sum=0;
            for(int x=16;x<W-16;x++) sum+=std::pow(int(data[4*x])-128,2);
            levels[mode][i]=std::sqrt(sum/(W-32));
        }
    }
    if(w==W) assert(rows[0]==rows[1]);
    if(w==3096) {
        assert(levels[1][0]<levels[0][0]*.85);
        assert(levels[1][1]>levels[0][1] && levels[1][2]>levels[0][2]);
    }
    std::vector<double> times[2];
    for(int i=0;i<68;i++) {
        int mode=(i%4==1 || i%4==2);
        auto start=now_ms();
        draw(mode);
        if(i>=8) times[mode].push_back(now_ms()-start);
    }
    for(int mode=0;mode<2;mode++) {
        std::ranges::sort(times[mode]);
        printf("%s %dx%d -> %dx%d %s checker_rms=%.2f medium_rms=%.2f fine_rms=%.2f draw_ms=%.3f p95=%.3f\n",
            array?"array":"2D",w,h,W,H,mode?"filtered":"linear",
            levels[mode][0],levels[mode][1],levels[mode][2],times[mode][15],times[mode][28]);
    }
    glDeleteTextures(1,&tex); glDeleteProgram(p.id);
}

int main() {
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    assert(eglInitialize(d,nullptr,nullptr));
    const EGLint config[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLConfig cfg{}; EGLint count=0;
    assert(eglChooseConfig(d,config,&cfg,1,&count) && count);
    const EGLint shape[]={EGL_WIDTH,W,EGL_HEIGHT,H,EGL_NONE};
    const EGLint version[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    EGLSurface surface=eglCreatePbufferSurface(d,cfg,shape);
    EGLContext ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,version);
    assert(eglMakeCurrent(d,surface,surface,ctx));
    for(bool array:{false,true}) {
        compare(array,W,H);
        compare(array,3096,3312);
        compare(array,4128,4416);
    }
    eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    eglDestroyContext(d,ctx);
    eglDestroySurface(d,surface);
    eglTerminate(d);
}
