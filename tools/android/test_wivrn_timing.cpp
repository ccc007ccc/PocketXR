// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/wivrn_timing.h"
#include <cassert>
#include <iostream>

int main() {
    using namespace pocketxr;
    constexpr int64_t ms=1'000'000, period=11*ms;
    ClockOffset clock;
    assert(!clock.update(0,1,1));
    assert(!clock.update(2,1,1));
    assert(!clock.update(1,502*ms,1));
    for(int i=0;i<5;++i) assert(clock.update(100*ms,102*ms,(89+i)*ms));
    assert(clock.offset()==-10*ms);
    for(int i=0;i<20;++i) clock.update(100*ms,200*ms,220*ms);
    assert(clock.offset()==-10*ms);
    for(int i=0;i<32;++i) clock.update(100*ms,102*ms,100*ms);
    assert(clock.offset()==-ms);

    DisplayTiming timing;
    for(int frame=0;frame<160;++frame) {
        auto source=1000*ms+frame*period;
        auto target=timing.target(frame,source,period);
        // Extra client waiting after decode must not feed back into the lead.
        assert(target==source+(frame>=18 ? 60*ms : 0));
        auto ready=source+40*ms, blit=ready+(frame>=20 ? 30*ms : 0);
        assert(!timing.observe(frame,2,ready,blit,blit+20*ms,period));
        assert(!timing.observe(frame,1,ready,blit,blit+20*ms,period));
        assert(!timing.observe(frame,1,ready,blit,blit+20*ms,period));
        assert(!timing.observe(frame,0,ready,blit,blit+30*ms,period));
        assert(timing.observe(frame,0,ready-ms,blit,blit+20*ms,period));
        assert(!timing.observe(frame,0,ready,blit,blit+20*ms,period));
    }
    timing.target(256,4000*ms,period);
    assert(!timing.observe(0,0,4030*ms,4040*ms,4050*ms,period));
    assert(!timing.observe(256,0,4041*ms,4040*ms,4050*ms,period));
    assert(!timing.observe(256,1,4030*ms,4040*ms,4050*ms,period));
    assert(timing.observe(256,0,4030*ms,4040*ms,4050*ms,period));
    std::cout<<"WiVRn clock and stereo timing passed\n";
}
