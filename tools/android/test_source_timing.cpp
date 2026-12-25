// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/runtime/source_timing.h"
#include <cassert>
#include <iostream>

int main() {
    using namespace pocketxr;
    AppFrameHistory history;
    SourceLatch latch;
    assert(history.select(0,10).app.id<0);
    history.deliver(0,10,100);
    assert(history.select(0,15).app.id<0);
    history.ready(0,20);
    history.ready(0,25);
    history.deliver(1,30,120);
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
