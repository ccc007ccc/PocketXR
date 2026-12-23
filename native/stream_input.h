// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <openxr/openxr.h>

// Keep the numeric IDs in sync with the ALVR / ALXR wire bridges.
enum class PocketXRInputId : uint32_t {
    LeftTrigger,RightTrigger,LeftSqueeze,RightSqueeze,LeftStickX,LeftStickY,
    RightStickX,RightStickY,LeftStickClick,RightStickClick,A,B,X,Y,Menu,
    LeftTriggerTouch,RightTriggerTouch,LeftStickTouch,RightStickTouch,
    LeftRestTouch,RightRestTouch,ATouch,BTouch,XTouch,YTouch,
    LeftTriggerNear,RightTriggerNear,LeftThumbNear,RightThumbNear,Count
};
struct PocketXRInput {
    PocketXRInputId id;
    float value;
    int64_t timestamp_ns;
};
struct PocketXRPose {
    XrPosef pose{{0,0,0,1},{0,0,0}};
    XrVector3f linear_velocity{},angular_velocity{};
    uint32_t flags=0; // valid/tracked orientation & position, then velocity: bits 0..5
};
struct PocketXRHand {
    int64_t timestamp_ns=0;
    int64_t source_ns=0;
    int side=0;
    bool active=false,controller=false;
    struct Joint {
        PocketXRPose pose;
        float radius=0;
    } joints[XR_HAND_JOINT_COUNT_EXT];
};
