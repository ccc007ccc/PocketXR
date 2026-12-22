// SPDX-License-Identifier: BSL-1.0
// Compile the pinned fake pacer in this translation unit so its private
// frame history and ID counter survive a live refresh-rate change.
#include "util/u_pacing_compositor_fake.c"

void
pocketxr_set_pacer_period(struct u_pacing_compositor *upc, int64_t period_ns);

void
pocketxr_set_pacer_period(struct u_pacing_compositor *upc, int64_t period_ns)
{
    struct fake_timing *ft = fake_timing(upc);
    if (ft->frame_period_ns == period_ns) return;
    struct frame *last = &ft->frames[(uint64_t)ft->frame_id_generator % FRAME_COUNT];
    if (last->predicted_present_time_ns > 0) ft->last_present_time_ns = last->predicted_present_time_ns;
    ft->frame_period_ns = period_ns;
    int64_t budget = get_percent_of_time(period_ns, fabsf(debug_get_float_option_comp_time_fraction_percent()));
    int64_t minimum = time_ms_f_to_ns(debug_get_float_option_min_comp_time_ms());
    ft->comp_time_ns = budget < minimum ? minimum : budget;
}
