// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../stream_metrics.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct pxr_alvr_handle pxr_alvr_handle;
struct pxr_pose { float orientation[4],position[3],linear_velocity[3],angular_velocity[3]; uint32_t flags; };
struct pxr_fov { float left,right,up,down; };
struct pxr_tracking {
    int64_t timestamp_ns;
    uint64_t source_timestamp_ns;
    struct pxr_pose head,grip[2],aim[2],eyes[2];
    struct pxr_fov fov[2];
};
struct pxr_input { uint32_t id; float value; int64_t timestamp_ns; };
struct pxr_peer {
    char model[128];
    uint32_t protocol,eye_width,eye_height,microphone_rate,refresh_count;
    float refresh_rates[16];
};
struct pxr_callbacks {
    void *user;
    bool (*configure)(void *,const struct pxr_peer *,uint32_t *,uint32_t *,float *);
    void (*tracking)(void *,const struct pxr_tracking *);
    void (*inputs)(void *,const struct pxr_input *,size_t);
    void (*connection)(void *,bool);
    void (*microphone)(void *,const uint8_t *,size_t,int64_t);
    bool (*recenter)(void *,int64_t);
};
pxr_alvr_handle *pxr_alvr_create(const char *configuration,const struct pxr_callbacks *);
void pxr_alvr_destroy(pxr_alvr_handle *);
void pxr_alvr_stop(pxr_alvr_handle *);
bool pxr_alvr_connected(const pxr_alvr_handle *);
uint64_t pxr_alvr_generation(const pxr_alvr_handle *);
uint64_t pxr_alvr_video_drops(const pxr_alvr_handle *);
void pxr_alvr_metrics(const pxr_alvr_handle *, struct PocketXRStreamMetrics *);
uint32_t pxr_alvr_protocol(const pxr_alvr_handle *);
void pxr_alvr_set_video_queue(pxr_alvr_handle *,uint32_t);
void pxr_alvr_set_enabled(pxr_alvr_handle *,bool);
bool pxr_alvr_begin_frame(pxr_alvr_handle *,int,uint64_t);
void pxr_alvr_encoded(pxr_alvr_handle *,int,uint32_t,const uint8_t *,size_t);
bool pxr_alvr_speaker(pxr_alvr_handle *,const uint8_t *,size_t);
bool pxr_alvr_microphone(pxr_alvr_handle *,bool);
bool pxr_alvr_haptic(pxr_alvr_handle *,int,int64_t,float,float);
bool pxr_alvr_take_keyframe_request(pxr_alvr_handle *);
size_t pxr_alvr_statistics(const pxr_alvr_handle *,char *,size_t);
#ifdef __cplusplus
}
#endif
