// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_foveation.h"
#include "foveation.h"
#include "profile.h"
#include "client/comp_gl_client.h"
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <android/log.h>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>

namespace {
using namespace pocketxr;
struct Pattern {
    uint64_t chain[2]{};
    uint32_t layer[2]{};
    Fovea focus[2]{};
    int level=0;
    bool accepted=false;
    bool matches(const Pattern &other) const {
        if (level!=other.level) return false;
        for (int i=0;i<2;++i)
            if (chain[i]!=other.chain[i] || layer[i]!=other.layer[i] ||
                std::abs(focus[i].x-other.focus[i].x)>.002f ||
                std::abs(focus[i].y-other.focus[i].y)>.002f ||
                std::abs(focus[i].rx-other.focus[i].rx)>.002f ||
                std::abs(focus[i].ry-other.focus[i].ry)>.002f) return false;
        return true;
    }
};
std::mutex guard;
std::map<xrt_compositor *,EGLContext> bindings;
// Multiple projection layers can alternate between different swapchains.
// Only retain IDs and parameters, never textures or runtime pointers.
std::map<uint64_t,Pattern> applied;
std::atomic<int> status{0};

bool supported() {
    GLint count=0;
    glGetIntegerv(GL_NUM_EXTENSIONS,&count);
    for (int i=0;i<count;++i) {
        auto ext=reinterpret_cast<const char *>(glGetStringi(GL_EXTENSIONS,i));
        if (ext && !std::strcmp(ext,"GL_QCOM_texture_foveated")) return true;
    }
    return false;
}

// Preserve the active texture unit's bindings and the game's GL error queue.
// Never use a subsampled layout on images exported to the encoder.
bool configure(struct client_gl_swapchain **chains,const Pattern &pattern) {
    auto apply=reinterpret_cast<PFNGLTEXTUREFOVEATIONPARAMETERSQCOMPROC>(
        eglGetProcAddress("glTextureFoveationParametersQCOM"));
    if (!apply || !supported()) return false;
    constexpr GLint enable=GL_FOVEATION_ENABLE_BIT_QCOM;
    bool ok=true;
    for (int eye=0;eye<2;++eye) {
        const auto &sc=*chains[eye];
        auto target=sc.tex_target;
        GLint binding=0;
        glGetIntegerv(target==GL_TEXTURE_2D_ARRAY ? GL_TEXTURE_BINDING_2D_ARRAY : GL_TEXTURE_BINDING_2D,&binding);
        for (unsigned i=0;i<sc.base.base.image_count;++i) {
            const auto texture=sc.base.images[i];
            glBindTexture(target,texture);
            GLint caps=0;
            glGetTexParameteriv(target,GL_TEXTURE_FOVEATED_FEATURE_QUERY_QCOM,&caps);
            GLint points=0;
            glGetTexParameteriv(target,GL_TEXTURE_FOVEATED_NUM_FOCAL_POINTS_QUERY_QCOM,&points);
            if (!(caps & enable) || points<1) { ok=false; break; }
            // GL_QCOM_texture_foveated makes the enable bit sticky. Use a
            // density floor of 1 on every slot to restore full-rate shading.
            const float floor=pattern.level ? .25f : 1.f;
            if (pattern.level) {
                GLint bits=caps & (enable|GL_FOVEATION_SCALED_BIN_METHOD_BIT_QCOM);
                glTexParameteri(target,GL_TEXTURE_FOVEATED_FEATURE_BITS_QCOM,bits);
                // Fit the full-rate region on the Adreno test chart.
                // QCOM rounds the reference density to hardware tiles.
                const float area=1.f;
                const float scale=std::sqrt(1.f+area);
                for (int j=0;j<points;++j) {
                    // Some multiview drivers use the same bins for both
                    // layers. Protect both optical centres on each layer.
                    const bool multi=chains[0]==chains[1];
                    auto f=pattern.focus[multi && points>=2 ? j%2 : eye];
                    if (multi && points==1) {
                        const auto &b=pattern.focus[1-eye];
                        f.rx+=.5f*std::abs(b.x-f.x);
                        f.ry+=.5f*std::abs(b.y-f.y);
                        f.x=(f.x+b.x)*.5f;
                        f.y=(f.y+b.y)*.5f;
                    }
                    apply(texture,pattern.layer[eye],j,2*f.x-1,2*f.y-1,scale/f.rx,scale/f.ry,area);
                }
            }
            glTexParameterf(target,GL_TEXTURE_FOVEATED_MIN_PIXEL_DENSITY_QCOM,floor);
            GLint actual=0;
            GLfloat density=0;
            glGetTexParameteriv(target,GL_TEXTURE_FOVEATED_FEATURE_BITS_QCOM,&actual);
            glGetTexParameterfv(target,GL_TEXTURE_FOVEATED_MIN_PIXEL_DENSITY_QCOM,&density);
            if ((pattern.level && !(actual & enable)) ||
                (pattern.level ? density>=1.f : density<1.f)) { ok=false; break; }
        }
        glBindTexture(target,binding);
        if (!ok) break;
    }
    if (!ok) {
        // Never leave one eye or only some slots at a different rate.
        for (int eye=0;eye<2;++eye) {
            const auto &sc=*chains[eye];
            GLint binding=0;
            glGetIntegerv(sc.tex_target==GL_TEXTURE_2D_ARRAY ? GL_TEXTURE_BINDING_2D_ARRAY : GL_TEXTURE_BINDING_2D,&binding);
            for (unsigned i=0;i<sc.base.base.image_count;++i) {
                glBindTexture(sc.tex_target,sc.base.images[i]);
                glTexParameterf(sc.tex_target,GL_TEXTURE_FOVEATED_MIN_PIXEL_DENSITY_QCOM,1.f);
            }
            glBindTexture(sc.tex_target,binding);
        }
    }
    return ok;
}
}

