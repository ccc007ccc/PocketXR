// SPDX-License-Identifier: GPL-3.0-or-later
#include "pcm_ring.h"
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>

int main() {
    PocketXRPCMRing queue(4);
    const std::array<std::int16_t,6> samples{-32768,-1,0,1,16384,32767};
    queue.push(samples);
    std::array<float,4> output{};
    bool valid=queue.available()==4 && queue.dropped()==2 && queue.read<float>(output)==4
        && output[0]==0 && output[1]==1/32768.0f && output[2]==0.5f && output[3]==32767/32768.0f;
    queue.push(samples); queue.clear();
    valid=valid && queue.available()==0 && queue.read<float>(output)==0;
    PocketXRPCMRing concurrent(128);
    std::atomic<bool> finished=false;
    std::thread producer([&] {
        for (int i=0;i<20000;++i) { std::int16_t value=static_cast<std::int16_t>(i); concurrent.push({&value,1}); }
        finished=true;
    });
    int previous=-1;
    while (!finished || concurrent.available()) {
        std::array<std::int16_t,32> block{};
        auto size=concurrent.read<std::int16_t>(block);
        for (std::size_t i=0;i<size;++i) { valid=valid && block[i]>previous; previous=block[i]; }
        if (!size) std::this_thread::yield();
    }
    producer.join();
    valid=valid && previous==19999;
    std::printf("{\"success\":%s,\"pcm_conversion\":true,\"bounded_queue\":true,\"concurrent_samples\":20000}\n",valid?"true":"false");
    return valid?0:1;
}
