// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime_bridge.h"
#include "source_timing.h"
#include "util/u_pacing.h"
#include "wake_margin.h"
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <string>

namespace {
// Decorate the pinned Monado pacer per client. Only the CPU wake deadline
// moves. Retain its frame IDs, predicted display times and GPU fence handling.
struct AppPacer final : u_pacing_app {
    u_pacing_app *inner;
    WakeMargin jitter;
    const bool capturing = !pocketxr_capture_directory().empty();
    pocketxr::AppFrameHistory history;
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
            self(p).jitter.timing(period, extra);
            u_pa_info(self(p).inner, display, period, extra);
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
            if (self(p).capturing) pocketxr::source_latch.latch(system_id, self(p).history.select(id, when));
            u_pa_latched(self(p).inner, id, when, system_id);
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
