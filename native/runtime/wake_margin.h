// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

// Monado estimates CPU, draw and GPU work. Learn only the extra scheduling
// jitter left over when the application fence is signalled near latch time.
// All callbacks for one app are serialized by the multi-compositor.
class WakeMargin {
    struct Prediction {
        int64_t id = -1, latch = 0, period = 0;
    };
    std::array<Prediction, 8> pending{};
    int64_t period = 0, lead = 0, margin = 0, stable = 0;
public:
    void timing(int64_t interval, int64_t extra) {
        if (interval != period) {
            pending = {};
            margin = stable = 0;
        }
        period = interval;
        lead = extra;
    }

    int64_t advance(int64_t id, int64_t now, int64_t wake, int64_t display, int64_t app_period) {
        auto &p = pending[static_cast<uint64_t>(id) % pending.size()];
        p = {};
        // Leave slow applications, missed wakeups and startup estimates alone.
        if (period <= 0 || lead <= 0 || lead >= period || app_period != period || wake <= now)
            return 0;
        const auto latch = display - lead;
        const auto budget = latch - wake;
        if (budget <= 0 || budget >= period) return 0;
        p = {id, latch, period};
        return std::min({margin, (wake - now) / 2, period - budget});
    }

    void ready(int64_t id, int64_t when) {
        auto &p = pending[static_cast<uint64_t>(id) % pending.size()];
        if (p.id != id || !p.period) return;
        if (when >= p.latch - 250'000) {
            margin = std::min<int64_t>({margin + 500'000, period / 6, 2'000'000});
            stable = 0;
        } else if ((stable += period) >= 1'000'000'000) {
            margin = std::max<int64_t>(0, margin - 250'000);
            stable = 0;
        }
        p = {};
    }
};
