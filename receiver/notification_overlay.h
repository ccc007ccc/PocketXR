// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "application.h"
#include "render/imgui_impl.h"
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace pocketxr {
// At most one layout task runs. Superseded cards never reach the GPU. The
// native activity outlives the stream, whose future joins before destruction.
class NotificationOverlay {
    using Payload=std::shared_ptr<const std::string>;
    using Image=std::vector<std::byte>;
    std::future<Image> job;
    Payload rendering, displayed;
    ImTextureID texture=0;
    ImVec2 size{};

    static Image render(ANativeActivity *activity,Payload payload) {
        JNIEnv *env=nullptr;
        if(activity->vm->AttachCurrentThread(&env,nullptr)!=JNI_OK) return {};
        struct Finally {
            JavaVM *vm;
            JNIEnv *env;
            ~Finally() {
                if(env->ExceptionCheck()) env->ExceptionClear();
                vm->DetachCurrentThread();
            }
        } detach{activity->vm,env};
        auto cls=env->GetObjectClass(activity->clazz);
        if(!cls) return {};
        auto method=env->GetMethodID(cls,"renderNotification","([B)[B");
        if(!method) return {};
        auto bytes=env->NewByteArray(payload->size());
        if(!bytes) return {};
        env->SetByteArrayRegion(bytes,0,payload->size(),reinterpret_cast<const jbyte *>(payload->data()));
        if(env->ExceptionCheck()) return {};
        auto png=static_cast<jbyteArray>(env->CallObjectMethod(activity->clazz,method,bytes));
        if(env->ExceptionCheck() || !png) return {};
        const auto length=env->GetArrayLength(png);
        if(length<24 || length>1024*1024) return {};
        Image image(length);
        env->GetByteArrayRegion(png,0,length,reinterpret_cast<jbyte *>(image.data()));
        if(env->ExceptionCheck()) return {};
        return image;
    }
public:
    void reset(imgui_context &ctx) {
        if(texture) ctx.retire_texture(texture);
        texture=0;
        displayed.reset();
    }
    // Called by the render thread once per visible toast frame.
    bool prepare(imgui_context &ctx,const Payload &current) {
        if(current==displayed) return texture!=0;
        reset(ctx);
        if(!current) return false;
        try {
            if(job.valid()) {
                if(job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
                auto image=job.get();
                if(rendering==current) {
                    rendering.reset();
                    displayed=current;
                    if(image.empty()) return false;
                    // Width and height from the locally generated PNG's IHDR.
                    const auto dimension=[&](size_t index) {
                        uint32_t n=0;
                        for(size_t i=index;i<index+4;++i) n=(n<<8)|std::to_integer<unsigned>(image[i]);
                        return n;
                    };
                    const auto w=dimension(16),h=dimension(20);
                    if(!w || !h || w>1024 || h>512) return false;
                    size={float(w),float(h)};
                    texture=ctx.load_texture(std::span<const std::byte>(image));
                    return texture!=0;
                }
            }
            rendering=current;
            job=std::async(std::launch::async,render,application::native_app()->activity,current);
        } catch(const std::exception &) {
            rendering.reset();
            displayed=current;
        }
        return false;
    }
    bool pending() const { return job.valid(); }
    ImVec2 extent() const { return size; }
    void draw() const { ImGui::Image(texture,size); }
};
}
