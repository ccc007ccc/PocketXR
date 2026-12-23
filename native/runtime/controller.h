// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../stream_input.h"
#include "runtime_bridge.h"
#include "math/m_api.h"
#include "math/m_space.h"
#include "xrt/xrt_device.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace pocketxr {
inline xrt_pose pose(const XrPosef &p) {
    return {{p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w},
            {p.position.x,p.position.y,p.position.z}};
}
inline xrt_space_relation relation(const PocketXRPose &p) {
    xrt_space_relation result{}; result.pose=pose(p.pose);
    result.linear_velocity={p.linear_velocity.x,p.linear_velocity.y,p.linear_velocity.z};
    result.angular_velocity={p.angular_velocity.x,p.angular_velocity.y,p.angular_velocity.z};
    uint32_t flags=0;
    if(p.flags&(1u<<0)) flags|=XRT_SPACE_RELATION_ORIENTATION_VALID_BIT;
    if(p.flags&(1u<<1)) flags|=XRT_SPACE_RELATION_POSITION_VALID_BIT;
    if(p.flags&(1u<<2)) flags|=XRT_SPACE_RELATION_ORIENTATION_TRACKED_BIT;
    if(p.flags&(1u<<3)) flags|=XRT_SPACE_RELATION_POSITION_TRACKED_BIT;
    if(p.flags&(1u<<4)) flags|=XRT_SPACE_RELATION_LINEAR_VELOCITY_VALID_BIT;
    if(p.flags&(1u<<5)) flags|=XRT_SPACE_RELATION_ANGULAR_VELOCITY_VALID_BIT;
    result.relation_flags=static_cast<xrt_space_relation_flags>(flags); return result;
}

inline void apply_inputs(pocketxr_tracking &state,std::span<const PocketXRInput> packet,float deadzone) {
    for(const auto &v:packet) {
        if(!std::isfinite(v.value)) continue;
        state.input_timestamp_ns=std::max(state.input_timestamp_ns,v.timestamp_ns);
        const float analog=std::clamp(v.value,0.f,1.f);
        const float axis=std::copysign(std::clamp((std::abs(v.value)-deadzone)/(1.f-deadzone),0.f,1.f),v.value);
        const bool button=v.value>0.5f;
        switch(v.id) {
        case PocketXRInputId::LeftTrigger: state.trigger[0]=analog; break;
        case PocketXRInputId::RightTrigger: state.trigger[1]=analog; break;
        case PocketXRInputId::LeftSqueeze: state.squeeze[0]=analog; break;
        case PocketXRInputId::RightSqueeze: state.squeeze[1]=analog; break;
        case PocketXRInputId::LeftStickX: state.stick[0].x=axis; break;
        case PocketXRInputId::LeftStickY: state.stick[0].y=axis; break;
        case PocketXRInputId::RightStickX: state.stick[1].x=axis; break;
        case PocketXRInputId::RightStickY: state.stick[1].y=axis; break;
        case PocketXRInputId::LeftStickClick: state.stick_click[0]=button; break;
        case PocketXRInputId::RightStickClick: state.stick_click[1]=button; break;
        case PocketXRInputId::A: state.a=button; break;
        case PocketXRInputId::B: state.b=button; break;
        case PocketXRInputId::X: state.x=button; break;
        case PocketXRInputId::Y: state.y=button; break;
        case PocketXRInputId::Menu: state.menu=button; break;
        case PocketXRInputId::LeftTriggerTouch: state.trigger_touch[0]=button; break;
        case PocketXRInputId::RightTriggerTouch: state.trigger_touch[1]=button; break;
        case PocketXRInputId::LeftStickTouch: state.stick_touch[0]=button; break;
        case PocketXRInputId::RightStickTouch: state.stick_touch[1]=button; break;
        case PocketXRInputId::LeftRestTouch: state.rest_touch[0]=button; break;
        case PocketXRInputId::RightRestTouch: state.rest_touch[1]=button; break;
        case PocketXRInputId::ATouch: state.a_touch=button; break;
        case PocketXRInputId::BTouch: state.b_touch=button; break;
        case PocketXRInputId::XTouch: state.x_touch=button; break;
        case PocketXRInputId::YTouch: state.y_touch=button; break;
        case PocketXRInputId::LeftTriggerNear: state.trigger_near[0]=button; break;
        case PocketXRInputId::RightTriggerNear: state.trigger_near[1]=button; break;
        case PocketXRInputId::LeftThumbNear: state.thumb_near[0]=button; break;
        case PocketXRInputId::RightThumbNear: state.thumb_near[1]=button; break;
        case PocketXRInputId::Count: break;
        }
    }
}

