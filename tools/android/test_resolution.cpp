// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/runtime/resolution.h"
#include <cassert>
#include <iostream>

int main() {
    using pocketxr::eye_pixels;
    using pocketxr::video_scale;
    static_assert(eye_pixels(2064,250)==5160 && eye_pixels(2208,250)==5520);
    static_assert(eye_pixels(2064,120)==2478 && eye_pixels(2208,120)==2650);
    static_assert(video_scale(2064,2208,49,72)==0 && video_scale(2064,2208,251,72)==0);
    static_assert(video_scale(2064,2208,250,88)==0 && video_scale(4096,4096,250,72)==0);
    static_assert(video_scale(2064,2208,250,72)==167 && video_scale(2064,2208,250,80)==159);
    static_assert(video_scale(2064,2208,250,90)==150 && video_scale(2064,2208,250,120)==130);
    static_assert(video_scale(2064,2208,150,120)==130);
    using pocketxr::EyeSize;
    using pocketxr::stream_size;
    constexpr EyeSize full{3096,3312},panel{2064,2208},small{1548,1656};
    static_assert(stream_size(2064,2208,150,100,90,full)==panel);
    static_assert(stream_size(2064,2208,150,250,90,full)==full);
    static_assert(stream_size(2064,2208,150,120,90,full)==EyeSize{2478,2650});
    static_assert(stream_size(2064,2208,75,100,90,small)==small);
    static_assert(stream_size(2064,2208,150,100,90,small)==small);
    static_assert(stream_size(2064,2208,150,250,90,{1549,1657})==small);
    static_assert(stream_size(2064,2208,150,49,90,full)==EyeSize{});
    static_assert(stream_size(2064,2208,150,251,90,full)==EyeSize{});
    for(int hz:{10,30,72,90,120}) {
        pocketxr::StableSource source;
        source.observe(full,0);
        assert(source.size()==full);
        for(int n=0;n<hz;++n) {
            auto t=n*1'000'000'000LL/hz;
            source.observe(small,t);
            assert(source.size()==(t<300'000'000 ? full : small));
        }
        for(int n=0;n<2*hz;++n) {
            source.observe(n%2 ? panel : full,1'000'000'000LL+n*1'000'000'000LL/hz);
            assert(source.size()==small);
        }
    }
    struct Panel { int w,h; };
    for(auto [w,h]: {Panel{2064,2208},Panel{1832,1920},Panel{1800,1920},Panel{1440,1600}}) {
        for(int hz: {72,80,90,120}) {
            int last=0;
            for(int percent=50; percent<=250; ++percent) {
                const int scale=video_scale(w,h,percent,hz);
                assert(scale>=50 && scale<=percent && scale>=last);
                if(percent<=120) assert(scale==percent);
                const int x=eye_pixels(w,scale),y=eye_pixels(h,scale);
                assert(x%2==0 && y%2==0 && x<=4096 && y<=4096);
                assert(2LL*x*y*hz<=1'850'000'000);
                last=scale;
            }
        }
    }
    std::cout<<"Verified 3216 Quest render/stream settings\n";
}
