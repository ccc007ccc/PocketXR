// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/runtime/auto_bitrate.h"
#include <cassert>
#include <iostream>

int main() {
    for (unsigned streams : {1u,2u}) {
        pocketxr::AutoBitrate control;
        PocketXRStreamMetrics m{};
        m.frame_interval_ns=100'000'000;
        m.network_ns=7'000'000;
        m.decode_ns=5'000'000;
        int goal=60,measured=0;
        auto sample=[&](int limit=100,int losses=0,bool reported=true,bool same=true,int rejected=0) {
            const auto prev=m;
            m.video_sent+=10*streams;
            m.loss_events+=losses;
            if (reported) m.feedback_packets+=10;
            return control.update(limit,goal,37,90,streams,1'000'000'000,prev,m,same,rejected,46,measured);
        };
        assert(sample()==60);
        assert(sample()==60 && sample()==60 && sample()==60);
        measured=60000;
        for(int i=0;i<4;++i) sample();
        assert(sample()==63);
        measured=0;
        assert(sample(100,1)==63 && sample()==63);
        assert(sample(100,2)==47);
        m.network_ns=55'000'000;
        assert(sample(100,0,false)==47 && sample()==47 && sample()==39);
        for(int i=0;i<15;++i) assert(sample()>=10);
        assert(sample()==10);
        m.network_ns=6'000'000;
        assert(sample(100,0,true,false)==60);
        assert(sample(100,0,true,true,60)==46);
        assert(sample(32)==32);
        for(int i=0;i<15;++i) assert(sample(32)==32);
        assert(sample(0)==37 && sample(50)==50);
        m.decode_ns=40'000'000;
        assert(sample()==60 && sample()==60 && sample()==51);
        m.decode_ns=5000000;
        assert(sample()==51 && sample()==51 && sample()==56);
        goal=150; measured=150000;
        assert(sample(200)==150);
        for(int n=0;n<4;++n) sample(200);
        assert(sample(200)==157);
        measured=20000;
        for(int n=0;n<4;++n) sample(200);
        assert(sample(200)==150 && sample(110)==110 && sample(0)==37);
    }
    std::cout<<"Automatic bitrate limits, slow sources, recovery and manual fallback passed\n";
}