inline std::span<const xrt_input_name> device_inputs(int hand) {
    static constexpr xrt_input_name head[]={XRT_INPUT_GENERIC_HEAD_POSE};
    static constexpr xrt_input_name left[]={
        XRT_INPUT_TOUCH_GRIP_POSE, XRT_INPUT_TOUCH_AIM_POSE, XRT_INPUT_TOUCH_TRIGGER_VALUE,
        XRT_INPUT_TOUCH_SQUEEZE_VALUE, XRT_INPUT_TOUCH_THUMBSTICK, XRT_INPUT_TOUCH_THUMBSTICK_CLICK,
        XRT_INPUT_TOUCH_TRIGGER_TOUCH, XRT_INPUT_TOUCH_THUMBSTICK_TOUCH, XRT_INPUT_TOUCH_THUMBREST_TOUCH,
        XRT_INPUT_TOUCH_TRIGGER_PROXIMITY, XRT_INPUT_TOUCH_THUMB_PROXIMITY,
        XRT_INPUT_TOUCH_X_CLICK, XRT_INPUT_TOUCH_Y_CLICK, XRT_INPUT_TOUCH_X_TOUCH, XRT_INPUT_TOUCH_Y_TOUCH,
        XRT_INPUT_TOUCH_MENU_CLICK, XRT_INPUT_HT_UNOBSTRUCTED_LEFT, XRT_INPUT_HT_CONFORMING_LEFT};
    static constexpr xrt_input_name right[]={
        XRT_INPUT_TOUCH_GRIP_POSE, XRT_INPUT_TOUCH_AIM_POSE, XRT_INPUT_TOUCH_TRIGGER_VALUE,
        XRT_INPUT_TOUCH_SQUEEZE_VALUE, XRT_INPUT_TOUCH_THUMBSTICK, XRT_INPUT_TOUCH_THUMBSTICK_CLICK,
        XRT_INPUT_TOUCH_TRIGGER_TOUCH, XRT_INPUT_TOUCH_THUMBSTICK_TOUCH, XRT_INPUT_TOUCH_THUMBREST_TOUCH,
        XRT_INPUT_TOUCH_TRIGGER_PROXIMITY, XRT_INPUT_TOUCH_THUMB_PROXIMITY,
        XRT_INPUT_TOUCH_A_CLICK, XRT_INPUT_TOUCH_B_CLICK, XRT_INPUT_TOUCH_A_TOUCH, XRT_INPUT_TOUCH_B_TOUCH,
        XRT_INPUT_HT_UNOBSTRUCTED_RIGHT, XRT_INPUT_HT_CONFORMING_RIGHT};
    if(hand<0) return head;
    if(hand==0) return left;
    return right;
}

inline void set_input(xrt_input &input,const pocketxr_tracking &s,int h) {
    switch (input.name) {
    case XRT_INPUT_TOUCH_TRIGGER_VALUE: input.value.vec1.x = s.trigger[h]; break;
    case XRT_INPUT_TOUCH_SQUEEZE_VALUE: input.value.vec1.x = s.squeeze[h]; break;
    case XRT_INPUT_TOUCH_THUMBSTICK: input.value.vec2 = s.stick[h]; break;
    case XRT_INPUT_TOUCH_THUMBSTICK_CLICK: input.value.boolean = s.stick_click[h]; break;
    case XRT_INPUT_TOUCH_A_CLICK: input.value.boolean = s.a; break;
    case XRT_INPUT_TOUCH_B_CLICK: input.value.boolean = s.b; break;
    case XRT_INPUT_TOUCH_X_CLICK: input.value.boolean = s.x; break;
    case XRT_INPUT_TOUCH_Y_CLICK: input.value.boolean = s.y; break;
    case XRT_INPUT_TOUCH_MENU_CLICK: input.value.boolean = s.menu; break;
    case XRT_INPUT_TOUCH_TRIGGER_TOUCH: input.value.boolean = s.trigger_touch[h]; break;
    case XRT_INPUT_TOUCH_THUMBSTICK_TOUCH: input.value.boolean = s.stick_touch[h]; break;
    case XRT_INPUT_TOUCH_THUMBREST_TOUCH: input.value.boolean = s.rest_touch[h]; break;
    case XRT_INPUT_TOUCH_TRIGGER_PROXIMITY: input.value.boolean = s.trigger_near[h]; break;
    case XRT_INPUT_TOUCH_THUMB_PROXIMITY: input.value.boolean = s.thumb_near[h]; break;
    case XRT_INPUT_TOUCH_A_TOUCH: input.value.boolean = s.a_touch; break;
    case XRT_INPUT_TOUCH_B_TOUCH: input.value.boolean = s.b_touch; break;
    case XRT_INPUT_TOUCH_X_TOUCH: input.value.boolean = s.x_touch; break;
    case XRT_INPUT_TOUCH_Y_TOUCH: input.value.boolean = s.y_touch; break;
    default: break;
    }
}

