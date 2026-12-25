// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xrt/xrt_defines.h"
#include "xrt/xrt_results.h"
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct xrt_device;
struct xrt_system_compositor;
struct comp_layer_accum;
struct u_pacing_app_factory;
xrt_result_t pocketxr_pacing_create(struct u_pacing_app_factory **);
void pocketxr_latch_woke(int64_t frame_id, int64_t when_ns);
void pocketxr_latch_begin(int64_t frame_id);
void pocketxr_note_app_delivery(void);

// Offline poses are enabled only by the self-test, never by default.
void pocketxr_configure_runtime(int offline_test, const char *capture_directory);
bool pocketxr_runtime_available(void);
bool pocketxr_offline_test(void);
xrt_result_t pocketxr_compositor_create_system(struct xrt_device *, struct xrt_system_compositor **);
xrt_result_t pocketxr_render_layers(const struct comp_layer_accum *);
void pocketxr_render_shutdown(void);

struct pocketxr_tracking {
    int64_t timestamp_ns;
    int64_t input_timestamp_ns;
    uint64_t source_timestamp_ns;
    bool connected;
    struct xrt_space_relation head;
    struct xrt_space_relation grip[2];
    struct xrt_space_relation aim[2];
    struct xrt_pose eyes[2];
    struct xrt_fov fov[2];
    float trigger[2], squeeze[2];
    struct xrt_vec2 stick[2];
    bool a, b, x, y, menu, stick_click[2];
    bool a_touch, b_touch, x_touch, y_touch;
    bool trigger_touch[2], stick_touch[2], rest_touch[2], trigger_near[2], thumb_near[2];
};
void pocketxr_update_tracking(const struct pocketxr_tracking *);
void pocketxr_get_tracking(struct pocketxr_tracking *);
void pocketxr_notify_connection(bool connected);
void pocketxr_note_tracking_sample(int64_t query_time,uint64_t source_time);
uint64_t pocketxr_tracking_source_for_time(int64_t query_time);
#ifdef __cplusplus
}
#include <string>
std::string pocketxr_capture_directory();
struct PocketXRHand;
void pocketxr_update_hand(const PocketXRHand &);
#endif
