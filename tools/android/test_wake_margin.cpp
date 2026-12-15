// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/runtime/wake_margin.h"
#include <cassert>
#include <iostream>

int main() {
    for (auto hz : {72, 80, 90, 120}) {
        WakeMargin pacing;
        const int64_t period = 1'000'000'000 / hz;
        const int64_t cap = std::min<int64_t>(2'000'000, period / 6);
        const int64_t lead = 7'000'000;
        const int64_t latch = 200'000'000;
        const int64_t wake = latch - 4'000'000;
        const int64_t now = wake - 5'000'000;
        const int64_t display = latch + lead;
        auto advance = [&](int id) { return pacing.advance(id, now, wake, display, period); };
        assert(advance(0) == 0);
        pacing.timing(period, lead);
        for (int i = 1; i <= 12; ++i) {
            assert(advance(i) == std::min<int64_t>(cap, (i - 1) * 500'000));
            pacing.ready(i, latch - 100'000);
            pacing.ready(i, latch); // A duplicated fence must be ignored.
        }
        assert(advance(13) == cap);
        assert(pacing.advance(14, wake - 40'000, wake, display, period) == 20'000);
        assert(pacing.advance(15, wake, wake, display, period) == 0);
        assert(pacing.advance(16, now, wake, display, period * 2) == 0);
        assert(pacing.advance(17, now, wake, display + period, period) == 0);
        for (int i = 18; i < hz * 10 + 18; ++i) {
            advance(i);
            pacing.ready(i, latch - 2'000'000);
        }
        assert(advance(2000) == 0);
        advance(2008);
        pacing.ready(2000, latch); // Stale ring slot.
        assert(advance(2009) == 0);
        pacing.ready(2009, latch);
        assert(advance(2010) > 0);
        pacing.timing(period + 1, lead);
        pacing.ready(2010, latch);
        assert(pacing.advance(2011, now, wake, display, period + 1) == 0);
        std::cout << hz << " Hz passed, maximum " << cap << " ns\n";
    }
}
