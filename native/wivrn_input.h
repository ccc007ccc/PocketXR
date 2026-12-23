// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "stream_input.h"
#include "wivrn_packets.h"
#include <array>
#include <cmath>
#include <optional>

namespace pocketxr {
// The WiVRn wire format orders velocity validity before pose tracking.
// PocketXRPose uses the opposite order for both head and controller poses.
constexpr uint32_t pose_flags(uint8_t wire) {
    using namespace wivrn::from_headset;
    return ((wire & orientation_valid) ? 1u : 0u) |
           ((wire & position_valid) ? 2u : 0u) |
           ((wire & orientation_tracked) ? 4u : 0u) |
           ((wire & position_tracked) ? 8u : 0u) |
           ((wire & linear_velocity_valid) ? 16u : 0u) |
           ((wire & angular_velocity_valid) ? 32u : 0u);
}
static_assert(pose_flags(wivrn::from_headset::orientation_tracked | wivrn::from_headset::position_tracked)==12);
static_assert(pose_flags(wivrn::from_headset::linear_velocity_valid | wivrn::from_headset::angular_velocity_valid)==48);

// read_actions sends the active actions every frame. Omitted actions (for
// example while a controller sleeps or the overlay is open) must be released.
inline auto decode_inputs(const wivrn::from_headset::inputs &packet,int64_t offset) {
    using enum wivrn::device_id;
    static constexpr std::array ids{
        LEFT_TRIGGER_VALUE,RIGHT_TRIGGER_VALUE,LEFT_SQUEEZE_VALUE,RIGHT_SQUEEZE_VALUE,
        LEFT_THUMBSTICK_X,LEFT_THUMBSTICK_Y,RIGHT_THUMBSTICK_X,RIGHT_THUMBSTICK_Y,
        LEFT_THUMBSTICK_CLICK,RIGHT_THUMBSTICK_CLICK,A_CLICK,B_CLICK,LEFT_X_CLICK,LEFT_Y_CLICK,LEFT_MENU_CLICK,
        LEFT_TRIGGER_TOUCH,RIGHT_TRIGGER_TOUCH,LEFT_THUMBSTICK_TOUCH,RIGHT_THUMBSTICK_TOUCH,
        LEFT_THUMBREST_TOUCH,RIGHT_THUMBREST_TOUCH,A_TOUCH,B_TOUCH,LEFT_X_TOUCH,LEFT_Y_TOUCH,
        LEFT_TRIGGER_PROXIMITY,RIGHT_TRIGGER_PROXIMITY,LEFT_THUMB_PROXIMITY,RIGHT_THUMB_PROXIMITY};
    static_assert(ids.size()==static_cast<size_t>(PocketXRInputId::Count));
    static constexpr auto index=[] {
        std::array<size_t,256> lookup;
        lookup.fill(ids.size());
        for(size_t i=0;i<ids.size();++i) lookup[static_cast<uint8_t>(ids[i])]=i;
        return lookup;
    }();
    std::array<PocketXRInput,ids.size()> values{};
    for(size_t i=0;i<ids.size();++i) values[i].id=static_cast<PocketXRInputId>(i);
    for(const auto &entry:packet.values) {
        const auto i=index[static_cast<uint8_t>(entry.id)];
        if(i==ids.size() || !std::isfinite(entry.value)) continue;
        values[i].value=entry.value;
        values[i].timestamp_ns=entry.last_change_time>0 ? entry.last_change_time-offset : 0;
    }
    return values;
}

inline std::optional<PocketXRHand> decode_hand(const wivrn::from_headset::hand_tracking &packet,int64_t offset) {
    using H=wivrn::from_headset::hand_tracking;
    if(packet.hand>H::right_controller || packet.timestamp<=0) return std::nullopt;
    PocketXRHand sample;
    sample.side=packet.hand==H::right || packet.hand==H::right_controller;
    sample.controller=packet.hand==H::left_controller || packet.hand==H::right_controller;
    sample.source_ns=packet.timestamp;
    sample.timestamp_ns=packet.timestamp-offset;
    if(!packet.joints) return sample;
    sample.active=true;
    for(size_t i=0;i<packet.joints->size();++i) {
        const auto &p=(*packet.joints)[i];
        sample.joints[i]={{{p.orientation,p.position},p.linear_velocity,p.angular_velocity,pose_flags(p.flags)},
                          p.radius/10000.f};
    }
    return sample;
}
}
