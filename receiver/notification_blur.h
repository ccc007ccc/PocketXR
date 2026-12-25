// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "notification.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <openxr/openxr.h>

namespace pocketxr {
// A small coherent uniform buffer per eye. Pair adjacent Gaussian weights
// for bilinear sampling, covering every texel out to at least 2.5 sigma.
struct GlassUniforms {
    std::array<float,32> material{};
    std::array<glm::vec4,6> kernel{}; // offset, weight, pair count, reserved

    float margin() const {
        return material[7] ? material[24]*4+material[25]+
            std::max(std::abs(material[26]),std::abs(material[27])) : 1.6f;
    }

    static GlassUniforms make(const GlassMaterial &glass) {
        GlassUniforms u;
        std::copy(glass.values.begin(),glass.values.end(),u.material.begin());
        const float sigma=u.material[0]*0.1f;
        const int pairs=std::clamp(int(std::ceil(sigma*1.25f)),0,5);
        u.kernel[0]={0,1,pairs,0};
        auto weight=[&](int i){return std::exp(-0.5f*i*i/(sigma*sigma));};
        float sum=1;
        for(int j=1;j<=pairs;++j) {
            int i=2*j-1;
            float a=weight(i), b=weight(i+1);
            u.kernel[j]={i+b/(a+b),a+b,0,0};
            sum+=2*(a+b);
        }
        for(auto &tap:u.kernel) tap.y/=sum;
        return u;
    }
};
static_assert(sizeof(GlassUniforms)==14*16);

// Only the projection goes into the remaining 64 bytes of push constants.
struct CardProjection {
    glm::vec4 x{0}, y{0}, w{0};
    glm::vec4 shape{0}; // half-extents in card pixels, legacy blur flag, fade
};
static_assert(sizeof(CardProjection)==64);

struct NotificationBlur : CardProjection {
    GlassUniforms glass{};
    XrRect2Di scissor{};

    // Project the expanded quad into the same viewport as the mesh. If the
    // plane crosses the eye, let the fragment shader clip the whole view.
    static XrRect2Di bounds(const glm::mat3 &plane,glm::vec2 size,XrExtent2Di extent) {
        const float depth=std::abs(plane[0].z)*size.x+std::abs(plane[1].z)*size.y;
        if(plane[2].z+depth<=0) return {};
        if(plane[2].z-depth<=0) return {{0,0},extent};
        const glm::vec2 viewport{extent.width,extent.height};
        glm::vec2 lo{std::numeric_limits<float>::max()}, hi=-lo;
        for(float u:{-size.x,size.x}) for(float v:{-size.y,size.y}) {
            const auto vertex=plane*glm::vec3(u,v,1);
            if(!(vertex.z>0)) return {{0,0},extent};
            const auto p=glm::vec2(vertex)/vertex.z;
            if(!std::isfinite(p.x) || !std::isfinite(p.y)) return {{0,0},extent};
            lo=glm::min(lo,p);
            hi=glm::max(hi,p);
        }
        const auto a=glm::ivec2(glm::clamp(glm::floor(lo)-1.f,glm::vec2(0),viewport));
        const auto b=glm::ivec2(glm::clamp(glm::ceil(hi)+1.f,glm::vec2(0),viewport));
        if(a.x>=b.x || a.y>=b.y) return {};
        return {{a.x,a.y},{b.x-a.x,b.y-a.y}};
    }

    bool matches(const NotificationBlur &drawn) const {
        if(shape!=drawn.shape) return false;
        if(shape.z==0) return true;
        if(x.w!=drawn.x.w || glass.material!=drawn.glass.material) return false;
        // Both matrices map eye pixels into card coordinates. Bound motion
        // across the entire mask in both directions, including pixels newly
        // covered by the rounded edge. Include the extent of any cast shadow.
        auto matrix=[](const NotificationBlur &b) {
            return glm::transpose(glm::dmat3(glm::dvec3(b.x),glm::dvec3(b.y),glm::dvec3(b.w)));
        };
        auto stable=[&](const glm::dmat3 &m) {
            // m maps (u,v,1) to (u',v',w'). Subtract m[2][2] times the
            // identity before bounding |u'/w' - u| and |v'/w' - v|.
            const auto delta=m-glm::dmat3(m[2][2]);
            const double margin=glass.margin();
            const double width=shape.x+margin, height=shape.y+margin;
            const auto bound=glm::abs(delta[0])*width+glm::abs(delta[1])*height+glm::abs(delta[2]);
            const double min_w=m[2][2]-bound.z;
            return min_w>0 && bound.x+width*bound.z<=0.125*min_w &&
                              bound.y+height*bound.z<=0.125*min_w;
        };
        const auto a=matrix(*this), b=matrix(drawn);
        return stable(a*glm::inverse(b)) && stable(b*glm::inverse(a));
    }

    static NotificationBlur project(const XrCompositionLayerQuad &card, const XrPosef &eye,
                                    const XrFovf &fov, XrExtent2Di extent, const NotificationStyle &style, float fade) {
        auto orientation=[](const XrPosef &p) {
            auto q=p.orientation;
            return glm::quat(q.w,q.x,q.y,q.z);
        };
        auto position=[](const XrPosef &p) {
            return glm::vec3(p.position.x,p.position.y,p.position.z);
        };
        const float left=std::tan(fov.angleLeft), right=std::tan(fov.angleRight);
        const float up=std::tan(fov.angleUp), down=std::tan(fov.angleDown);
        const auto pixels=card.subImage.imageRect.extent;
        if(style.blur<1 || style.blur>3 || style.opacity>=100 || fade<=0 || right<=left || up<=down ||
           extent.width<=0 || extent.height<=0 || pixels.width<=0 || pixels.height<=0) return {};

        // Project the actual OpenXR quad into this decoded eye's pose. The
        // projection may be older than the head pose used to place the card.
        const auto inverse_eye=glm::conjugate(orientation(eye));
        const auto axes=inverse_eye*orientation(card.pose);
        const auto center=inverse_eye*(position(card.pose)-position(eye));
        const auto project_vector=[&](glm::vec3 v) {
            return glm::vec3((v.x+left*v.z)*extent.width/(right-left),
                             (-v.y-up*v.z)*extent.height/(up-down),-v.z);
        };
        // Invert the plane once per eye so gl_FragCoord maps to centered card
        // coordinates, including head tilt, eye separation and asymmetric FOV.
        glm::mat3 plane(project_vector(axes*glm::vec3(card.size.width/pixels.width,0,0)),
                        project_vector(axes*glm::vec3(0,card.size.height/pixels.height,0)),
                        project_vector(center));
        const float determinant=glm::determinant(plane);
        if(!std::isfinite(determinant) || std::abs(determinant)<1e-7f) return {};
        const auto rows=glm::transpose(glm::inverse(plane));
        const auto material=GlassUniforms::make(style.glass);
        const glm::vec2 half_size{pixels.width*0.5f-1,pixels.height*0.5f-1};
        return {{{rows[0],style.opacity*0.01f},{rows[1],material.margin()},{rows[2],0},
                 {half_size,float(style.blur),fade}},material,bounds(plane,half_size+material.margin(),extent)};
    }
};
}
