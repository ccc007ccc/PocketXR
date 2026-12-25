// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/runtime/source_timing.h"
#include <cassert>
#include <iostream>

static void test_latch_trial() {
    using namespace pocketxr;
    constexpr int64_t ms=1'000'000, display=2'000*ms, wake=display-7*ms;
    const AppFrameTiming previous{10,display-14*ms,wake-20*ms,wake-15*ms};
    const AppFrameTiming next{11,display,wake-ms,0};
    LatchTrial trial;
    auto observe=[&](AppFrameTiming candidate,int64_t submitted,int64_t period=14'000'000) {
        trial.observe(display,period,previous,candidate,submitted);
    };
    // A selected candidate must have been delivered before the current tick.
    trial.reset(42,wake);
    observe(next,previous.display);
    assert(trial.result(42).trial && trial.result(42).candidate==11);
    assert(trial.take_deadline(42)==wake+1'500'000 && !trial.take_deadline(42));
    trial.waited(1'471'000);
    assert(trial.result(42).wait==1'471'000 && !trial.result(43).period);
    trial.reset(43,wake);
    observe(next,previous.display,8*ms);
    assert(trial.take_deadline(43)==wake+ms);
    trial.reset(44,display-3'200'000);
    observe(next,previous.display);
    assert(trial.take_deadline(44)==display-3*ms);
    trial.reset(45,wake);
    observe(next,previous.display);
    observe(next,previous.display);
    assert(!trial.take_deadline(45) && !trial.result(45).period);
    for(auto candidate : {AppFrameTiming{}, AppFrameTiming{12,display,wake-ms,0},
                          AppFrameTiming{11,display,wake-ms,wake}, AppFrameTiming{11,display,wake+1,0},
                          AppFrameTiming{11,display+500'000,wake-ms,0}, AppFrameTiming{11,display-12*ms,wake-ms,0}}) {
        trial.reset(46,wake);
        observe(candidate,previous.display);
        assert(!trial.take_deadline(46) && trial.result(46).candidate<0);
    }
    trial.reset(47,wake);
    observe(next,previous.display-14*ms);
    assert(!trial.take_deadline(47));
    trial.reset(48,wake);
    trial.observe(display-1,14*ms,previous,next,previous.display);
    assert(trial.result(48).candidate==11 && !trial.result(48).trial && !trial.take_deadline(48));
    trial.reset(49,wake);
    observe(next,previous.display);
    assert(!trial.take_deadline(50) && !trial.take_deadline(49));
    trial.reset(50,wake);
    assert(!trial.take_deadline(50) && !trial.result(50).period);
    for(auto period : {8*ms-1,20*ms+1}) {
        trial.reset(51,wake);
        observe(next,previous.display,period);
        assert(!trial.take_deadline(51) && !trial.result(51).period);
    }
    trial.reset(52,display-3*ms);
    observe(next,previous.display);
    assert(trial.result(52).candidate<0 && !trial.take_deadline(52));
    trial.reset(53,wake);
    observe({11,display+499'999,wake,0},previous.display);
    assert(trial.take_deadline(53)==wake+1'500'000);
    trial.reset(54,wake);
    observe({11,display-7*ms,wake,0},previous.display);
    assert(trial.result(54).candidate<0 && !trial.take_deadline(54));
    for(int block=0;block<8;++block) {
        trial.reset(55,wake);
        trial.observe(block*display+ms,14*ms,previous,{},previous.display);
        assert(trial.result(55).trial==(block%4==1 || block%4==2));
    }
}

int main() {
    using namespace pocketxr;
    AppFrameHistory history;
    test_latch_trial();
    assert(history.newest().id<0);
    SourceLatch latch;
    assert(history.select(0,10).app.id<0);
    history.deliver(0,10,100);
    assert(history.select(0,15).app.id<0);
    history.ready(0,20);
    history.ready(0,25);
    history.deliver(1,30,120);
    assert(history.newest().id==1 && !history.newest().ready);
    // A newer frame has arrived, but the compositor chose frame 0.
    latch.latch(42,history.select(0,40));
    history.ready(1,45);
    auto selected=latch.take(42);
    assert(selected.app.id==0 && selected.app.display==100 && selected.app.ready==20);
    assert(selected.latest.id==1 && selected.latest.ready==0 && selected.latched==40);
    assert(latch.take(42).app.id<0);
    latch.latch(43,history.select(0,50));
    assert(latch.take(43).latest.ready==45);
    // Ambiguous clients and mismatched compositor IDs produce no association.
    latch.latch(44,history.select(0,55));
    latch.latch(44,history.select(1,55));
    assert(latch.take(44).app.id<0);
    latch.latch(45,history.select(1,60));
    assert(latch.take(46).app.id<0);
    history.deliver(8,70,240);
    history.ready(0,72);
    assert(history.select(0,73).app.id<0 && history.select(8,73).app.id<0);
    history.ready(8,74);
    assert(history.select(8,73).app.id<0 && history.select(8,80).app.id==8);
    std::cout << "App frame selection and GPU readiness passed\n";
}
