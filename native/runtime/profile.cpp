// SPDX-License-Identifier: GPL-3.0-or-later
#include "profile.h"
#include "resolution.h"
#include "foveation.h"
#include "game_foveation.h"
#include "runtime_bridge.h"
#include "xrt/xrt_instance.h"
#include <jni.h>
#include <android/log.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <atomic>
#include <string>
#include <cctype>
#include <arpa/inet.h>
#include <iomanip>
#include <array>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

namespace {
std::mutex mutex;
constexpr pocketxr_stream_profile defaults{1548,1656,72,30,75,2064,2208,4,0,{},"Quest 3",2,1,100,0,1,1,0,0,1548,1656,100,0,0,0,0,100,0};
pocketxr_stream_profile profile=defaults;
pocketxr::VideoSettings requested=pocketxr::video_settings(defaults);
std::atomic<int> refresh{defaults.refresh_hz};
JavaVM *context_vm=nullptr;
jobject context_ref=nullptr;
std::string package_name;
bool use_surface_producer=false;
bool display_created=false;
bool resolve(pocketxr_stream_profile &p,bool keep_render=false,pocketxr::EyeSize source={}) {
    if(!keep_render) {
        if(!pocketxr::video_scale(p.reference_width,p.reference_height,p.render_scale_percent,p.refresh_hz)) return false;
        p.render_width=pocketxr::eye_pixels(p.reference_width,p.render_scale_percent);
        p.render_height=pocketxr::eye_pixels(p.reference_height,p.render_scale_percent);
    }
    if(!source.width || !source.height) source={p.render_width,p.render_height};
    auto size=pocketxr::stream_size(p.reference_width,p.reference_height,p.render_scale_percent,
                                   p.stream_limit_percent,p.refresh_hz,source);
    if(size.width<640 || size.height<640) return false;
    p.eye_width=size.width;
    p.eye_height=size.height;
    in_addr address{};
    if(p.backend<0 || p.backend>4 || (p.headset_address[0] &&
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
extern "C" pocketxr_stream_profile pocketxr_display_profile() {
    // Subsequent handshakes can change the panel but not an existing XR display.
    std::lock_guard lock(mutex);
    display_created=true;
    return profile;
}
extern "C" bool pocketxr_use_surface_producer() {
    std::lock_guard lock(mutex);
    return use_surface_producer;
}
extern "C" bool pocketxr_use_cached_display() {
    // Scene and the dedicated VrApi adapter retry xrGetSystem until the
    // headset supplies live geometry. Standalone Quest apps may ask only once.
    std::lock_guard lock(mutex);
    return !package_name.empty() && package_name!="org.pocketxr.scene" && package_name!="com.vrchat.oculus.quest";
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
                    auto install_driver=[&]() {
                        try {
                        auto get_parcelable=env->GetMethodID(bundle_type,"getParcelable","(Ljava/lang/String;)Landroid/os/Parcelable;");
                        auto pfd_type=env->FindClass("android/os/ParcelFileDescriptor");
                        auto detach_fd=pfd_type?env->GetMethodID(pfd_type,"detachFd","()I"):nullptr;
                        auto parcel=get_parcelable?env->CallObjectMethod(reply,get_parcelable,env->NewStringUTF("vulkan_driver_fd")):nullptr;
                        if(!parcel || !detach_fd || env->ExceptionCheck()) { if(env->ExceptionCheck()) env->ExceptionClear(); return; }
                        auto get_string=env->GetMethodID(bundle_type,"getString","(Ljava/lang/String;)Ljava/lang/String;");
                        auto version=static_cast<jstring>(env->CallObjectMethod(reply,get_string,env->NewStringUTF("vulkan_driver_api")));
                        std::string api="1.3.0";
                        if(version && !env->ExceptionCheck()) {
                            if(const char *chars=env->GetStringUTFChars(version,nullptr)) {
                                api=chars;
                                env->ReleaseStringUTFChars(version,chars);
                            }
                        }
                        auto files_method=env->GetMethodID(type,"getFilesDir","()Ljava/io/File;");
                        auto file=files_method?env->CallObjectMethod(context,files_method):nullptr;
                        auto file_type=file?env->GetObjectClass(file):nullptr;
                        auto path_method=file_type?env->GetMethodID(file_type,"getAbsolutePath","()Ljava/lang/String;"):nullptr;
                        auto path=path_method?static_cast<jstring>(env->CallObjectMethod(file,path_method)):nullptr;
                        if(!path || env->ExceptionCheck()) { if(env->ExceptionCheck()) env->ExceptionClear(); return; }
                        const char *chars=env->GetStringUTFChars(path,nullptr);
                        if(!chars) return;
                        std::string directory=std::string(chars)+"/pocketxr-vulkan";
                        env->ReleaseStringUTFChars(path,chars);
                        std::filesystem::create_directories(directory);
                        const std::string library=directory+"/libvulkan_freedreno.so";
                        const std::string icd=directory+"/icd.json";
                        const int input=env->CallIntMethod(parcel,detach_fd);
                        if(input<0 || env->ExceptionCheck()) { if(env->ExceptionCheck()) env->ExceptionClear(); return; }
                        const int output=open(library.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0700);
                        if(input<0 || output<0) { if(input>=0) close(input); if(output>=0) close(output); return; }
                        std::array<unsigned char,65536> buffer{};
                        size_t total=0;
                        bool ok=true;
                        while(true) {
                            const ssize_t count=read(input,buffer.data(),buffer.size());
                            if(count==0) break;
                            if(count<0 || total+size_t(count)>32u*1024u*1024u || write(output,buffer.data(),size_t(count))!=count) { ok=false; break; }
                            total+=size_t(count);
                        }
                        close(input); fsync(output); close(output);
                        std::ifstream verify(library,std::ios::binary);
                        std::array<unsigned char,20> header{};
                        if(!verify.read(reinterpret_cast<char *>(header.data()),header.size()) ||
                           header[0]!=0x7f || header[1]!='E' || header[2]!='L' || header[3]!='F' || header[4]!=2 ||
                           header[18]!=0xb7 || header[19]!=0) ok=false;
                        if(!ok) { std::error_code ignored; std::filesystem::remove(library,ignored); return; }
                        std::ofstream descriptor(icd,std::ios::trunc);
                        descriptor<<"{\"file_format_version\":\"1.0.0\",\"ICD\":{\"library_path\":\""<<library<<"\",\"api_version\":\""<<api<<"\"}}\n";
                        descriptor.close();
                        if(!descriptor) return;
                        setenv("VK_ICD_FILENAMES",icd.c_str(),1);
                        setenv("VK_DRIVER_FILES",icd.c_str(),1);
                        __android_log_print(ANDROID_LOG_INFO,"PocketXRProfile","Imported Vulkan ICD staged for the loader");
                        } catch (const std::exception &error) {
                            __android_log_print(ANDROID_LOG_WARN,"PocketXRProfile","Imported Vulkan driver unavailable: %s",error.what());
                        }
                    };
                    install_driver();
                    auto read=[&](const char *key,int fallback) {
                        return env->CallIntMethod(reply,get_int,env->NewStringUTF(key),fallback);
                    };
                    producer=read("surface_producer",0)==1;
                    int scale=read("render_scale_percent",75),w=read("reference_width",2064),h=read("reference_height",2208);
                    pocketxr_stream_profile p{0,0,read("refresh_hz",72),
                                             read("total_bitrate_mbps",30),scale,w,h,read("backend_id",4),read("video_codec",0),{},"Quest 3",
                                             read("video_queue",2),read("keyframe_seconds",1),read("haptic_percent",100),
                                             read("stick_deadzone",0),read("game_audio",1),read("headset_mic",1),read("transport_tcp",0),
                                             read("phone_preview",0),0,0,read("stream_limit_percent",100),
                                             read("wivrn_decoders",0),read("encoder_backend",0),
                                             read("game_foveation",0),0,100,std::clamp(read("grip_offset_mm",0),-100,100)};
                    if(read("auto_bitrate",0)==1) {
                        p.auto_bitrate_cap=std::clamp(read("bitrate_cap_mbps",200),10,200);
                        p.auto_bitrate_goal=std::clamp(read("bitrate_goal_mbps",100),10,p.auto_bitrate_cap);
                        p.total_bitrate_mbps=p.auto_bitrate_goal;
                    }
                    if(!pocketxr::valid_foveation(p.game_foveation)) p.game_foveation=0;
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
    { std::lock_guard lock(mutex); profile=selected; display_created=false; requested=pocketxr::video_settings(selected); refresh=selected.refresh_hz; package_name=package; use_surface_producer=producer; }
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
              <<",\"stream_limit_percent\":"<<selected.stream_limit_percent
              <<",\"game_foveation\":"<<selected.game_foveation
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
    candidate.wivrn_decoders=wivrn_decoders;
    candidate.reference_width=width; candidate.reference_height=height;
    std::snprintf(candidate.headset_model,sizeof(candidate.headset_model),"%s",name.c_str());
    if(!resolve(candidate,display_created)) return false;
    if(preview) { *preview=candidate; return true; }
    profile=candidate;
    auto directory=pocketxr_capture_directory();
    if(!directory.empty()) {
        std::ofstream output(directory+"/stream-profile.json");
        output<<"{\"package\":\""<<package_name<<"\",\"headset_model\":\""<<id<<"\",\"basis\":\""
              <<(native?"native_panel":"client_reported")<<"\",\"reference_width\":"<<width<<",\"reference_height\":"<<height
              <<",\"render_scale_percent\":"<<profile.render_scale_percent<<",\"eye_width\":"<<profile.eye_width
              <<",\"stream_limit_percent\":"<<profile.stream_limit_percent
              <<",\"game_foveation\":"<<profile.game_foveation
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
extern "C" int pocketxr_refresh_hz() { return refresh.load(std::memory_order_relaxed); }
namespace pocketxr {
void update_live(const pocketxr_stream_profile &p) {
    std::lock_guard lock(mutex);
    if(p.total_bitrate_mbps>=10 && p.total_bitrate_mbps<=200) profile.total_bitrate_mbps=p.total_bitrate_mbps;
    if(p.phone_preview>=0 && p.phone_preview<=2) profile.phone_preview=p.phone_preview;
    if(valid_foveation(p.game_foveation)) profile.game_foveation=p.game_foveation;
    profile.auto_bitrate_cap=p.auto_bitrate_cap;
    profile.auto_bitrate_goal=p.auto_bitrate_goal;
    if(p.video_queue>=1 && p.video_queue<=4) profile.video_queue=p.video_queue;
    if(p.haptic_percent>=0 && p.haptic_percent<=100) profile.haptic_percent=p.haptic_percent;
    if(p.stick_deadzone>=0 && p.stick_deadzone<=30) profile.stick_deadzone=p.stick_deadzone;
    if(p.grip_offset_mm>=-100 && p.grip_offset_mm<=100) profile.grip_offset_mm=p.grip_offset_mm;
    if(p.game_audio==0 || p.game_audio==1) profile.game_audio=p.game_audio;
    if(p.headset_mic==0 || p.headset_mic==1) profile.headset_mic=p.headset_mic;
    requested=video_settings(p);
}
VideoSettings requested_video() { std::lock_guard lock(mutex); return requested; }
bool resolve_video(pocketxr_stream_profile &p,const VideoSettings &s,EyeSize source) {
    if(s.codec!=0 && s.codec!=1 && s.codec!=2 && s.codec!=4) return false;
    p.stream_limit_percent=s.limit; p.refresh_hz=s.hz; p.video_codec=s.codec;
    p.encoder_backend=s.encoder; p.keyframe_seconds=s.interval;
    return resolve(p,true,source);
}
void commit_video(const pocketxr_stream_profile &p) {
    std::lock_guard lock(mutex);
    profile.stream_limit_percent=p.stream_limit_percent;
    profile.eye_width=p.eye_width; profile.eye_height=p.eye_height;
    profile.video_codec=p.video_codec; profile.refresh_hz=p.refresh_hz; refresh=p.refresh_hz;
    profile.encoder_backend=p.encoder_backend; profile.keyframe_seconds=p.keyframe_seconds;
}
}
extern "C" void pocketxr_clear_profile() {
    pocketxr_reset_foveation();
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
