// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../receiver/notification_blur.h"
#include <cassert>
#include <iostream>

int main() {
    using pocketxr::NotificationBlur;
    pocketxr::NotificationStyle style;
    for(int sigma=0;sigma<=40;++sigma) {
        auto material=style.glass;
        material.values[0]=sigma;
        const auto k=pocketxr::GlassUniforms::make(material).kernel;
        float sum=k[0].y;
        assert(k[0].z>=0 && k[0].z<=5 && (k[0].z==0)==(sigma==0));
        for(int i=1;i<=int(k[0].z);++i) {
            assert(k[i].x>=2*i-1 && k[i].x<=2*i && k[i].y>=0);
            sum+=2*k[i].y;
        }
        assert(std::abs(sum-1)<1e-5f);
    }
    XrCompositionLayerQuad card{};
    card.subImage.imageRect.extent={640,100};
    card.size={0.34f,0.053125f};
    // The head rotates after the phone has rendered the two eye textures.
    constexpr float yaw=0.12f;
    card.pose={{0,std::sin(yaw/2),0,std::cos(yaw/2)}, {-0.11f,-0.4f,-0.98f}};
    const XrExtent2Di extent{1548,1656};
    for(int side:{-1,1}) {
        const XrPosef eye{{0,0,0,1},{side*0.032f,0,0}};
        const XrFovf fov{side<0?-1.0f:-0.8f,side<0?0.8f:1.0f,0.9f,-1.02f};
        auto project=[&](int strength,float fade) {
            style.blur=strength;
            return NotificationBlur::project(card,eye,fov,extent,style,fade);
        };
        assert(project(0,1).shape.z==0 && project(3,0).shape.z==0);
        assert(project(1,1).shape.z<project(2,1).shape.z && project(2,1).shape.z<project(3,1).shape.z);
        auto mask=project(2,0.7f);
        assert(mask.shape==glm::vec4(319,49,2,0.7f));
        style.opacity=100;
        assert(project(2,1).shape.z==0);
        style.opacity=30;
        assert(!mask.matches(project(2,0.7f)));
        style.opacity=pocketxr::NotificationStyle{}.opacity;
        for(auto &value:style.glass.values) {
            value++;
            assert(!mask.matches(project(2,0.7f)));
            value--;
        }
        assert(mask.matches(mask) && NotificationBlur{}.matches({}));
        assert(!mask.matches({}) && !NotificationBlur{}.matches(mask));
        assert(!mask.matches(project(1,0.7f)) && !mask.matches(project(2,0.69f)));
        // The rendered image is the reference even across many repeats.
        auto shift=[&](float pixels) {
            auto m=mask;
            m.x+=mask.w*pixels;
            return m;
        };
        auto first=shift(.08f), second=shift(.16f);
        assert(first.matches(mask) && second.matches(first));
        assert(!second.matches(mask) && !mask.matches(second));
        auto tilted=mask;
        tilted.w+=mask.x*.00001f;
        assert(!mask.matches(tilted) && !tilted.matches(mask));
        auto singular=mask;
        singular.y=singular.x;
        assert(!mask.matches(singular) && !singular.matches(mask));
        card.pose.position.y+=.001f;
        assert(!mask.matches(project(2,0.7f)));
        card.pose.position.y-=.001f;
        for(float x:{-320.f,0.f,320.f})
            for(float y:{-50.f,0.f,50.f}) {
                const float u=x*card.size.width/640, v=y*card.size.height/100;
                const float depth=-card.pose.position.z+u*std::sin(yaw);
                const float tx=(card.pose.position.x+u*std::cos(yaw)-eye.position.x)/depth;
                const float ty=(card.pose.position.y+v)/depth;
                const float l=std::tan(fov.angleLeft), r=std::tan(fov.angleRight);
                const float t=std::tan(fov.angleUp), b=std::tan(fov.angleDown);
                const glm::vec3 pixel{(tx-l)/(r-l)*extent.width,(t-ty)/(t-b)*extent.height,1};
                auto dot=[&](glm::vec4 row) { return glm::dot(glm::vec3(row),pixel); };
                assert(dot(mask.w)>0);
                assert(std::abs(dot(mask.x)/dot(mask.w)-x)<0.01f);
                assert(std::abs(dot(mask.y)/dot(mask.w)-y)<0.01f);
            }
        assert(NotificationBlur::project(card,eye,{},extent,style,1).shape.z==0);
    }
    std::cout << "Per-eye notification projection passed\n";
}
