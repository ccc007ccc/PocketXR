// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/runtime/link_quality.h"
#include <cassert>
#include <iostream>

int main() {
    for(unsigned streams:{1u,2u}) {
        PocketXRStreamMetrics m{};
        m.video_sent=30*streams;
        m.frame_interval_ns=33'333'334;
        m.network_ns=14'000'000;
        assert(!pocketxr::congested_link(m,{},90,1'000'000'000,streams));
        m.video_sent=90*streams;
        assert(pocketxr::congested_link(m,{},90,1'000'000'000,streams));
        m.network_ns=0;
        assert(!pocketxr::congested_link(m,{},90,1'000'000'000,streams));
        ++m.loss_events;
        assert(pocketxr::congested_link(m,{},90,1'000'000'000,streams));
    }
    std::cout<<"Protocol link quality passed\n";
}
