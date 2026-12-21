// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <android/native_window.h>
#include <memory>
#include <cstdint>

// The telemetry thread publishes a SurfaceView. The compositor only samples it
// while a preview is requested. Size is one eye, in pixels.
struct PhoneOutput {
    std::shared_ptr<ANativeWindow> window;
    int mode=0, width=0, height=0;
    static PhoneOutput scaled(int mode,int eye_width,int eye_height);
};
void pocketxr_publish_output(PhoneOutput output);
PhoneOutput pocketxr_phone_output();

// Local preview only. The XR display period and encoder settings stay fixed.
class PreviewPacing {
    int limit=24, frames=0, overruns=0, stable=0;
public:
    int fps() const { return limit; }
    void sample(int64_t submit_ns,int hz) {
        if(hz<=0) return;
        if(submit_ns>=1000000000LL/hz) ++overruns;
        if(++frames<hz) return;
        if(overruns>=3) { if(limit>6) limit/=2; stable=0; }
        else if(overruns==0 && limit<24) {
            if(++stable>=2) { limit*=2; stable=0; }
        } else stable=0;
        frames=overruns=0;
    }
};
struct PreviewStatistics { int mode, frames, limit; };
PreviewStatistics pocketxr_take_preview_statistics();

// One downscaled texture and at most one pending frame. Never wait for the
// Android display queue on the streaming thread. Construct/close in encoder GL.
class PhonePreview {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    PhonePreview();
    ~PhonePreview();
    PhonePreview(const PhonePreview&)=delete;
    PhonePreview& operator=(const PhonePreview&)=delete;
    bool begin(const PhoneOutput& output,int fps=24);
    void copy_eye(int eye,int width,int height,bool side_by_side);
    void publish(); // Called in the producer's GL context after both copies.
    uint64_t presented() const;
};
