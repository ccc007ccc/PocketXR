// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>

namespace pocketxr {
// Meta's published Quest 3 left-eye maps have about 51 x 55 visible
// cells. Ignore the black symmetric-projection padding. Locate the optical
// axis from each projection instead of assuming mirrored, symmetric FOVs.
struct Fovea {
    float x=.5f, y=.5f; // normalized eye coordinates, bottom up
    float rx=0, ry=0;
};
constexpr bool valid_foveation(int level) { return level>=0 && level<=4; }
constexpr float clear_radius(int level) {
    return level==1 ? 15.f : level==2 ? 13.f : level==3 || level==4 ? 9.f : 0.f;
}
constexpr float vertical_shift(int level) { return level==4 ? 3.f : 0.f; }

inline float optical_axis(float negative,float positive) {
    if (!(negative<0 && negative>-1.57f && positive>0 && positive<1.57f)) return .5f;
    float a=-std::tan(negative), b=std::tan(positive);
    return std::clamp(a/(a+b),.15f,.85f);
}
template<class Fov> Fovea fixed_fovea(int level,const Fov &fov) {
    if (!valid_foveation(level) || !level) return {};
    const float radius=clear_radius(level);
    return {optical_axis(fov.angle_left,fov.angle_right),
            optical_axis(fov.angle_down,fov.angle_up)+vertical_shift(level)/55.f,
            radius/51.f,radius/55.f};
}
}
