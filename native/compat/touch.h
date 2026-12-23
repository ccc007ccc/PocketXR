// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace pocketxr {
// VrApi reports both capacitive contacts and pose bits. A proximity reading
// suppresses a lifted-finger gesture without generating a contact or a click.
constexpr uint32_t thumb_up=0x100, index_pointing=0x200, stick_touch=0x20, trigger_touch=0x40, rest_touch=0x1000;
constexpr uint32_t stick_side(bool right) { return right ? 0x800 : 0x400; }
constexpr uint32_t rest_side(bool right) { return right ? 0x4000 : 0x2000; }
constexpr uint32_t touch_capabilities(bool right) {
    return thumb_up|index_pointing|stick_touch|trigger_touch|rest_touch|stick_side(right)|rest_side(right)|(right ? 3u : 12u);
}
constexpr uint32_t touch_poses(uint32_t contacts,bool right,bool thumb_near,bool index_near,
                               bool thumb_pressed,float trigger) {
    if(contacts&stick_touch) contacts|=stick_side(right);
    if(contacts&rest_touch) contacts|=rest_side(right);
    if(!(contacts&(0xfu|stick_touch|rest_touch)) && !thumb_near && !thumb_pressed) contacts|=thumb_up;
    if(!(contacts&trigger_touch) && !index_near && trigger<=0.01f) contacts|=index_pointing;
    return contacts;
}
}
