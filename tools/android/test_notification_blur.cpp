// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../receiver/notification_blur.h"
#include "../../receiver/notification_motion.h"
#include <cassert>
#include <iostream>

static void check_motion() {
    using pocketxr::CardFollow;
    using pocketxr::CardMotion;
    const auto start=CardMotion::sample(0,1), peak=CardMotion::sample(.185f,1);
    assert(start.alpha==0 && start.down>.3f && start.width<1 && start.height<start.width);
    assert(peak.alpha==1 && peak.down<0 && peak.down>-.03f);
    assert(CardMotion::sample(1,0).alpha==0 && CardMotion::sample(1,.5f).alpha==.5f);
    const auto rest=CardMotion::sample(.42f,1);
    assert(rest.width==1 && rest.height==1 && rest.down==0 && rest.alpha==1);
    auto turn=[](float degrees) { return glm::angleAxis(glm::radians(degrees),glm::vec3{0,1,0}); };
    for(int hz:{72,80,90,120}) {
        CardFollow follow;
        const int64_t period=1'000'000'000/hz;
        auto time=period;
        float previous=0, biggest=0;
        for(int i=0;i<=hz;++i,time+=period) {
            const auto head=turn(120.f*i/hz);
            follow.update(i%2 ? -head : head,time);
            const float lag=glm::angle(glm::conjugate(head)*follow.orientation);
            assert(lag<=CardFollow::limit+.00001f);
            if(i>=hz/2) assert(lag>glm::radians(1.f));
            biggest=std::max(biggest,std::abs(follow.stretch));
            auto frame=CardMotion::sample(float(i)/hz,1,follow.stretch);
            assert(frame.width>.70f && frame.height>.70f && frame.width<1.06f && frame.height<1.06f);
            assert(frame.alpha>=previous && frame.alpha<=1);
            previous=frame.alpha;
        }
        assert(biggest>.002f && biggest<=.0281f);
        // The same pose is sampled once per headset frame, even if the game stalls.
        auto head=turn(120);
        float gap=CardFollow::limit+.00001f;
        for(int i=0;i<hz;++i,time+=period) {
            follow.update(head,time);
            const float lag=glm::angle(glm::conjugate(head)*follow.orientation);
            assert(lag<=gap+.000001f);
            gap=lag;
        }
        assert(gap<.00001f && follow.stretch==0);
        for(auto [angle,step]:{std::pair{20.f,period},std::pair{25.f,period*16},std::pair{27.f,-period}}) {
            time+=step;
            follow.update(turn(angle),time);
            assert(glm::abs(glm::dot(follow.orientation,turn(angle)))>.999999f && follow.stretch==0);
        }
    }
}

int main() {
    check_motion();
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
        // Verify quadrant folding against the full kernel on an asymmetric
        // signal, including the separate horizontal and vertical axis taps.
        const int pairs=int(k[0].z);
        auto sample=[](int x,int y) { return std::sin(1.2+x*x*.4-y*.3+x*y); };
        double full=0, folded=sample(0,0)*k[0].y*k[0].y;
        for(int j=-pairs;j<=pairs;++j)
            for(int i=-pairs;i<=pairs;++i)
                full+=sample(i,j)*k[std::abs(i)].y*k[std::abs(j)].y;
        for(int j=1;j<=pairs;++j) {
            folded+=(sample(-j,0)+sample(j,0)+sample(0,-j)+sample(0,j))*k[0].y*k[j].y;
            for(int i=1;i<=pairs;++i)
                folded+=(sample(-i,-j)+sample(i,-j)+sample(-i,j)+sample(i,j))*k[i].y*k[j].y;
        }
        assert(std::abs(full-folded)<1e-6);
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
        assert(mask.y.w==1.6f);
        const auto region=mask.scissor;
        assert(region.extent.width>0 && region.extent.width<extent.width/2);
        assert(region.extent.height>0 && region.extent.height<extent.height/2);
        assert(project(0,1).scissor.extent.width==0);
        style.glass.values[7]=1;
        style.glass.values[26]=-24;
        style.glass.values[27]=12;
        assert(project(2,1).y.w==28);
        const auto shadow=project(2,1).scissor;
        assert(shadow.offset.x<region.offset.x && shadow.offset.y<region.offset.y);
        assert(shadow.extent.width>region.extent.width && shadow.extent.height>region.extent.height);
        style.glass={};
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
        auto bounds=[&](glm::vec3 center,float slope=0) {
            return NotificationBlur::bounds({{1,0,slope},{0,1,0},center},{320,50},extent);
        };
        assert(bounds({0,0,1},.01f).extent.width==extent.width);
        assert(bounds({0,0,-1}).extent.width==0);
        assert(bounds({10000,0,1}).extent.width==0);
        assert(bounds({-10000,0,1}).extent.width==0);
        const auto top=bounds({0,0,1});
        assert(top.offset.x==0 && top.offset.y==0 && top.extent.width>0 && top.extent.height>0);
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
                assert(pixel.x>=region.offset.x && pixel.x<region.offset.x+region.extent.width);
                assert(pixel.y>=region.offset.y && pixel.y<region.offset.y+region.extent.height);
                auto dot=[&](glm::vec4 row) { return glm::dot(glm::vec3(row),pixel); };
                assert(dot(mask.w)>0);
                assert(std::abs(dot(mask.x)/dot(mask.w)-x)<0.01f);
                assert(std::abs(dot(mask.y)/dot(mask.w)-y)<0.01f);
            }
        assert(NotificationBlur::project(card,eye,{},extent,style,1).shape.z==0);
    }
    std::cout << "Per-eye notification projection passed\n";
}
