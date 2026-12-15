// SPDX-License-Identifier: GPL-3.0-or-later
#include <vector>
#include "phone_panel.h"
#include "preview.h"
#include "profile.h"
#include "android/android_load_class.hpp"
#include <android/native_window_jni.h>
#include <android/log.h>

// Optional UI, loaded like Monado's lifecycle listener in the game process.
// Never transfer pairing data to Binder, telemetry or the log.
jobject pocketxr_create_panel(JNIEnv *env,jobject context,const std::string &pin,int backend) {
    jobject result=nullptr;
    if(env->PushLocalFrame(32)!=JNI_OK) { env->ExceptionClear(); return nullptr; }
    try {
        auto loaded=xrt::auxiliary::android::loadClassFromRuntimeApk(context,"org.pocketxr.PhonePanel");
        if(!loaded.isNull() && !env->ExceptionCheck()) {
            auto type=(jclass)loaded.object().getHandle();
            auto ctor=env->GetMethodID(type,"<init>","(Landroid/app/Activity;Ljava/lang/String;I)V");
            if(ctor && !env->ExceptionCheck()) {
                auto panel=env->NewObject(type,ctor,context,env->NewStringUTF(pin.c_str()),backend);
                if(panel && !env->ExceptionCheck()) result=env->NewGlobalRef(panel);
            }
        }
    } catch(...) {}
    if(env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
    if(!result) __android_log_print(ANDROID_LOG_WARN,"PocketXRPreview","Phone panel unavailable");
    return result;
}
bool pocketxr_update_panel(JNIEnv *env,jobject panel,int mode) {
    auto profile=pocketxr_current_profile();
    auto output=PhoneOutput::scaled(mode,profile.eye_width,profile.eye_height);
    if(panel && env->PushLocalFrame(8)==JNI_OK) {
        auto method=env->GetMethodID(env->GetObjectClass(panel),"update","(III)Landroid/view/Surface;");
        if(method && !env->ExceptionCheck()) {
            auto view=env->CallObjectMethod(panel,method,mode,output.width*output.mode,output.height);
            if(view && output.mode && !env->ExceptionCheck()) {
                if(auto *window=ANativeWindow_fromSurface(env,view))
                    output.window.reset(window,ANativeWindow_release);
            }
        }
        if(env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    if(env->ExceptionCheck()) env->ExceptionClear();
    bool ready=!panel || !output.mode || output.window!=nullptr;
    pocketxr_publish_output(std::move(output));
    return ready;
}
