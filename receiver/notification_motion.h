// SPDX-License-Identifier: GPL-3.0-or-later
// Squash and stretch adapted from Blur Lab motion.rs (MIT), ff78b067.
// Copyright (c) 2026 Blur Lab contributors. See assets/licenses/blur-lab.txt.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace pocketxr {
struct CardMotion {
    float width, height, down, alpha; // down in unscaled card heights

    static float ease(float x) {
        x=std::clamp(x,0.f,1.f);
        return x*x*(3-2*x);
    }

    // Sample a damped spring at the predicted display time, even on repeats.
    // The second term is its normalized acceleration, with the opposite
    // sign on each axis. Keep the phone preview in NotificationPreview.kt in sync.
    static CardMotion sample(float age,float remaining,float stretch=0) {
        float travel=0;
        if(age<.42f) {
            const float t=std::max(0.f,age), envelope=std::exp(-15*t);
            const float c=std::cos(17*t), s=(15.f/17)*std::sin(17*t);
            travel=envelope*(c+s);
            stretch+=.075f*envelope*(c-s);
        }
        const float fade=ease(remaining), exit=1-fade;
        const float scale=1-.18f*travel-.05f*exit;
        return {scale*(1+stretch),scale*(1-stretch),.40f*travel+.12f*exit,ease(age/.11f)*fade};
    }
};

// Only rotation lags. Both eyes share one pose and the latest physical head
// position. Recenter, tracking gaps and a non-monotonic clock re-anchor it.
struct CardFollow {
    static constexpr glm::vec3 anchor{0,-.4f,-1};
    static constexpr float limit=glm::radians(1.25f);
    glm::quat orientation{1,0,0,0};
    int64_t last=0;
    float velocity=0, stretch=0;

    void update(glm::quat head,int64_t time) {
        if(last && last==time) return;
        const float dt=float(time-last)*1e-9f;
        if(glm::dot(orientation,head)<0) head=-head;
        const auto delta=glm::conjugate(head)*orientation;
        const float angle=2*std::atan2(glm::length(glm::vec3(delta.x,delta.y,delta.z)),delta.w);
        if(!last || dt<=0 || dt>.1f || angle>glm::radians(25.f)) {
            orientation=head;
            velocity=stretch=0;
        } else {
            const float lag=std::min(limit,angle*std::exp(-dt/.030f));
            const auto previous=orientation;
            orientation=lag<.00002f ? head : glm::normalize(glm::slerp(head,orientation,lag/angle));
            // Screen-space X minus Y (Y points down). Smooth the change in
            // angular velocity so a noisy tracking sample cannot shake text.
            const auto move=glm::conjugate(previous)*orientation*anchor-anchor;
            const float speed=(move.x+move.y)*900/std::max(dt,.001f);
            const float accel=(speed-velocity)/.060f;
            velocity+=(speed-velocity)*(1-std::exp(-dt/.060f));
            const float desired=std::clamp(accel*.00005f*.07f,-.028f,.028f);
            stretch+=(desired-stretch)*(1-std::exp(-dt/.035f));
            if(std::abs(stretch)<.00005f) stretch=0;
        }
        last=time;
    }
};
}
