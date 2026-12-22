// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/runtime/foveation.h"
#include <cassert>
#include <iostream>
#include <limits>

int main() {
    using namespace pocketxr;
    struct Fov { float angle_left,angle_right,angle_up,angle_down; };
    const Fov left{-.95f,.7f,.77f,-.93f},right{-.7f,.95f,.77f,-.93f};
    auto close=[](float a,float b){return std::abs(a-b)<.00001f;};
    static_assert(!valid_foveation(-1) && !valid_foveation(5));
    assert(optical_axis(0,0)==.5f && optical_axis(-1,std::numeric_limits<float>::quiet_NaN())==.5f);
    assert(fixed_fovea(0,left).rx==0 && fixed_fovea(5,right).ry==0);
    for (int level=1;level<=4;++level) {
        const auto l=fixed_fovea(level,left), r=fixed_fovea(level,right);
        assert(l.x>.5f && close(l.x+r.x,1.f) && close(l.y,r.y));
        assert(close(l.rx,r.rx) && close(l.ry,r.ry));
        assert(close(clear_radius(level),51*l.rx) && close(clear_radius(level),55*l.ry));
    }
    assert(clear_radius(1)>clear_radius(2) && clear_radius(2)>clear_radius(3));
    const auto high=fixed_fovea(3,left),top=fixed_fovea(4,left);
    assert(high.rx==top.rx && high.ry==top.ry && high.x==top.x);
    assert(close(top.y-high.y,3.f/55.f));
    std::cout<<"Quest fixed foveation profiles and eye centres passed\n";
}
