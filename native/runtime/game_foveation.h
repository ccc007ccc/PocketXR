// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct xrt_compositor;
struct xrt_swapchain;
struct xrt_layer_data;
void pocketxr_foveation_context(struct xrt_compositor *,void *);
void pocketxr_forget_foveation(uint64_t);
void pocketxr_game_projection(struct xrt_compositor *,struct xrt_swapchain **,const struct xrt_layer_data *);
void pocketxr_reset_foveation(void);
// Positive levels are active. Negative codes describe the last blocked GLES
// projection. Zero means disabled or no supported projection observed yet.
enum pocketxr_focus_status {
    POCKETXR_FOCUS_LAYOUT = -1,
    POCKETXR_FOCUS_CONTEXT = -2,
    POCKETXR_FOCUS_DRIVER = -3,
};
int pocketxr_game_foveation_status(void);
#ifdef __cplusplus
}
#endif
