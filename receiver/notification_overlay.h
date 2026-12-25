// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "application.h"
#include "notification.h"
#include "notification_blur.h"
#include "notification_motion.h"
#include "render/imgui_impl.h"
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace pocketxr {
struct NotificationMessage {
    std::string bytes;
    NotificationStyle style;
    XrTime received;
};

// At most one layout task runs. Superseded cards never reach the GPU. The
// native activity outlives the stream, whose future joins before destruction.
class NotificationOverlay {
public:
    using Payload=std::shared_ptr<const NotificationMessage>;
private:
    using Image=std::vector<std::byte>;
    std::future<Image> job;
    Payload rendering, displayed;
    XrSwapchainSubImage image{};
    XrCompositionLayerQuad quad{};
    CardFollow follow{};
    XrTime appeared=0;
    float fade=0;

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
        auto &data=payload->bytes;
        auto bytes=env->NewByteArray(data.size());
        if(!bytes) return {};
        env->SetByteArrayRegion(bytes,0,data.size(),reinterpret_cast<const jbyte *>(data.data()));
        if(env->ExceptionCheck()) return {};
        auto png=static_cast<jbyteArray>(env->CallObjectMethod(activity->clazz,method,bytes));
        if(env->ExceptionCheck() || !png) return {};
        const auto length=env->GetArrayLength(png);
        if(length<24 || length>1024*1024) return {};
        Image result(length);
        env->GetByteArrayRegion(png,0,length,reinterpret_cast<jbyte *>(result.data()));
        if(env->ExceptionCheck()) return {};
        return result;
    }

    // The GUI is hidden while a card owns this swapchain. Submit the same
    // released subimage until it changes instead of redrawing it every frame.
    static XrSwapchainSubImage upload(imgui_context &ctx,const Image &png,XrTime time) {
        if(png.empty()) return {};
        const auto dimension=[&](size_t index) {
            uint32_t n=0;
            for(size_t i=index;i<index+4;++i) n=(n<<8)|std::to_integer<unsigned>(png[i]);
            return n;
        };
        const auto w=dimension(16),h=dimension(20);
        if(!w || !h || w>1024 || h>512) return {};
        const ImVec2 size{float(w),float(h)};
        auto texture=ctx.load_texture(std::span<const std::byte>(png),"",false);
        if(!texture) return {};
        ctx.set_controllers_enabled(false);
        ctx.new_frame(time);
        ImGui::SetNextWindowPos(ctx.layers()[0].vp_center(),ImGuiCond_Always,{0.5f,0.5f});
        ImGui::SetNextWindowSize(size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
        ImGui::Begin("##phone-notification",nullptr,ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings);
        ImGui::Image(texture,size);
        ImGui::End();
        ImGui::PopStyleVar();
        auto layers=ctx.end_frame();
        ctx.retire_texture(texture);
        for(auto &[_,layer]:layers) {
            auto extent=layer.subImage.imageRect.extent;
            if(extent.width==int(w) && extent.height==int(h)) return layer.subImage;
        }
        return {};
    }

    void replace(imgui_context &ctx,const Payload &current,XrTime time) {
        if(displayed && image.swapchain && displayed->bytes==current->bytes) {
            displayed=current;
            return;
        }
        appeared=0;
        image={};
        displayed.reset();
        try {
            if(job.valid()) {
                if(job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
                auto png=job.get();
                if(rendering==current) {
                    rendering.reset();
                    displayed=current;
                    image=upload(ctx,png,time);
                    return;
                }
            }
            rendering=current;
            job=std::async(std::launch::async,render,application::native_app()->activity,current);
        } catch(const std::exception &) {
            rendering.reset();
            displayed=current;
        }
    }

public:
    void reset() {
        follow={};
        appeared=0;
        displayed.reset();
        rendering.reset();
        image={};
        quad={};
    }
    bool failed(const Payload &message) const { return message && displayed==message && !image.swapchain; }
    bool visible() const { return quad.subImage.swapchain!=XR_NULL_HANDLE; }
    float opacity() const { return fade; }
    bool blurred() const { return visible() && displayed->style.blur && displayed->style.opacity<100; }
    const XrCompositionLayerQuad &layer() const { return quad; }

    void prepare(imgui_context &ctx,const Payload &current,XrTime time,float alpha) {
        if(!current) {
            if(displayed || rendering) reset();
            if(job.valid() && job.wait_for(std::chrono::seconds(0))==std::future_status::ready) job={};
            return;
        }
        quad={};
        if(current!=displayed) replace(ctx,current,time);
        if(!image.swapchain) return;
        const auto world=application::space(xr::spaces::world);
        auto head=application::locate_controller(application::space(xr::spaces::view),world,time);
        if(!head) { follow={}; return; }
        follow.update(head->second,time);
        if(!appeared) appeared=time;
        const auto motion=CardMotion::sample(float(time-appeared)*1e-9f,alpha,follow.stretch);
        fade=motion.alpha;
        if(fade<=0) return;
        const auto q=follow.orientation;
        const auto &vp=ctx.layers()[0];
        const float meters=vp.size.x/vp.vp_size.x*(current->style.scale/100.f);
        const float height=meters*image.imageRect.extent.height;
        const auto p=head->first+q*(CardFollow::anchor-glm::vec3(0,height*motion.down,0));
        quad={
            .type=XR_TYPE_COMPOSITION_LAYER_QUAD,
            .layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT,
            .space=world,
            .eyeVisibility=XR_EYE_VISIBILITY_BOTH,
            .subImage=image,
            .pose={{q.x,q.y,q.z,q.w},{p.x,p.y,p.z}},
            .size={meters*image.imageRect.extent.width*motion.width,height*motion.height}
        };
    }

    NotificationBlur backdrop(const XrPosef &eye,const XrFovf &fov,XrExtent2Di extent) const {
        if(!blurred()) return {};
        return NotificationBlur::project(quad,eye,fov,extent,displayed->style,fade);
    }
};
}
