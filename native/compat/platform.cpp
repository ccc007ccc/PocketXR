// SPDX-License-Identifier: GPL-3.0-or-later
// Native Platform SDK entry points for an ordinary Android phone. The SDK's
// message/handle ABI is Venture's; account services require an actual provider.
#include <android/log.h>
#include <jni.h>
#include <unistd.h>
#include <atomic>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <vector>
#include "common/json.h"
#include "android_game/platform/microphone.h"
#include "cpu/native_entry.h"
#include "hle/ovrplatform/hle.h"

namespace venture {
std::uint32_t current_process_id() { return static_cast<std::uint32_t>(getpid()); }
}

namespace {
using namespace venture;
using namespace venture::ovrplatform;
const char *const names[] = {
#include "export_names.inc"
};
JavaVM *java_vm=nullptr;
jobject application=nullptr;

struct JavaCall {
    JNIEnv *env=nullptr;
    bool attached=false, frame=false;
    JavaCall() {
        if (!java_vm || !application) return;
        if (java_vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6)!=JNI_OK) {
            if (java_vm->AttachCurrentThread(&env,nullptr)!=JNI_OK) { env=nullptr; return; }
            attached=true;
        }
        frame=env->PushLocalFrame(64)==JNI_OK;
    }
    ~JavaCall() {
        if (env && env->ExceptionCheck()) env->ExceptionClear();
        if (frame) env->PopLocalFrame(nullptr);
        if (attached) java_vm->DetachCurrentThread();
    }
};

Json broker(const Json &request) {
    JavaCall call;
    auto *env=call.env;
    if (!env || !call.frame) return Json{{"error",static_cast<int>(ErrorCode::unavailable)}};
    auto unavailable=[] { return Json{{"error",static_cast<int>(ErrorCode::unavailable)}}; };
    auto type=env->GetObjectClass(application);
    auto resolver_method=type?env->GetMethodID(type,"getContentResolver","()Landroid/content/ContentResolver;"):nullptr;
    if (!resolver_method) return unavailable();
    auto resolver=env->CallObjectMethod(application,resolver_method);
    auto bundle_type=env->FindClass("android/os/Bundle");
    auto uri_type=env->FindClass("android/net/Uri");
    auto resolver_type=resolver?env->GetObjectClass(resolver):nullptr;
    if (!resolver || !bundle_type || !uri_type || !resolver_type || env->ExceptionCheck()) return unavailable();
    auto constructor=env->GetMethodID(bundle_type,"<init>","()V");
    auto put=env->GetMethodID(bundle_type,"putString","(Ljava/lang/String;Ljava/lang/String;)V");
    auto get=env->GetMethodID(bundle_type,"getString","(Ljava/lang/String;)Ljava/lang/String;");
    auto parse=env->GetStaticMethodID(uri_type,"parse","(Ljava/lang/String;)Landroid/net/Uri;");
    auto invoke=env->GetMethodID(resolver_type,"call",
        "(Landroid/net/Uri;Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;");
    if (!constructor || !put || !get || !parse || !invoke || env->ExceptionCheck()) return unavailable();
    auto extras=env->NewObject(bundle_type,constructor);
    // JNI's NewStringUTF takes modified UTF-8. ASCII JSON escapes preserve
    // arbitrary Unicode in presence strings without depending on that encoding.
    auto serialized=request.dump(-1,' ',true);
    env->CallVoidMethod(extras,put,env->NewStringUTF("request"),env->NewStringUTF(serialized.c_str()));
    auto uri=env->CallStaticObjectMethod(uri_type,parse,env->NewStringUTF("content://org.pocketxr.platform"));
    auto reply=env->CallObjectMethod(resolver,invoke,uri,env->NewStringUTF("sdk"),nullptr,extras);
    if (!reply || env->ExceptionCheck()) return unavailable();
    auto value=static_cast<jstring>(env->CallObjectMethod(reply,get,env->NewStringUTF("reply")));
    if (!value || env->ExceptionCheck()) return unavailable();
    auto string_type=env->FindClass("java/lang/String");
    auto bytes_method=string_type?env->GetMethodID(string_type,"getBytes","(Ljava/lang/String;)[B"):nullptr;
    if (!bytes_method) return unavailable();
    auto bytes=static_cast<jbyteArray>(env->CallObjectMethod(value,bytes_method,env->NewStringUTF("UTF-8")));
    if (!bytes || env->ExceptionCheck()) return unavailable();
    auto size=env->GetArrayLength(bytes);
    if (size<0 || size>256*1024) return unavailable();
    std::string text(static_cast<std::size_t>(size),'\0');
    env->GetByteArrayRegion(bytes,0,size,reinterpret_cast<jbyte *>(text.data()));
    if (env->ExceptionCheck()) return unavailable();
    auto result=parse_json(text);
    static std::atomic_flag reported=ATOMIC_FLAG_INIT;
    if (!reported.test_and_set())
        __android_log_print(ANDROID_LOG_INFO,"PocketXRPlatform","Phone account broker reachable");
    return result;
}

