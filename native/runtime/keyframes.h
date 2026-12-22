// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace pocketxr {
// The output threads publish actual sync frames. Only the producer calls
// request/before_submit, and reset runs after both old drainers have joined.
// A codec may defer or ignore a request, so never assume that it succeeded.
class Keyframes {
    std::atomic<int> last[2]{{-1},{-1}};
    int interval=0, attempted=-1;
    int64_t retry[2]{};
    unsigned pending=0;
public:
    void reset(int stagger_interval) {
        last[0]=last[1]=-1;
        retry[0]=retry[1]=0;
        pending=0;
        interval=stagger_interval;
        attempted=-1;
    }
    void encoded(unsigned eye,int frame) {
        if(eye<2 && frame>=0) last[eye].store(frame,std::memory_order_relaxed);
    }
    void request(unsigned mask) { pending|=mask&3u; }
    bool needed() const { return pending!=0; }
    template<class Sync> void before_submit(int frame,int64_t now,Sync sync) {
        // Loss recovery takes priority over staggering and is throttled per eye.
        if(pending) {
            attempted=last[0].load(std::memory_order_relaxed);
            for(unsigned i=0;i<2;++i) {
                if(!(pending&(1u<<i)) || now<retry[i]) continue;
                retry[i]=now+100'000'000;
                if(sync(i)) pending&=~(1u<<i);
            }
            return;
        }
        if(!interval) return;
        const int left=last[0].load(std::memory_order_relaxed);
        const int right=last[1].load(std::memory_order_relaxed);
        if(left<0 || right<0 || left==attempted || std::abs(left-right)>interval/8) return;
        if(frame-left>=interval/2 && frame-left<interval*3/4) {
            attempted=left;
            // Request once halfway through an aligned GOP. Keep automatic
            // periodic IDRs enabled as a fallback on all codecs.
            if(!sync(1)) interval=0;
        }
    }
};
}
