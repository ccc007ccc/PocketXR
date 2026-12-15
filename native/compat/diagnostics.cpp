// SPDX-License-Identifier: GPL-3.0-or-later
#include "hle/vrapi/abi.h"
#include <android/log.h>
#include <jni.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <string>
#include <time.h>
#include <unistd.h>
#include <vector>

__attribute__((constructor)) static void pocketxr_adapter_loaded() {
    __android_log_print(ANDROID_LOG_INFO,"PocketXRCompat","VrApi adapter loaded in phone process %d",getpid());
}
namespace {
std::atomic<bool> controller_diagnostics{false};
struct References {
    JNIEnv *env; std::vector<jobject> items;
    ~References() { for(auto value:items) if(value) env->DeleteLocalRef(value); }
    template<class T> T hold(T value) { if(value) items.push_back(value); return value; }
};
}

extern "C" void pocketxr_record_controller_state(unsigned id,
        const venture::hle::vrapi::abi::InputStateHeader *header,int result) noexcept {
    if(!controller_diagnostics.load(std::memory_order_relaxed) || !header || header->type!=4 || id<1 || id>2) return;
    const auto &value=*reinterpret_cast<const venture::hle::vrapi::abi::RemoteState *>(header);
    static std::mutex mutex;
    static std::array<venture::hle::vrapi::abi::RemoteState,2> previous{};
    static std::array<int,2> results{};
    static std::array<bool,2> reported{};
    std::lock_guard lock(mutex);
    auto hand=id-1;
    if(!reported[hand] || results[hand]!=result || previous[hand].trigger!=value.trigger
            || previous[hand].grip!=value.grip || previous[hand].buttons!=value.buttons) {
        __android_log_print(ANDROID_LOG_INFO,"PocketXRInput",
            "Explicit offline controller id=%u result=%d trigger=%.3f squeeze=%.3f buttons=0x%08x",
            id,result,value.trigger,value.grip,value.buttons);
        previous[hand]=value; results[hand]=result; reported[hand]=true;
    }
}

// A foreground game may be unable to cold-start a provider or background
// service on ColorOS. Ask the no-display Activity to initialize the broker
// only when the normal Android provider lookup returned nothing.
static void prepare_broker(JNIEnv *env,jobject activity) {
    References refs{env,{}};
    auto type=refs.hold(env->FindClass("android/content/Context"));
    auto resolver_type=refs.hold(env->FindClass("android/content/ContentResolver"));
    auto client_type=refs.hold(env->FindClass("android/content/ContentProviderClient"));
    auto resolver=refs.hold(env->CallObjectMethod(activity,
        env->GetMethodID(type,"getContentResolver","()Landroid/content/ContentResolver;")));
    if(!resolver || env->ExceptionCheck()) { env->ExceptionClear(); return; }
    auto lookup=env->GetMethodID(resolver_type,"acquireContentProviderClient",
        "(Ljava/lang/String;)Landroid/content/ContentProviderClient;");
    auto close=env->GetMethodID(client_type,"close","()V");
    auto broker=refs.hold(env->NewStringUTF("org.khronos.openxr.runtime_broker"));
    auto ready=[&] {
        auto client=refs.hold(env->CallObjectMethod(resolver,lookup,broker));
        if(client && !env->ExceptionCheck()) env->CallVoidMethod(client,close);
        if(env->ExceptionCheck()) env->ExceptionClear();
        return client!=nullptr;
    };
    if(ready()) return;
    auto intent_type=refs.hold(env->FindClass("android/content/Intent"));
    auto ctor=env->GetMethodID(intent_type,"<init>","()V");
    auto component=env->GetMethodID(intent_type,"setClassName","(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;");
    auto start=env->GetMethodID(type,"startActivity","(Landroid/content/Intent;)V");
    if(!ctor || !component || !start || env->ExceptionCheck()) { env->ExceptionClear(); return; }
    auto intent=refs.hold(env->NewObject(intent_type,ctor));
    auto pkg=refs.hold(env->NewStringUTF("org.pocketxr"));
    auto entry=refs.hold(env->NewStringUTF("org.pocketxr.WakeActivity"));
    refs.hold(env->CallObjectMethod(intent,component,pkg,entry));
    if(!env->ExceptionCheck()) env->CallVoidMethod(activity,start,intent);
    if(env->ExceptionCheck()) { env->ExceptionClear(); return; }
    for(int attempt=0;attempt<20;++attempt) {
        usleep(50000);
        if(ready()) {
            __android_log_print(ANDROID_LOG_INFO,"PocketXRCompat","Runtime broker ready after cold start");
            return;
        }
    }
    __android_log_print(ANDROID_LOG_WARN,"PocketXRCompat","Runtime broker did not start");
}

