// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/wivrn_timing.h"
#include "../../native/runtime/keyframes.h"
#include <cassert>
#include <iostream>

static constexpr int64_t ms=1'000'000;

static void keyframes() {
    pocketxr::Keyframes keys;
    auto submit=[&](int frame,int64_t time,unsigned expected,bool ok=true) {
        unsigned requested=0;
        keys.before_submit(frame,time,[&](unsigned eye) {
            assert(eye<2 && !(requested&(1u<<eye)));
            requested|=1u<<eye;
            return ok;
        });
        assert(requested==expected);
    };
    keys.reset(90);
    keys.encoded(0,100);
    submit(145,1*ms,0); // wait for actual sync output from both eyes
    keys.encoded(1,100);
    submit(146,2*ms,2);
    submit(147,3*ms,0);
    keys.encoded(1,148);
    keys.encoded(0,190);
    submit(235,1000*ms,0);
    keys.request(2);
    submit(236,1010*ms,2,false);
    assert(keys.needed());
    keys.request(1);
    submit(237,1020*ms,1); // independent retry clocks
    assert(keys.needed());
    submit(238,1109*ms,0);
    submit(239,1110*ms,2);
    assert(!keys.needed());
    keys.encoded(0,238);
    keys.encoded(1,241);
    submit(282,2000*ms,0);
    submit(283,2010*ms,2); // restore stagger after recovery
    keys.request(1);
    keys.request(2);
    submit(284,2020*ms,3);
    keys.reset(0); // packed stereo
    keys.request(1);
    submit(0,1*ms,1);
    keys.encoded(0,0);
    submit(45,600*ms,0);
    keys.reset(72);
    keys.encoded(0,0);
    keys.encoded(1,0);
    submit(36,500*ms,2,false);
    keys.encoded(0,72);
    keys.encoded(1,72);
    submit(108,1500*ms,0); // optional sync unsupported
    keys.request(2);
    submit(109,1510*ms,2);
}

static void delivery_window() {
    pocketxr::DeliveryWindow window;
    // The right output for frame 50 is still in the encoder. Reserve space
    // before queuing a third picture, then reuse its ID when capacity returns.
    assert(window.admit(50,10*ms,0,2));
    assert(window.admit(51,32*ms,0,2));
    window.start(0,50,40*ms);
    assert(!window.admit(52,54*ms,1,2));
    window.finish();
    window.start(1,50,55*ms);
    assert(window.admit(52,56*ms,1,2));
    assert(!window.admit(53,57*ms,0,2));
    window.finish();
    assert(!window.admit(53,60*ms,2,2));
    assert(window.admit(53,131*ms,2,2)); // bounded retry

    auto burst=[](bool with_feedback) {
        pocketxr::DeliveryWindow w;
        for(int frame=0;frame<4;++frame) {
            auto t=(frame*20+1)*ms;
            assert(w.admit(frame,t,0,2));
            for(unsigned eye=0;eye<2;++eye) {
                w.start(eye,frame,t+ms);
                w.finish();
                if(with_feedback && (!frame || !eye)) w.received(eye,frame,t+2*ms);
            }
        }
        return w;
    };
    assert(burst(false).admit(4,81*ms,0,2));
    auto stalled=burst(true);
    stalled.received(1,0,76*ms); // duplicate
    stalled.received(1,5,78*ms); // unsent
    assert(!stalled.admit(4,81*ms,0,2));
    auto recovered=stalled;
    recovered.received(1,3,82*ms);
    assert(recovered.admit(4,83*ms,0,2));
    assert(stalled.admit(4,103*ms,0,2));
    assert(!stalled.admit(5,120*ms,0,2));
    assert(stalled.admit(5,280*ms,0,2));
    assert(stalled.admit(6,290*ms,0,2)); // stale feedback has expired
}

int main() {
    using namespace pocketxr;
    keyframes();
    delivery_window();
    constexpr int64_t period=11*ms;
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
    std::cout<<"WiVRn clock, keyframes, delivery window and stereo timing passed\n";
}