// Translate in the grip's local +Z (towards the wrist), before VrApi performs
// its legacy space conversion. Leave the aim ray and optical joints alone.
inline void adjust_grip(xrt_space_relation &grip,int mm) {
    constexpr int valid=XRT_SPACE_RELATION_ORIENTATION_VALID_BIT|XRT_SPACE_RELATION_POSITION_VALID_BIT;
    if(!mm || (grip.relation_flags&valid)!=valid) return;
    const xrt_vec3 local{0,0,std::clamp(mm,-100,100)*0.001f};
    xrt_vec3 shift{};
    math_quat_rotate_vec3(&grip.pose.orientation,&local,&shift);
    auto &p=grip.pose.position;
    p.x+=shift.x; p.y+=shift.y; p.z+=shift.z;
    constexpr int velocities=XRT_SPACE_RELATION_LINEAR_VELOCITY_VALID_BIT|XRT_SPACE_RELATION_ANGULAR_VELOCITY_VALID_BIT;
    if((grip.relation_flags&velocities)==velocities) {
        xrt_vec3 delta{};
        math_vec3_cross(&grip.angular_velocity,&shift,&delta);
        auto &v=grip.linear_velocity;
        v.x+=delta.x; v.y+=delta.y; v.z+=delta.z;
    }
}

// Keep joint data out of the hot head/controller snapshot. WiVRn reports
// the joints in the same stage as the head, not relative to the wrist.
struct HandSample {
    int64_t source_ns=0, timestamp_ns=0;
    bool controller=false;
    xrt_hand_joint_set data{};

    void update(const PocketXRHand &sample) {
        static_assert(XRT_HAND_JOINT_COUNT==XR_HAND_JOINT_COUNT_EXT);
        if(sample.source_ns<=source_ns) return;
        source_ns=sample.source_ns;
        timestamp_ns=sample.timestamp_ns;
        controller=sample.controller;
        data={};
        if(!sample.active) return;
        for(int i=0;i<XRT_HAND_JOINT_COUNT;++i) {
            const auto &j=sample.joints[i];
            auto &joint=data.values.hand_joint_set_default[i];
            joint.relation=relation(j.pose);
            auto &p=joint.relation.pose;
            if(!(j.pose.flags&1)) p.orientation={0,0,0,1};
            if(!(j.pose.flags&2)) p.position={};
            const auto finite=[](xrt_vec3 v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); };
            if(!finite(p.position) || !math_quat_validate(&p.orientation) ||
               !finite(joint.relation.angular_velocity) || !finite(joint.relation.linear_velocity)) {
                joint.relation=XRT_SPACE_RELATION_ZERO;
                continue;
            }
            joint.radius=j.radius;
        }
        const auto &wrist=data.values.hand_joint_set_default[XRT_HAND_JOINT_WRIST].relation;
        constexpr int valid=XRT_SPACE_RELATION_POSITION_VALID_BIT|XRT_SPACE_RELATION_ORIENTATION_VALID_BIT;
        if((wrist.relation_flags&valid)!=valid) return;
        data.is_active=true;
        data.hand_pose=wrist;
        // Monado applies hand_pose and the application's reference space once.
        for(auto &joint:data.values.hand_joint_set_default) {
            xrt_relation_chain chain{};
            m_relation_chain_push_relation(&chain,&joint.relation);
            m_relation_chain_push_inverted_relation(&chain,&data.hand_pose);
            m_relation_chain_resolve(&chain,&joint.relation);
        }
    }

    xrt_result_t locate(int side,xrt_input_name name,bool connected,int64_t now,
                        xrt_hand_joint_set &out,int64_t &stamp) const {
        const auto bare=side ? XRT_INPUT_HT_UNOBSTRUCTED_RIGHT : XRT_INPUT_HT_UNOBSTRUCTED_LEFT;
        const auto held=side ? XRT_INPUT_HT_CONFORMING_RIGHT : XRT_INPUT_HT_CONFORMING_LEFT;
        out={}; stamp=0;
        if(name!=bare && name!=held) return XRT_ERROR_INPUT_UNSUPPORTED;
        // A lost final UDP release must not freeze fingers or hide a controller.
        if(connected && data.is_active && (controller ? held : bare)==name &&
           timestamp_ns>=now-150'000'000 && timestamp_ns<=now+100'000'000) {
            out=data; stamp=timestamp_ns;
        }
        return XRT_SUCCESS;
    }
};
}
