// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime_bridge.h"
#include "source_timing.h"
#include "os/os_time.h"
#include "util/u_pacing.h"
#include "wake_margin.h"
#include <sys/system_properties.h>
#include <time.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <string>

namespace {
bool compare_latch() {
    char value[PROP_VALUE_MAX]{};
    __system_property_get("debug.pocketxr.latch",value);
    return std::strcmp(value,"compare")==0;
}
// Decorate the pinned Monado pacer per client. Only the CPU wake deadline
// moves. Retain its frame IDs, predicted display times and GPU fence handling.
struct AppPacer final : u_pacing_app {
    u_pacing_app *inner;
    WakeMargin jitter;
    const bool capturing = !pocketxr_capture_directory().empty();
    const bool trial = capturing && compare_latch();
    pocketxr::AppFrameHistory history;
    pocketxr::AppFrameTiming last_latched;
    bool adaptive = true;
    std::string report;
    int64_t predictions = 0, advanced = 0, total_ns = 0, peak_ns = 0;

    static AppPacer &self(u_pacing_app *p) { return *static_cast<AppPacer *>(p); }
    explicit AppPacer(u_pacing_app *original) : inner(original) {
        if (pocketxr_offline_test()) {
            const char *mode = std::getenv("POCKETXR_SCENE_PACING");
            const char *dir = std::getenv("POCKETXR_SCENE_INFO_DIR");
            if (mode && dir && *dir) {
                adaptive = std::strcmp(mode, "stock") != 0;
                report = std::string(dir) + "/wake-summary.json";
            }
        }
        predict = [](u_pacing_app *p, int64_t now, int64_t *id, int64_t *wake, int64_t *display, int64_t *period) {
            auto &a = self(p);
            u_pa_predict(a.inner, now, id, wake, display, period);
            const auto delta = a.adaptive ? a.jitter.advance(*id, now, *wake, *display, *period) : 0;
            *wake -= delta;
            if (!a.report.empty()) {
                ++a.predictions;
                a.advanced += delta > 0;
                a.total_ns += delta;
                a.peak_ns = std::max(a.peak_ns, delta);
            }
        };
        info = [](u_pacing_app *p, int64_t display, int64_t period, int64_t extra) {
            auto &a = self(p);
            // This callback holds the same lock as mark_gpu_done. Snapshot only.
            if (a.trial) pocketxr::latch_trial.observe(display,period,a.last_latched,a.history.newest(),
                pocketxr::last_trial_projection.load(std::memory_order_relaxed));
            a.jitter.timing(period, extra);
            u_pa_info(a.inner, display, period, extra);
        };
        mark_gpu_done = [](u_pacing_app *p, int64_t id, int64_t when) {
            if (self(p).capturing) self(p).history.ready(id, when);
            self(p).jitter.ready(id, when);
            u_pa_mark_gpu_done(self(p).inner, id, when);
        };
        mark_point = [](u_pacing_app *p, int64_t id, u_timing_point point, int64_t when) {
            u_pa_mark_point(self(p).inner, id, point, when);
        };
        mark_discarded = [](u_pacing_app *p, int64_t id, int64_t when) {
            u_pa_mark_discarded(self(p).inner, id, when);
        };
        mark_delivered = [](u_pacing_app *p, int64_t id, int64_t when, int64_t display) {
            if (self(p).capturing) self(p).history.deliver(id, when, display);
            pocketxr_note_app_delivery();
            u_pa_mark_delivered(self(p).inner, id, when, display);
        };
        latched = [](u_pacing_app *p, int64_t id, int64_t when, int64_t system_id) {
            auto &a = self(p);
            if (a.capturing) {
                auto selected=a.history.select(id,when);
                a.last_latched=selected.app;
                pocketxr::source_latch.latch(system_id,selected);
            }
            u_pa_latched(a.inner, id, when, system_id);
        };
        retired = [](u_pacing_app *p, int64_t id, int64_t when) {
            u_pa_retired(self(p).inner, id, when);
        };
        destroy = [](u_pacing_app *p) { delete &self(p); };
    }
    ~AppPacer() {
        u_pa_destroy(&inner);
        if (!report.empty()) {
            std::ofstream(report) << "{\"adaptive\":" << (adaptive ? "true" : "false")
                << ",\"predictions\":" << predictions << ",\"advanced\":" << advanced
                << ",\"total_ns\":" << total_ns << ",\"peak_ns\":" << peak_ns << "}\n";
        }
    }
};

struct Factory final : u_pacing_app_factory {
    u_pacing_app_factory *inner;
    explicit Factory(u_pacing_app_factory *original) : inner(original) {
        create = [](u_pacing_app_factory *f, u_pacing_app **out) {
            auto *factory = static_cast<Factory *>(f)->inner;
            const auto result = factory->create(factory, out);
            if (result == XRT_SUCCESS && *out) {
                if (auto *app = new (std::nothrow) AppPacer(*out)) *out = app;
            }
            return result;
        };
        destroy = [](u_pacing_app_factory *f) {
            auto *factory = static_cast<Factory *>(f);
            u_paf_destroy(&factory->inner);
            delete factory;
        };
    }
};
}

extern "C" xrt_result_t pocketxr_pacing_create(u_pacing_app_factory **out) {
    const auto result = u_pa_factory_create(out);
    if (result == XRT_SUCCESS && *out) {
        if (auto *factory = new (std::nothrow) Factory(*out)) *out = factory;
    }
    return result;
}

extern "C" void pocketxr_latch_woke(int64_t id, int64_t when) {
    pocketxr::latch_trial.reset(id,when);
}

extern "C" void pocketxr_latch_begin(int64_t id) {
    auto &trial=pocketxr::latch_trial;
    const auto deadline=trial.take_deadline(id);
    if (!deadline) return;
    const auto start=os_monotonic_get_ns();
    if (deadline<=start) return;
    const timespec at{deadline/1'000'000'000,deadline%1'000'000'000};
    int status;
    do {
        status=clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&at,nullptr);
    } while (status==EINTR);
    if (status==0) trial.waited(os_monotonic_get_ns()-start);
}
