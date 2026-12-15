// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>
#include <vector>

// A bounded mono PCM16 queue. Slow consumers lose old audio instead of
// accumulating increasing latency. A disconnect clears all previous samples.
class PocketXRPCMRing {
    mutable std::mutex mutex;
    std::vector<std::int16_t> samples;
    std::size_t head=0,count=0;
    std::uint64_t discarded=0;
public:
    explicit PocketXRPCMRing(std::size_t capacity=4800):samples(capacity) {}
    void push(std::span<const std::int16_t> input) {
        std::lock_guard lock(mutex);
        for (auto value:input) {
            if (samples.empty()) { ++discarded; continue; }
            if (count==samples.size()) { head=(head+1)%samples.size(); --count; ++discarded; }
            samples[(head+count)%samples.size()]=value; ++count;
        }
    }
    template<class T> std::size_t read(std::span<T> output) {
        std::lock_guard lock(mutex);
        auto available=std::min(count,output.size());
        for (std::size_t i=0;i<available;++i) {
            auto value=samples[(head+i)%samples.size()];
            if constexpr (std::is_same_v<T,float>) output[i]=value/32768.0f;
            else output[i]=value;
        }
        if (!samples.empty()) head=(head+available)%samples.size();
        count-=available; return available;
    }
    std::size_t available() const { std::lock_guard lock(mutex); return count; }
    std::uint64_t dropped() const { std::lock_guard lock(mutex); return discarded; }
    void clear() { std::lock_guard lock(mutex); head=count=0; }
};