class PhoneProvider final : public Provider {
    std::mutex mutex;
    std::string app_id;
    static Error response_error(const Json &reply) {
        const auto &value=field(reply,"error");
        if (!value.is_number_integer()) return failure(ErrorCode::invalid_response);
        auto code=value.get<int>();
        if (code!=0 && (code<-20009 || code>-20000)) return failure(ErrorCode::invalid_response);
        auto result=failure(static_cast<ErrorCode>(code));
        const auto &sdk_code=field(reply,"sdk_error");
        if (sdk_code.is_number_integer() && sdk_code.get<int>()>0) result.service_code=sdk_code.get<int>();
        return result;
    }
    Json call(const char *operation,const Json &extra=Json::object()) {
        std::string id;
        { std::lock_guard lock(mutex); id=app_id; }
        auto query=extra; query["app_id"]=id; query["operation"]=operation;
        try { return broker(query); }
        catch (...) { return Json{{"error",static_cast<int>(ErrorCode::unavailable)}}; }
    }
    Result query(const char *operation,std::stop_token stop,const Json &extra=Json::object()) {
        if (stop.stop_requested()) return {failure(ErrorCode::cancelled)};
        auto reply=call(operation,extra);
        if (stop.stop_requested()) return {failure(ErrorCode::cancelled)};
        Result result{response_error(reply)};
        if (!result.error) {
            const auto &user=field(reply,"user");
            result.user={number(user,"id"),str(user,"alias"),str(user,"display_name")};
            result.text=str(reply,"text");
        }
        return result;
    }
public:
    void declare_app_id(std::string_view id) override { std::lock_guard lock(mutex); app_id=id; }
    Error prepare() override { return response_error(call("prepare")); }
    Result entitlement(std::stop_token stop) override { return query("entitlement",stop); }
    Result logged_in_user(std::stop_token stop) override { return query("logged_in_user",stop); }
    Result access_token(std::stop_token stop) override { return query("access_token",stop); }
    Result user_proof(std::stop_token stop) override { return query("user_proof",stop); }
    Result heartbeat(std::string_view presence,std::stop_token stop) override {
        return query("heartbeat",stop,Json{{"presence",presence}});
    }
};

void missing(hle::CallContext &call) {
    call.return_x(0);
    static std::mutex mutex;
    static std::set<hle::FunctionId> reported;
    std::lock_guard lock(mutex);
    if (reported.insert(call.info().id).second)
        __android_log_print(ANDROID_LOG_WARN,"PocketXRPlatform","Unavailable SDK entry point %s",call.info().name.c_str());
}

struct Platform {
    Session session{AppIdentity{},std::make_shared<PhoneProvider>(),Memory{
        [](std::size_t size) { return reinterpret_cast<Handle>(std::calloc(1,size)); },
        [](Handle address) { std::free(reinterpret_cast<void *>(address)); }}};
    std::vector<hle::FunctionInfo> functions;
    Platform() {
        std::map<std::string_view,hle::Handler> handlers;
        for (const auto &entry : exports()) handlers.emplace(entry.name,entry.handler);
        for (const auto &entry : native_microphone_exports()) handlers.insert_or_assign(entry.name,entry.handler);
        functions.resize(std::size(names));
        unsigned implemented=0;
        for (std::size_t id=1;id<std::size(names);++id) {
            auto &info=functions[id];
            auto entry=handlers.find(names[id]);
            info.handler=entry==handlers.end()?missing:entry->second;
            implemented+=entry!=handlers.end();
            info.user=&session; info.library="libovrplatformloader.so";
            info.name=names[id]; info.id=static_cast<hle::FunctionId>(id);
        }
        __android_log_print(ANDROID_LOG_INFO,"PocketXRPlatform",
            "Phone SDK: %u/%zu entry points; account services use the phone broker",implemented,std::size(names)-1);
    }
};
Platform &platform() { static Platform instance; return instance; }

std::uint32_t dispatch(NativeContext &context) noexcept {
    const auto id=context.x[16];
    if (!id || id>=std::size(names)) { context.x[0]=0; return VENTURE_NATIVE_EXIT_NONE; }
    try {
        auto &state=platform();
        NativeContextCpu cpu(context);
        hle::CallContext call(cpu,state.functions[id],hle::Registers(context.x));
        state.functions[id].handler(call);
        // Log API names only. Payloads, identifiers and credentials never
        // enter this diagnostic; polling does not produce an unbounded log.
        const std::string_view name=names[id];
        if (name.find("Init")!=name.npos || name=="ovr_Entitlement_GetIsViewerEntitled")
            __android_log_print(ANDROID_LOG_INFO,"PocketXRPlatform","SDK %s completed",names[id]);
    } catch (...) {
        __android_log_print(ANDROID_LOG_ERROR,"PocketXRPlatform","SDK %s failed",names[id]);
        context.x[0]=0;
    }
    return VENTURE_NATIVE_EXIT_NONE;
}
__attribute__((constructor)) void install() { set_native_dispatcher(dispatch); }
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm,void *) {
    JNIEnv *env=nullptr;
    if (vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6)!=JNI_OK) return JNI_ERR;
    java_vm=vm;
    auto unity=env->FindClass("com/unity3d/player/UnityPlayer");
    auto activity_field=unity?env->GetStaticFieldID(unity,"currentActivity","Landroid/app/Activity;"):nullptr;
    jobject context=activity_field?env->GetStaticObjectField(unity,activity_field):nullptr;
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (context) {
        auto type=env->GetObjectClass(context);
        auto method=type?env->GetMethodID(type,"getApplicationContext","()Landroid/content/Context;"):nullptr;
        auto app=method?env->CallObjectMethod(context,method):nullptr;
        if (app) application=env->NewGlobalRef(app);
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (app) env->DeleteLocalRef(app);
        if (type) env->DeleteLocalRef(type);
        env->DeleteLocalRef(context);
    }
    if (unity) env->DeleteLocalRef(unity);
    return JNI_VERSION_1_6;
}
