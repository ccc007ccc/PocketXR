// SPDX-License-Identifier: GPL-3.0-or-later
#include "profile.h"
#include "resolution.h"
#include "runtime_bridge.h"
#include "xrt/xrt_instance.h"
#include <jni.h>
#include <android/log.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <cctype>
#include <arpa/inet.h>
#include <iomanip>

namespace {
std::mutex mutex;
constexpr pocketxr_stream_profile defaults{1548,1656,72,30,75,2064,2208,3,0,{},"Quest 3",2,1,100,0,1,1,0,0,1548,1656,0};
pocketxr_stream_profile profile=defaults;
JavaVM *context_vm=nullptr;
jobject context_ref=nullptr;
std::string package_name;
bool use_surface_producer=false;
bool resolve(pocketxr_stream_profile &p) {
    const int scale=pocketxr::video_scale(p.reference_width,p.reference_height,p.render_scale_percent,p.refresh_hz);
    if(!scale) return false;
    p.render_width=pocketxr::eye_pixels(p.reference_width,p.render_scale_percent);
    p.render_height=pocketxr::eye_pixels(p.reference_height,p.render_scale_percent);
    p.eye_width=pocketxr::eye_pixels(p.reference_width,scale);
    p.eye_height=pocketxr::eye_pixels(p.reference_height,scale);
    in_addr address{};
    if(p.backend<0 || p.backend>3 || (p.headset_address[0] &&
       inet_pton(AF_INET,p.headset_address,&address)!=1)) return false;
    return p.phone_preview>=0 && p.phone_preview<=2 && p.video_queue>=1 && p.video_queue<=4 && p.keyframe_seconds>=1 && p.keyframe_seconds<=5 &&
           p.haptic_percent>=0 && p.haptic_percent<=100 && p.stick_deadzone>=0 && p.stick_deadzone<=30 &&
           ((p.game_audio|p.headset_mic|p.transport_tcp)&~1)==0 &&
           p.total_bitrate_mbps>=10 && p.total_bitrate_mbps<=200 && p.encoder_backend>=0 && p.encoder_backend<=2;
}
}
extern "C" pocketxr_stream_profile pocketxr_current_profile() {
    std::lock_guard lock(mutex); return profile;
}
extern "C" bool pocketxr_use_surface_producer() {
    std::lock_guard lock(mutex);
    return use_surface_producer;
}
extern "C" void pocketxr_load_profile(const xrt_instance_info *info) {
    bool producer=false;
    auto selected=defaults;
    std::string package;
    JNIEnv *env=nullptr;
    auto *vm=info?reinterpret_cast<JavaVM *>(info->platform_info.vm):nullptr;
    bool frame=false;
    bool attached=false;
    if(vm) {
        auto status=vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6);
        if(status==JNI_EDETACHED) {
            attached=vm->AttachCurrentThread(&env,nullptr)==JNI_OK;
            if(!attached) env=nullptr;
        } else if(status!=JNI_OK) env=nullptr;
    }
    if(env && info->platform_info.context && env->PushLocalFrame(64)==JNI_OK) {
        frame=true;
        auto context=reinterpret_cast<jobject>(info->platform_info.context);
        auto type=env->GetObjectClass(context);
        auto get_package=env->GetMethodID(type,"getPackageName","()Ljava/lang/String;");
        auto name=get_package?static_cast<jstring>(env->CallObjectMethod(context,get_package)):nullptr;
        if(name && !env->ExceptionCheck()) {
            auto *chars=env->GetStringUTFChars(name,nullptr);
            if(chars) { package=chars; env->ReleaseStringUTFChars(name,chars); }
        }
        auto get_resolver=env->GetMethodID(type,"getContentResolver","()Landroid/content/ContentResolver;");
        auto resolver=get_resolver?env->CallObjectMethod(context,get_resolver):nullptr;
        auto uri_type=env->FindClass("android/net/Uri");
        auto bundle_type=env->FindClass("android/os/Bundle");
        if(resolver && uri_type && bundle_type && !env->ExceptionCheck()) {
            auto parse=env->GetStaticMethodID(uri_type,"parse","(Ljava/lang/String;)Landroid/net/Uri;");
            auto call=env->GetMethodID(env->GetObjectClass(resolver),"call",
                "(Landroid/net/Uri;Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;");
            auto get_int=env->GetMethodID(bundle_type,"getInt","(Ljava/lang/String;I)I");
            if(parse && call && get_int) {
                auto uri=env->CallStaticObjectMethod(uri_type,parse,env->NewStringUTF("content://org.khronos.openxr.runtime_broker"));
                // A launcher start may be the first contact after an APK update.
                // Provide a process lifetime token without polling the game.
                jobject extras=nullptr;
                if(package=="com.vrchat.oculus.quest") {
                    auto binder=env->FindClass("android/os/Binder");
                    auto token=env->NewObject(binder,env->GetMethodID(binder,"<init>","()V"));
                    extras=env->NewObject(bundle_type,env->GetMethodID(bundle_type,"<init>","()V"));
                    auto put=env->GetMethodID(bundle_type,"putBinder","(Ljava/lang/String;Landroid/os/IBinder;)V");
                    env->CallVoidMethod(extras,put,env->NewStringUTF("game_lifetime"),token);
                }
                auto reply=env->CallObjectMethod(resolver,call,uri,env->NewStringUTF("stream_profile"),nullptr,extras);
                if(reply && !env->ExceptionCheck()) {
                    auto read=[&](const char *key,int fallback) {
                        return env->CallIntMethod(reply,get_int,env->NewStringUTF(key),fallback);
                    };
                    producer=read("surface_producer",0)==1;
                    int scale=read("render_scale_percent",75),w=read("reference_width",2064),h=read("reference_height",2208);
                    pocketxr_stream_profile p{0,0,read("refresh_hz",72),
                                             read("total_bitrate_mbps",30),scale,w,h,read("backend_id",3),read("video_codec",0),{},"Quest 3",
                                             read("video_queue",2),read("keyframe_seconds",1),read("haptic_percent",100),
                                             read("stick_deadzone",0),read("game_audio",1),read("headset_mic",1),read("transport_tcp",0),
                                             read("phone_preview",0),0,0,read("encoder_backend",0)};
                    auto get_string=env->GetMethodID(bundle_type,"getString","(Ljava/lang/String;)Ljava/lang/String;");
                    auto address=get_string?static_cast<jstring>(env->CallObjectMethod(reply,get_string,env->NewStringUTF("headset_address"))):nullptr;
                    if(address && !env->ExceptionCheck()) {
                        auto chars=env->GetStringUTFChars(address,nullptr);
                        if(chars) {std::snprintf(p.headset_address,sizeof(p.headset_address),"%s",chars);env->ReleaseStringUTFChars(address,chars);}
                    }
                    auto model=get_string?static_cast<jstring>(env->CallObjectMethod(reply,get_string,env->NewStringUTF("headset_model"))):nullptr;
                    if(model && !env->ExceptionCheck()) {
                        auto chars=env->GetStringUTFChars(model,nullptr);
                        if(chars) {std::snprintf(p.headset_model,sizeof(p.headset_model),"%s",chars);env->ReleaseStringUTFChars(model,chars);}
                    }
                    if(!env->ExceptionCheck() && resolve(p)) selected=p;
                }
            }
        }
    }
    if(env && env->ExceptionCheck()) {
        env->ExceptionClear();
        __android_log_print(ANDROID_LOG_WARN,"PocketXRProfile","Using default stream profile");
    }
    if(frame) {
        std::lock_guard lock(mutex);
        if(context_ref) env->DeleteGlobalRef(context_ref);
        context_vm=vm; context_ref=env->NewGlobalRef(reinterpret_cast<jobject>(info->platform_info.context));
        env->PopLocalFrame(nullptr);
    }
    if(attached) vm->DetachCurrentThread();
    { std::lock_guard lock(mutex); profile=selected; package_name=package; use_surface_producer=producer; }
    __android_log_print(ANDROID_LOG_INFO,"PocketXRProfile","%s: render %dx%d, stream %dx%d per eye, %d Hz, %d Mbps total, requested_encoder=%d",
        package.c_str(),selected.render_width,selected.render_height,selected.eye_width,selected.eye_height,
        selected.refresh_hz,selected.total_bitrate_mbps,selected.encoder_backend);
    auto directory=pocketxr_capture_directory();
    if(!directory.empty()) {
        std::filesystem::create_directories(directory);
        std::ofstream output(directory+"/stream-profile.json");
        output<<"{\"package\":\""<<package<<"\",\"eye_width\":"<<selected.eye_width
              <<",\"eye_height\":"<<selected.eye_height<<",\"refresh_hz\":"<<selected.refresh_hz
              <<",\"render_width\":"<<selected.render_width<<",\"render_height\":"<<selected.render_height
              <<",\"reference_width\":"<<selected.reference_width<<",\"reference_height\":"<<selected.reference_height
              <<",\"render_scale_percent\":"<<selected.render_scale_percent<<",\"basis\":\"cached_geometry\""
              <<",\"total_bitrate_mbps\":"<<selected.total_bitrate_mbps<<",\"backend_id\":"<<selected.backend<<",\"video_codec\":"<<selected.video_codec<<",\"encoder_backend\":"<<selected.encoder_backend
              <<",\"headset_address\":"<<std::quoted(selected.headset_address)<<"}\n";
    }
}
extern "C" bool pocketxr_profile_headset(int width,int height,const char *model,int wivrn_decoders,pocketxr_stream_profile *preview) {
    if(width<640 || height<640 || width>16384 || height>16384) return false;
    std::string name=model?model:"",id;
    for(unsigned char c:name) if(std::isalnum(c)) id+=static_cast<char>(std::tolower(c));
    bool native=true;
    if(id.find("quest3s")!=std::string::npos || id.find("quest2")!=std::string::npos) { width=1832; height=1920; }
    else if(id.find("quest3")!=std::string::npos) { width=2064; height=2208; }
    else if(id.find("questpro")!=std::string::npos) { width=1800; height=1920; }
    else if(id=="oculusquest" || id.find("quest1")!=std::string::npos) { width=1440; height=1600; }
    else native=false;
    std::lock_guard lock(mutex);
    auto candidate=profile;
    candidate.reference_width=width; candidate.reference_height=height;
    std::snprintf(candidate.headset_model,sizeof(candidate.headset_model),"%s",name.c_str());
    if(!resolve(candidate)) return false;
    if(preview) { *preview=candidate; return true; }
    profile=candidate;
    auto directory=pocketxr_capture_directory();
    if(!directory.empty()) {
        std::ofstream output(directory+"/stream-profile.json");
        output<<"{\"package\":\""<<package_name<<"\",\"headset_model\":\""<<id<<"\",\"basis\":\""
              <<(native?"native_panel":"client_reported")<<"\",\"reference_width\":"<<width<<",\"reference_height\":"<<height
              <<",\"render_scale_percent\":"<<profile.render_scale_percent<<",\"eye_width\":"<<profile.eye_width
              <<",\"eye_height\":"<<profile.eye_height<<",\"refresh_hz\":"<<profile.refresh_hz
              <<",\"render_width\":"<<profile.render_width<<",\"render_height\":"<<profile.render_height
              <<",\"total_bitrate_mbps\":"<<profile.total_bitrate_mbps<<",\"backend_id\":"<<profile.backend<<",\"video_codec\":"<<profile.video_codec<<",\"encoder_backend\":"<<profile.encoder_backend
              <<",\"wivrn_decoders\":"<<wivrn_decoders
              <<",\"headset_address\":"<<std::quoted(profile.headset_address)<<"}\n";
    }
    __android_log_print(ANDROID_LOG_INFO,"PocketXRProfile","%s: %d%% of %dx%d -> render %dx%d, stream %dx%d per eye",id.c_str(),
        profile.render_scale_percent,width,height,profile.render_width,profile.render_height,profile.eye_width,profile.eye_height);
    JNIEnv *env=nullptr;
    bool attached=false;
    if(context_vm && context_ref) {
        auto status=context_vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6);
        if(status==JNI_EDETACHED) { attached=context_vm->AttachCurrentThread(&env,nullptr)==JNI_OK; if(!attached) env=nullptr; }
        else if(status!=JNI_OK) env=nullptr;
    }
    if(env && env->PushLocalFrame(64)==JNI_OK) {
        auto type=env->GetObjectClass(context_ref);
        auto get=env->GetMethodID(type,"getContentResolver","()Landroid/content/ContentResolver;");
        auto resolver=get?env->CallObjectMethod(context_ref,get):nullptr;
        if(resolver && !env->ExceptionCheck()) {
            auto uri_type=env->FindClass("android/net/Uri"),bundle_type=env->FindClass("android/os/Bundle");
            auto parse=env->GetStaticMethodID(uri_type,"parse","(Ljava/lang/String;)Landroid/net/Uri;");
            auto call=env->GetMethodID(env->GetObjectClass(resolver),"call",
                "(Landroid/net/Uri;Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;");
            auto ctor=env->GetMethodID(bundle_type,"<init>","()V");
            auto put_int=env->GetMethodID(bundle_type,"putInt","(Ljava/lang/String;I)V");
            auto put_string=env->GetMethodID(bundle_type,"putString","(Ljava/lang/String;Ljava/lang/String;)V");
            if(parse && call && ctor && put_int && put_string && !env->ExceptionCheck()) {
                auto values=env->NewObject(bundle_type,ctor);
                if(wivrn_decoders) env->CallVoidMethod(values,put_int,env->NewStringUTF("wivrn_decoders"),wivrn_decoders);
                env->CallVoidMethod(values,put_int,env->NewStringUTF("reference_width"),width);
                env->CallVoidMethod(values,put_int,env->NewStringUTF("reference_height"),height);
                env->CallVoidMethod(values,put_string,env->NewStringUTF("headset_model"),env->NewStringUTF(name.substr(0,255).c_str()));
                env->CallVoidMethod(values,put_string,env->NewStringUTF("reference_basis"),env->NewStringUTF(native?"native_panel":"client_reported"));
                auto uri=env->CallStaticObjectMethod(uri_type,parse,env->NewStringUTF("content://org.khronos.openxr.runtime_broker"));
                env->CallObjectMethod(resolver,call,uri,env->NewStringUTF("headset_geometry"),nullptr,values);
            }
        }
        if(env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    if(attached) context_vm->DetachCurrentThread();
    return true;
}
extern "C" void pocketxr_set_target_bitrate(int mbps) {
    if(mbps<10 || mbps>200) return;
    std::lock_guard lock(mutex);
    profile.total_bitrate_mbps=mbps;
}
extern "C" void pocketxr_clear_profile() {
    std::lock_guard lock(mutex);
    JNIEnv *env=nullptr; bool attached=false;
    if(context_vm && context_ref) {
        auto status=context_vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6);
        if(status==JNI_EDETACHED) { attached=context_vm->AttachCurrentThread(&env,nullptr)==JNI_OK; if(!attached) env=nullptr; }
        else if(status!=JNI_OK) env=nullptr;
        if(env) env->DeleteGlobalRef(context_ref);
        if(attached) context_vm->DetachCurrentThread();
    }
    context_ref=nullptr; context_vm=nullptr;
}
