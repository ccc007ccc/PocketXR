// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace pocketxr {
// Monado serializes the callbacks for a client. Its app frame IDs are
// independent of the system compositor IDs and of encoded video IDs.
struct AppFrameTiming {
    int64_t id=-1, display=0, delivered=0, ready=0;
};
struct SelectedSource {
    AppFrameTiming app, latest;
    int64_t latched=0;
};
class AppFrameHistory {
    std::array<AppFrameTiming,8> frames{};
    int64_t latest=-1;
    AppFrameTiming &slot(int64_t id) { return frames[uint64_t(id)%frames.size()]; }
public:
    void deliver(int64_t id,int64_t when,int64_t display) {
        latest=id;
        slot(id)={id,display,when,0};
    }
    void ready(int64_t id,int64_t when) {
        auto &app=slot(id);
        if(app.id==id && !app.ready) app.ready=when;
    }
    AppFrameTiming newest() { return latest<0 ? AppFrameTiming{} : slot(latest); }
    SelectedSource select(int64_t id,int64_t when) {
        const auto &app=slot(id);
        if(latest<0 || id<0 || app.id!=id || !app.ready || app.delivered>app.ready || app.ready>when) return {};
        return {app,slot(latest),when};
    }
};

// transfer_layers_locked and layer_commit run on the same compositor thread.
// Never guess the source if multiple clients contributed to one system frame.
class SourceLatch {
    int64_t system=-1;
    SelectedSource source{};
public:
    void latch(int64_t system_id,SelectedSource selected) {
        source=system_id==system ? SelectedSource{} : selected;
        system=system_id;
    }
    SelectedSource take(int64_t system_id) {
        auto result=system_id==system ? source : SelectedSource{};
        system=-1;
        return result;
    }
};
inline thread_local SourceLatch source_latch;

// Optional capture experiment. Only delay a likely repeat of an already
// submitted projection, never a ready image or an application's future frame.
struct LatchSample {
    int64_t period=0, candidate=-1, wait=0;
    bool trial=false;
};
class LatchTrial {
    int64_t system=-1, wake=0, deadline=0;
    unsigned clients=0;
    LatchSample sample{};
public:
    void reset(int64_t id,int64_t when) {
        system=id; wake=when; deadline=0; clients=0; sample={};
    }
    void observe(int64_t display,int64_t period,AppFrameTiming previous,AppFrameTiming next,int64_t submitted) {
        // Monado also sends timing info once at client creation, outside a tick.
        if(system<0 || ++clients!=1 || period<8'000'000 || period>20'000'000) return;
        sample.period=period;
        const auto block=display/2'000'000'000%4;
        sample.trial=block==1 || block==2;
        if(previous.id<0 || submitted<=0 || submitted!=previous.display || next.id!=previous.id+1 ||
           next.ready || next.delivered<=0 || next.delivered>wake || next.display<=previous.display) return;
        // Match the pinned compositor's half-ms tolerance. Do not renew the
        // budget on a later refresh. Preserve at least 3 ms before display.
        if(next.display-display>=500'000 || display-next.display>=period/2) return;
        const auto end=std::min(wake+std::min<int64_t>(period/8,1'500'000),display-3'000'000);
        if(end<=wake) return;
        sample.candidate=next.id;
        if(sample.trial) deadline=end;
    }
    int64_t take_deadline(int64_t id) {
        const auto end=system==id && clients==1 ? deadline : 0;
        deadline=0;
        return end;
    }
    void waited(int64_t elapsed) { sample.wait=elapsed; }
    LatchSample result(int64_t id) const { return system==id && clients==1 ? sample : LatchSample{}; }
};
inline thread_local LatchTrial latch_trial;
// Only the timestamp crosses from the encoder worker to the compositor.
inline std::atomic<int64_t> last_trial_projection{0};
} // namespace pocketxr