extern "C" void pocketxr_vrapi_prepare_java(const venture::hle::vrapi::abi::Java *java) {
    if(!java || !java->vm || !java->activity) return;
    auto *vm=reinterpret_cast<JavaVM *>(java->vm);
    JNIEnv *env=nullptr;
    if(vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6)!=JNI_OK) return;
    References references{env,{}};
    try {
        auto activity=reinterpret_cast<jobject>(java->activity);
        auto type=references.hold(env->GetObjectClass(activity));
        if(!type) throw std::runtime_error("No activity class");
        auto get_intent=env->GetMethodID(type,"getIntent","()Landroid/content/Intent;");
        if(!get_intent) { env->ExceptionClear(); return; }
        auto intent=references.hold(env->CallObjectMethod(activity,get_intent));
        if(!intent || env->ExceptionCheck()) throw std::runtime_error("Cannot get activity intent");
        auto intent_type=references.hold(env->GetObjectClass(intent));
        if(!intent_type) throw std::runtime_error("Cannot read diagnostic intent");
        auto boolean=env->GetMethodID(intent_type,"getBooleanExtra","(Ljava/lang/String;Z)Z");
        if(!boolean) throw std::runtime_error("Cannot read diagnostic options");
        auto name=references.hold(env->NewStringUTF("pocketxr_diagnostics"));
        bool enabled=env->CallBooleanMethod(intent,boolean,name,JNI_FALSE);
        if(env->ExceptionCheck()) throw std::runtime_error("Cannot read diagnostic option");
        if(!enabled) { prepare_broker(env,activity); return; }
        // A fixed offline headset exists only when this explicit phone test
        // option is supplied. Ordinary game launches require a real Quest.
        name=references.hold(env->NewStringUTF("pocketxr_offline_test"));
        bool offline=env->CallBooleanMethod(intent,boolean,name,JNI_FALSE);
        if(env->ExceptionCheck()) throw std::runtime_error("Cannot read offline option");
        auto string=env->GetMethodID(intent_type,"getStringExtra","(Ljava/lang/String;)Ljava/lang/String;");
        if(!string) throw std::runtime_error("Cannot read diagnostic run name");
        name=references.hold(env->NewStringUTF("pocketxr_run"));
        auto run_name=references.hold(static_cast<jstring>(env->CallObjectMethod(intent,string,name)));
        if(env->ExceptionCheck()) throw std::runtime_error("Cannot read diagnostic run name");
        auto text=[&](jstring value) {
            if(!value || env->ExceptionCheck()) throw std::runtime_error("Cannot read diagnostic path");
            const char *chars=env->GetStringUTFChars(value,nullptr);
            if(!chars) throw std::runtime_error("Cannot decode diagnostic path");
            std::string result=chars; env->ReleaseStringUTFChars(value,chars); return result;
        };
        timespec now{}; clock_gettime(CLOCK_MONOTONIC,&now);
        std::string run=run_name?text(run_name):"game-"+std::to_string(now.tv_sec)+"-"+std::to_string(now.tv_nsec);
        if(run.empty() || run.size()>80 || run.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=std::string::npos)
            throw std::runtime_error("Invalid diagnostic run name");
        auto get_files=env->GetMethodID(type,"getFilesDir","()Ljava/io/File;");
        if(!get_files) throw std::runtime_error("Cannot get diagnostic directory");
        auto files=references.hold(env->CallObjectMethod(activity,get_files));
        if(!files || env->ExceptionCheck()) throw std::runtime_error("Cannot get diagnostic directory");
        auto file_type=references.hold(env->GetObjectClass(files));
        if(!file_type) throw std::runtime_error("Cannot read diagnostic file");
        auto get_path=env->GetMethodID(file_type,"getAbsolutePath","()Ljava/lang/String;");
        if(!get_path) throw std::runtime_error("Cannot get diagnostic path");
        auto path=references.hold(static_cast<jstring>(env->CallObjectMethod(files,get_path)));
        auto directory=text(path)+"/pocketxr-runs/"+run;
        name=references.hold(env->NewStringUTF("pocketxr_profile"));
        bool profile=env->CallBooleanMethod(intent,boolean,name,JNI_FALSE);
        if(env->ExceptionCheck()) throw std::runtime_error("Cannot read frame timing option");
        if(profile) setenv("POCKETXR_FRAME_TIMING_DIR",directory.c_str(),1);
        else unsetenv("POCKETXR_FRAME_TIMING_DIR");
        name=references.hold(env->NewStringUTF("pocketxr_input_test"));
        bool input_test=env->CallBooleanMethod(intent,boolean,name,JNI_FALSE);
        if(env->ExceptionCheck()) throw std::runtime_error("Cannot read controller test option");
        controller_diagnostics=offline && input_test;
        if(offline && input_test) setenv("POCKETXR_INPUT_TEST","1",1);
        else unsetenv("POCKETXR_INPUT_TEST");
        name=references.hold(env->NewStringUTF("pocketxr_audio_test"));
        bool audio_test=env->CallBooleanMethod(intent,boolean,name,JNI_FALSE);
        if(env->ExceptionCheck()) throw std::runtime_error("Cannot read audio test option");
        if(offline && audio_test) setenv("POCKETXR_AUDIO_TEST","1",1);
        else unsetenv("POCKETXR_AUDIO_TEST");
        if(offline) setenv("POCKETXR_OFFLINE_TEST","1",1); else unsetenv("POCKETXR_OFFLINE_TEST");
        setenv("POCKETXR_CODEC_OUTPUT_DIR",directory.c_str(),1);
        __android_log_print(ANDROID_LOG_INFO,"PocketXRCompat","Explicit %s diagnostic; capture %s",offline?"offline":"remote",directory.c_str());
    } catch(const std::exception &error) {
        if(env->ExceptionCheck()) env->ExceptionClear();
        __android_log_print(ANDROID_LOG_ERROR,"PocketXRCompat","Diagnostic setup: %s",error.what());
    }
}
