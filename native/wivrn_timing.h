// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace pocketxr {
// A delayed control reply should not move every pose and video timestamp.
// Use the median offset among the quickest recent round trips. A rolling
// window follows drift without accumulating a session's worth of samples.
class ClockOffset {
    std::array<std::pair<int64_t,int64_t>,32> samples{};
    size_t count=0;
    int64_t estimate=0;
public:
    bool update(int64_t query,int64_t received,int64_t response) {
        if(query<=0 || received<=query || received-query>500'000'000 || response<=0) return false;
        const int64_t rtt=received-query;
        samples[count++%samples.size()]={rtt,response-(query+rtt/2)};
        auto sorted=samples;
        const size_t n=std::min(count,samples.size());
        const size_t used=std::min<size_t>(5,n-(n%2==0));
        std::partial_sort(sorted.begin(),sorted.begin()+used,sorted.begin()+n);
        std::array<int64_t,5> best{};
        for(size_t i=0;i<used;++i) best[i]=sorted[i].second;
        std::sort(best.begin(),best.begin()+used);
        estimate=best[used/2];
        return true;
    }
    int64_t offset() const { return estimate; }
};

// The WiVRn client chooses a common stereo frame closest to its predicted
// display time. Monado's phone display clock precedes that choice by the
// entire encode, network, decode and client render pipeline. Estimate the
// lead relative to the compositor slot, without changing application poses.
class DisplayTiming {
    struct Entry {
        int id=-1;
        int64_t source=0, ready=0, display=0;
        unsigned eyes=0;
    };
    std::array<Entry,256> pending{};
    std::array<int64_t,90> delays{};
    size_t count=0;
    int64_t lead=0, last_target=0, last_source=0;
public:
    int64_t target(int frame,int64_t source,int64_t period) {
        pending[unsigned(frame)%pending.size()]={frame,source};
        // Slew the estimate so two consecutive pictures don't swap order
        // or suddenly compete for one client display slot.
        auto result=source+lead;
        if(last_source && source>last_source && source-last_source<2*period)
            result=std::max(result,last_target+period/2);
        last_source=source;
        return last_target=result;
    }
    bool observe(uint64_t frame,unsigned eye,int64_t decoded,int64_t blit,int64_t displayed,int64_t period) {
        auto &entry=pending[frame%pending.size()];
        if(frame>INT32_MAX || entry.id!=int(frame) || eye>=2 || entry.eyes&(1u<<eye) ||
           decoded<=0 || blit<decoded || displayed<=blit || displayed-blit>100'000'000) return false;
        if(entry.eyes && entry.display!=displayed) return false;
        entry.eyes|=1u<<eye;
        entry.display=displayed;
        entry.ready=std::max(entry.ready,decoded);
        if(entry.eyes!=3) return false;
        // Exclude any extra time a completed picture already spent waiting
        // in the client's three-picture buffer. Including it causes runaway.
        if(entry.source<=0 || entry.ready<entry.source || entry.ready-entry.source>200'000'000) return true;
        delays[count++%delays.size()]=entry.ready-entry.source+(displayed-blit);
        if(count>=18 && count%9==0) {
            auto sorted=delays;
            const auto n=std::min(count,delays.size());
            std::sort(sorted.begin(),sorted.begin()+n);
            const auto wanted=std::min(sorted[(n-1)*80/100],sorted[n/2]+period);
            lead=lead ? lead+std::clamp(wanted-lead,-period/8,period/8) : wanted;
        }
        return true;
    }
    int64_t lead_ns() const { return lead; }
};
}
