// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <openxr/openxr.h>

namespace pocketxr {
// The existing reprojection push constants use 64 bytes. Leave the total
// within Vulkan's guaranteed 128 bytes, including both shader stages.
struct NotificationBlur {
    glm::vec4 x{0}, y{0}, w{0};
    glm::vec4 shape{0}; // half-extents in card pixels, sample spacing, fade

    bool matches(const NotificationBlur &drawn) const {
        if(shape!=drawn.shape) return false;
        if(shape.z==0) return true;
        // Both matrices map eye pixels into card coordinates. Bound motion
        // across the entire mask in both directions, including pixels newly
        // covered by the rounded edge. The feather is three card pixels wide.
        auto matrix=[](const NotificationBlur &b) {
            return glm::transpose(glm::dmat3(glm::dvec3(b.x),glm::dvec3(b.y),glm::dvec3(b.w)));
        };
        auto stable=[&](const glm::dmat3 &m) {
            // m maps (u,v,1) to (u',v',w'). Subtract m[2][2] times the
            // identity before bounding |u'/w' - u| and |v'/w' - v|.
            const auto delta=m-glm::dmat3(m[2][2]);
            const auto bound=glm::abs(delta[0])*double(shape.x)+
                             glm::abs(delta[1])*double(shape.y)+glm::abs(delta[2]);
            const double min_w=m[2][2]-bound.z;
            return min_w>0 && bound.x+shape.x*bound.z<=0.125*min_w &&
                              bound.y+shape.y*bound.z<=0.125*min_w;
        };
        const auto a=matrix(*this), b=matrix(drawn);
        return stable(a*glm::inverse(b)) && stable(b*glm::inverse(a));
    }

    static NotificationBlur project(const XrCompositionLayerQuad &card, const XrPosef &eye,
                                    const XrFovf &fov, XrExtent2Di extent, int strength, float fade) {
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
        if(strength<1 || strength>3 || fade<=0 || right<=left || up<=down ||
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
        constexpr float offsets[]={0,1.2f,2.4f,3.6f};
        return {{rows[0],0},{rows[1],0},{rows[2],0},
                {pixels.width*0.5f-1,pixels.height*0.5f-1,offsets[strength],fade}};
    }
};
static_assert(sizeof(NotificationBlur)==64);
}
