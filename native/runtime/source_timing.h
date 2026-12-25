// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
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
} // namespace pocketxr
