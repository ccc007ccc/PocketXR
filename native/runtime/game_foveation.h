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
int pocketxr_game_foveation_active(void);
#ifdef __cplusplus
}
#endif
