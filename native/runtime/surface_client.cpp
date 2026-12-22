// SPDX-License-Identifier: GPL-3.0-or-later
#include "surface_client.h"
#include "codec_probe.h"
#include "util/comp_layer_accum.h"
#include "util/comp_swapchain.h"
#include "android/android_globals.h"
#include "android/android_load_class.hpp"
#include <jnipp.h>
#include <android/hardware_buffer.h>
#include <android/native_window_jni.h>
#include <android/log.h>
#include <poll.h>

namespace pocketxr {
namespace {
// Monado's class loader caches JNIEnv in jnipp's thread-local storage. Let
// jnipp own the attachment until thread exit, including across reconnects.
struct LocalFrame {
    JNIEnv *env=nullptr;
    LocalFrame() {
        try { env=jni::env(); } catch(...) { return; }
        if(env->PushLocalFrame(24)!=JNI_OK) {
            env->ExceptionClear();
            env=nullptr;
        }
    }
    ~LocalFrame() {
        if(!env) return;
        if(env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
};
}
bool launch_v4l2_helper(int pipe) {
    LocalFrame a;
    auto *env=a.env;
    auto context=static_cast<jobject>(android_globals_get_activity());
    if(!context) context=static_cast<jobject>(android_globals_get_context());
    if(!env || !context) return false;
    auto loaded=xrt::auxiliary::android::loadClassFromRuntimeApk(context,"org.pocketxr.VideoProducer");
    if(loaded.isNull() || env->ExceptionCheck()) return false;
    auto type=static_cast<jclass>(loaded.object().getHandle());
    auto method=env->GetStaticMethodID(type,"connectEncoder","(Landroid/content/Context;I)Z");
    return method && env->CallStaticBooleanMethod(type,method,context,pipe) && !env->ExceptionCheck();
}
SurfaceClient::~SurfaceClient() {
    if (fd >= 0) close(fd);
    if (client) {
        LocalFrame a;
        if (auto *env = a.env) {
            auto type = env->GetObjectClass(client);
            auto method = env->GetMethodID(type,"close","()V");
            if (method) env->CallVoidMethod(client,method);
            env->DeleteLocalRef(type);
            env->DeleteGlobalRef(client);
        }
    }
}
bool SurfaceClient::connect(ANativeWindow *left, ANativeWindow *right) {
    LocalFrame a;
    auto *env = a.env;
    auto context = static_cast<jobject>(android_globals_get_activity());
    if (!context) context=static_cast<jobject>(android_globals_get_context());
    if (!env || !context) return false;
    int pipes[2];
    if (socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,pipes)) return false;
    fd = pipes[0];
    try {
        auto loaded = xrt::auxiliary::android::loadClassFromRuntimeApk(context,"org.pocketxr.VideoProducer");
        if (!loaded.isNull() && !env->ExceptionCheck()) {
            auto type = static_cast<jclass>(loaded.object().getHandle());
            auto method = env->GetStaticMethodID(type,"connect",
                "(Landroid/content/Context;Landroid/view/Surface;Landroid/view/Surface;I)Lorg/pocketxr/VideoProducer;");
            if (method) {
                auto l = ANativeWindow_toSurface(env,left);
                auto r = ANativeWindow_toSurface(env,right);
                if (l && r && !env->ExceptionCheck()) {
                    auto result = env->CallStaticObjectMethod(type,method,context,l,r,pipes[1]);
                    if (result && !env->ExceptionCheck()) client = env->NewGlobalRef(result);
                }
            }
        }
    } catch (...) {}
    close(pipes[1]);
    SurfaceDone ready;
    return client && set_timeouts(fd,1500) && receive_message(fd,ready) && ready.timestamp==0 && set_timeouts(fd,500);
}
bool SurfaceClient::submit(PocketXRSurfaceEncoder &encoder, int frame, const comp_layer *projection, int64_t &wait) {
    SurfaceFrame message{};
    if (projection) {
        const auto &d=projection->data;
        message.alpha=(d.flags & XRT_LAYER_COMPOSITION_BLEND_TEXTURE_SOURCE_ALPHA_BIT)!=0;
        message.straight=(d.flags & XRT_LAYER_COMPOSITION_UNPREMULTIPLIED_ALPHA_BIT)!=0;
        if (d.flags & XRT_LAYER_COMPOSITION_COLOR_BIAS_SCALE) {
            auto copy=[](float (&dst)[4],const auto &c) { dst[0]=c.r;dst[1]=c.g;dst[2]=c.b;dst[3]=c.a; };
            copy(message.scale,d.color_scale);
            copy(message.bias,d.color_bias);
        }
    }
    AHardwareBuffer *upload[2]{};
    bool ok = true;
    for (int eye=0;eye<2;++eye) {
        auto &v = message.eyes[eye];
        if (!projection) { v.slot=surface_slots; continue; }
        auto &d = projection->data;
        auto &sub = (d.type==XRT_LAYER_PROJECTION ? d.proj.v[eye] : d.depth.v[eye]).sub;
        auto *sc = reinterpret_cast<struct comp_swapchain *>(projection->sc_array[eye]);
        auto key = sc->base.limited_unique_id.data;
        if (!key || sub.image_index>=sc->vkic.image_count) { ok=false; break; }
        unsigned slot=0;
        while (slot<surface_slots && (slots[slot].chain!=key || slots[slot].index!=sub.image_index)) ++slot;
        if (slot==surface_slots) {
            slot = next++%surface_slots;
            VkMemoryGetAndroidHardwareBufferInfoANDROID info{VK_STRUCTURE_TYPE_MEMORY_GET_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
            info.memory=sc->vkic.images[sub.image_index].memory;
            if (sc->vk->vkGetMemoryAndroidHardwareBufferANDROID(sc->vk->device,&info,&upload[eye])!=VK_SUCCESS) {
                ok=false;
                break;
            }
            slots[slot]={key,sub.image_index};
        }
        auto format = sc->vkic.info.format;
        auto rect = sub.norm_rect;
        v = {slot,upload[eye]!=nullptr,sub.array_index,d.flip_y,
             format==VK_FORMAT_R8G8B8A8_SRGB || format==VK_FORMAT_B8G8R8A8_SRGB,
             rect.x,rect.y,rect.w,rect.h};
    }
    if (ok) {
        message.timestamp=encoder.reserve_external(frame);
        ok=send_message(fd,message);
    }
    for (auto *buffer : upload) if (buffer) {
        if (ok) ok=AHardwareBuffer_sendHandleToUnixSocket(buffer,fd)==0;
        AHardwareBuffer_release(buffer);
    }
    // ColorOS may freeze a bound provider during a game. Only check Binder
    // liveness on an overdue pair.
    pollfd events{fd,POLLIN,0};
    if (ok && TEMP_FAILURE_RETRY(poll(&events,1,25))==0) {
        LocalFrame a;
        if (auto *env=a.env) {
            auto type=env->GetObjectClass(client);
            auto method=env->GetMethodID(type,"checkWorker","()Z");
            ok=method && env->CallBooleanMethod(client,method)==JNI_TRUE;
            env->DeleteLocalRef(type);
        } else ok=false;
    }
    SurfaceDone done;
    if (!ok || !receive_message(fd,done) || done.timestamp!=message.timestamp) return false;
    encoder.complete_external(done.swap);
    wait=done.wait;
    return true;
}
}