extern "C" void pocketxr_foveation_context(xrt_compositor *xc,void *context) {
    std::lock_guard lock(guard);
    if (context) bindings[xc]=context;
    else bindings.erase(xc);
}
extern "C" void pocketxr_forget_foveation(uint64_t id) {
    std::lock_guard lock(guard);
    applied.erase(id);
    if (applied.empty()) status=0;
}

extern "C" void pocketxr_game_projection(xrt_compositor *xc,xrt_swapchain **eyes,const xrt_layer_data *data) {
    if (data->view_count!=2) return;
    Pattern pattern;
    pattern.level=pocketxr_current_profile().game_foveation;
    std::lock_guard lock(guard);
    if (!pattern.level && applied.empty()) {
        if (status.load()!=0) status=0;
        return;
    }
    auto blocked=[&](int reason) {
        if (pattern.level && status.load()<=0) status=reason;
    };
    struct client_gl_swapchain *chains[2]{};
    const auto *views=data->type==XRT_LAYER_PROJECTION ? data->proj.v : data->depth.v;
    for (int eye=0;eye<2;++eye) {
        auto *sc=chains[eye]=reinterpret_cast<struct client_gl_swapchain *>(eyes[eye]);
        if (sc->tex_target!=GL_TEXTURE_2D && sc->tex_target!=GL_TEXTURE_2D_ARRAY)
            return blocked(POCKETXR_FOCUS_LAYOUT);
        pattern.chain[eye]=sc->xscn->limited_unique_id.data;
        pattern.layer[eye]=views[eye].sub.array_index;
        const auto &rect=views[eye].sub.norm_rect;
        if (!(rect.w>0 && rect.h>0)) return;
        auto &f=pattern.focus[eye];
        f=fixed_fovea(pattern.level,views[eye].fov);
        f.x=rect.x+f.x*rect.w;
        f.y=rect.y+(data->flip_y ? f.y : 1-f.y)*rect.h;
        f.rx*=rect.w;
        f.ry*=rect.h;
    }
    // Two viewports in one texture layer cannot use one focal point.
    if (eyes[0]==eyes[1] && pattern.layer[0]==pattern.layer[1]) return blocked(POCKETXR_FOCUS_LAYOUT);
    auto it=applied.find(pattern.chain[0]);
    if (it==applied.end() && !pattern.level) return;
    if (it!=applied.end() && it->second.matches(pattern)) {
        const int result=it->second.accepted ? pattern.level : POCKETXR_FOCUS_DRIVER;
        if (status.load()!=result) status=result;
        return;
    }
    const auto app=bindings.find(xc);
    if (app==bindings.end() || eglGetCurrentContext()!=app->second) return blocked(POCKETXR_FOCUS_CONTEXT);
    pattern.accepted=configure(chains,pattern);
    if (pattern.level) applied[pattern.chain[0]]=pattern;
    else applied.erase(pattern.chain[0]);
    status=pattern.accepted ? pattern.level : POCKETXR_FOCUS_DRIVER;
    __android_log_print(ANDROID_LOG_INFO,"PocketXRFocus","GLES game FFR requested=%d status=%d",pattern.level,status.load());
}

extern "C" int pocketxr_game_foveation_status() { return status.load(); }
extern "C" void pocketxr_reset_foveation() {
    std::lock_guard lock(guard);
    status=0;
    applied.clear();
}
