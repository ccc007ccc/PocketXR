// SPDX-License-Identifier: GPL-3.0-or-later
// Native Platform SDK entry points for an ordinary Android phone. The SDK's
// message/handle ABI is Venture's; account services require an actual provider.
#include <android/log.h>
#include <jni.h>
#include <unistd.h>
#include <atomic>
#include <cstdlib>
#include <filesystem>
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
#include "hle/ovrplatform/emulated.h"
#include "hle/ovrplatform/progression.h"
#include "hle/ovrplatform/session.h"
#include "java/natives/horizon_bridge.h"
#include "../platform/asset_catalog.h"

extern "C" void pocketxr_prepare_java(JavaVM *, jobject);

namespace venture {
std::uint32_t current_process_id() { return static_cast<std::uint32_t>(getpid()); }
}

namespace {
using namespace venture;
using namespace venture::ovrplatform;
const char *const names[] = {
#include "export_names.inc"
};
// NativeActivity apps often dlopen the SDK directly, without JNI_OnLoad.
// Retain only the application context, never an Activity or thread-local JNIEnv.
std::mutex context_mutex;
JavaVM *java_vm=nullptr;
jobject application=nullptr;
std::string game_locale;
Session *local_session=nullptr;
bool local_storage_registered=false;
bool local_handlers_registered=false;

void register_local_storage();
void register_local_handlers();

jobject object_method(JNIEnv *env,jobject owner,const char *name,const char *signature) {
    if(!owner || env->ExceptionCheck()) return nullptr;
    auto type=env->GetObjectClass(owner);
    auto method=type?env->GetMethodID(type,name,signature):nullptr;
    return method ? env->CallObjectMethod(owner,method) : nullptr;
}

// Snapshot the game's own language preferences before entering the SDK.
std::string read_locale(JNIEnv *env,jobject app) {
    std::string result;
    if(env->PushLocalFrame(16)!=JNI_OK) return result;
    auto resources=object_method(env,app,"getResources","()Landroid/content/res/Resources;");
    auto config=object_method(env,resources,"getConfiguration","()Landroid/content/res/Configuration;");
    auto locales=object_method(env,config,"getLocales","()Landroid/os/LocaleList;");
    auto tags=static_cast<jstring>(object_method(env,locales,"toLanguageTags","()Ljava/lang/String;"));
    if(tags && !env->ExceptionCheck()) {
        if(auto chars=env->GetStringUTFChars(tags,nullptr)) {
            result=chars;
            env->ReleaseStringUTFChars(tags,chars);
            result=result.substr(0,result.find(','));
        }
    }
    if(env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
    return result;
}

void remember_application(JNIEnv *env,jobject owner) {
    if(!env || !owner || env->ExceptionCheck()) return;
    JavaVM *vm=nullptr;
    if(env->GetJavaVM(&vm)!=JNI_OK) return;
    auto type=env->FindClass("android/content/Context");
    auto method=type && env->IsInstanceOf(owner,type) ? env->GetMethodID(type,"getApplicationContext",
        "()Landroid/content/Context;") : nullptr;
    auto app=method ? env->CallObjectMethod(owner,method) : nullptr;
    if(app && !env->ExceptionCheck()) {
        auto locale=read_locale(env,app);
        {
            std::lock_guard lock(context_mutex);
            if(!application && !env->ExceptionCheck()) {
                application=env->NewGlobalRef(app);
                java_vm=vm;
                game_locale=std::move(locale);
            }
        }
        register_local_handlers();
        register_local_storage();
    }
    if(env->ExceptionCheck()) env->ExceptionClear();
    if(app) {
        pocketxr_prepare_java(vm,app);
        env->DeleteLocalRef(app);
    }
    if(type) env->DeleteLocalRef(type);
}

struct JavaCall {
    JNIEnv *env=nullptr;
    bool attached=false, frame=false;
    JavaCall() {
        std::lock_guard lock(context_mutex);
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

// JNI modified UTF-8 is unsuitable for supplementary characters in version
// names, aliases and other SDK strings. Ask Android for ordinary UTF-8.
std::string utf8(JNIEnv *env,jstring value) {
    auto type=env->FindClass("java/lang/String");
    auto get=type?env->GetMethodID(type,"getBytes","(Ljava/lang/String;)[B"):nullptr;
    if (!get) throw std::runtime_error("String conversion unavailable");
    auto bytes=static_cast<jbyteArray>(env->CallObjectMethod(value,get,env->NewStringUTF("UTF-8")));
    if (!bytes || env->ExceptionCheck()) throw std::runtime_error("Invalid SDK string");
    auto size=env->GetArrayLength(bytes);
    if (size<0 || size>256*1024) throw std::runtime_error("Invalid SDK string size");
    std::string text(static_cast<std::size_t>(size),'\0');
    env->GetByteArrayRegion(bytes,0,size,reinterpret_cast<jbyte *>(text.data()));
    if (env->ExceptionCheck()) throw std::runtime_error("Cannot read SDK string");
    return text;
}

// Run only on initialized Session workers. Read the calling game's Context,
// never the controller's package or a path supplied in an SDK request.
Result local_version(Provider &,const RequestArgs &,std::stop_token) {
    JavaCall call;
    auto *env=call.env;
    const Result unavailable{failure(ErrorCode::unavailable)};
    if (!call.frame) return unavailable;
    auto context=env->GetObjectClass(application);
    auto getName=context?env->GetMethodID(context,"getPackageName","()Ljava/lang/String;"):nullptr;
    if (!getName) return unavailable;
    auto name=env->CallObjectMethod(application,getName);
    if (!name || env->ExceptionCheck()) return unavailable;
    auto getManager=env->GetMethodID(context,"getPackageManager","()Landroid/content/pm/PackageManager;");
    if (!getManager) return unavailable;
    auto manager=env->CallObjectMethod(application,getManager);
    if (!manager || env->ExceptionCheck()) return unavailable;
    auto managerType=env->GetObjectClass(manager);
    auto getInfo=managerType?env->GetMethodID(managerType,"getPackageInfo",
        "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;"):nullptr;
    if (!getInfo) return unavailable;
    auto info=env->CallObjectMethod(manager,getInfo,name,0);
    if (!info || env->ExceptionCheck()) return unavailable;
    auto type=env->GetObjectClass(info);
    auto getCode=type?env->GetMethodID(type,"getLongVersionCode","()J"):nullptr;
    if (!getCode) return unavailable;
    auto code=env->CallLongMethod(info,getCode);
    if (env->ExceptionCheck()) return unavailable;
    auto field=env->GetFieldID(type,"versionName","Ljava/lang/String;");
    if (!field) return unavailable;
    auto version=static_cast<jstring>(env->GetObjectField(info,field));
    if (env->ExceptionCheck()) return unavailable;
    // The current installation does not tell us the latest store version.
    return {{},{},{},{"ApplicationVersion",{{"CurrentCode",std::int64_t(code)},
        {"CurrentName",version?utf8(env,version):std::string{}}}}};
}

std::filesystem::path game_directory(bool obb) {
    JavaCall call;
    auto *env=call.env;
    if (!call.frame) return {};
    jobject dir=nullptr;
    if(obb) dir=object_method(env,application,"getObbDir","()Ljava/io/File;");
    else {
        auto type=env->GetObjectClass(application);
        auto external=type?env->GetMethodID(type,"getExternalFilesDir","(Ljava/lang/String;)Ljava/io/File;"):nullptr;
        if(external) dir=env->CallObjectMethod(application,external,nullptr);
    }
    auto path=static_cast<jstring>(object_method(env,dir,"getAbsolutePath","()Ljava/lang/String;"));
    if (!path || env->ExceptionCheck()) return {};
    return utf8(env,path);
}

Result local_directory(Provider &,const RequestArgs &,std::stop_token) {
    const Result unavailable{failure(ErrorCode::unavailable)};
    const auto root=game_directory(false);
    if (!root.is_absolute()) return unavailable;
    const auto cloud=root/"cloud"/"data";
    std::error_code error;
    std::filesystem::create_directories(cloud,error);
    if (error || !std::filesystem::is_directory(cloud,error)) return unavailable;
    return {{},{},{},{"String",{{"Value",cloud.string()}}}};
}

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
    if(serialized.size()>32768) return Json{{"error",static_cast<int>(ErrorCode::invalid_argument)}};
    env->CallVoidMethod(extras,put,env->NewStringUTF("request"),env->NewStringUTF(serialized.c_str()));
    auto uri=env->CallStaticObjectMethod(uri_type,parse,env->NewStringUTF("content://org.pocketxr.platform"));
    auto reply=env->CallObjectMethod(resolver,invoke,uri,env->NewStringUTF("sdk"),nullptr,extras);
    if (!reply || env->ExceptionCheck()) return unavailable();
    auto value=static_cast<jstring>(env->CallObjectMethod(reply,get,env->NewStringUTF("reply")));
    if (!value || env->ExceptionCheck()) return unavailable();
    auto result=parse_json(utf8(env,value));
    static std::atomic_flag reported=ATOMIC_FLAG_INIT;
    if (!reported.test_and_set())
        __android_log_print(ANDROID_LOG_INFO,"PocketXRPlatform","Phone account broker reachable");
    return result;
}

class PhoneProvider final : public Provider {
    std::mutex mutex;
    std::string app_id;
    std::shared_ptr<const pocketxr::assets::Catalog> cached_assets;
    Json call(const char *operation,const Json &extra=Json::object()) {
        std::string id;
        { std::lock_guard lock(mutex); id=app_id; }
        auto query=extra; query["app_id"]=id; query["operation"]=operation;
        try { return broker(query); }
        catch (...) { return Json{{"error",static_cast<int>(ErrorCode::unavailable)}}; }
    }
    Result asset_request(std::string_view name,const RequestArgs &args,std::stop_token stop) {
        std::shared_ptr<const pocketxr::assets::Catalog> cached;
        { std::lock_guard lock(mutex); cached=cached_assets; }
        auto reply=call("assets",{{"offset",0},{"known",cached?cached->revision:""}});
        if(stop.stop_requested()) return {failure(ErrorCode::cancelled)};
        if(auto error=pocketxr::rpc::decode_error(reply)) return {error};
        if(reply.value("unchanged",false)) {
            if(!cached || reply.at("revision")!=cached->revision) return {failure(ErrorCode::invalid_response)};
        } else {
            auto fresh=std::make_shared<pocketxr::assets::Catalog>();
            while(fresh->append(reply)) {
                reply=call("assets",{{"offset",fresh->files.size()}});
                if(stop.stop_requested()) return {failure(ErrorCode::cancelled)};
                if(auto error=pocketxr::rpc::decode_error(reply)) return {error};
            }
            std::lock_guard lock(mutex);
            cached=cached_assets=std::move(fresh);
        }
        return pocketxr::assets::read(cached->files,game_directory(true),name,args,host_locale());
    }
    Result query(const char *operation,std::stop_token stop,const Json &extra=Json::object()) {
        if (stop.stop_requested()) return {failure(ErrorCode::cancelled)};
        auto reply=call(operation,extra);
        if (stop.stop_requested()) return {failure(ErrorCode::cancelled)};
        Result result{pocketxr::rpc::decode_error(reply)};
        if (!result.error) {
            const auto &user=field(reply,"user");
            result.user={number(user,"id"),str(user,"alias"),str(user,"display_name")};
            result.text=str(reply,"text");
        }
        return result;
    }
    HttpResponse graph_request(HttpRequest request,std::stop_token stop) override {
        Json parameters=Json::array();
        for(const auto &[key,value]:request.parameters) parameters.push_back(Json::array({key,value}));
        auto reply=call("graph",{{"endpoint",request.endpoint},{"parameters",std::move(parameters)},
            {"next_url",request.next_url},{"retry_reads",request.retry_reads}});
        if(stop.stop_requested()) return {0,{},failure(ErrorCode::cancelled)};
        auto error=pocketxr::rpc::decode_error(reply);
        if(error) return {reply.value("status",0),{},std::move(error)};
        auto status=reply.value("status",0);
        auto body=reply.value("body",std::string{});
        if(status<100 || status>599 || body.size()>1024*1024)
            return {0,{},failure(ErrorCode::invalid_response)};
        return {status,std::move(body),{}};
    }
public:
    void declare_app_id(std::string_view id) override { std::lock_guard lock(mutex); app_id=id; }
    Error prepare() override { return pocketxr::rpc::decode_error(call("prepare")); }
    Result entitlement(std::stop_token stop) override { return query("entitlement",stop); }
    Result logged_in_user(std::stop_token stop) override { return query("logged_in_user",stop); }
    Result access_token(std::stop_token stop) override { return query("access_token",stop); }
    Result user_proof(std::stop_token stop) override { return query("user_proof",stop); }
    Result heartbeat(std::string_view presence,std::stop_token stop) override {
        return query("heartbeat",stop,Json{{"presence",presence}});
    }
    Result service(std::string_view name,const RequestArgs &args,std::stop_token stop) override {
        if(args.error) return {args.error};
        if(stop.stop_requested()) return {failure(ErrorCode::cancelled)};
        try {
            if(std::ranges::find(pocketxr::assets::reads,name)!=std::end(pocketxr::assets::reads))
                return asset_request(name,args,stop);
            auto *read=pocketxr::rpc::lookup(name);
            if(!read) return {unsupported_operation(name)};
            auto reply=call("read",Json{{"method",name},{"args",pocketxr::rpc::encode_args(*read,args)}});
            if(stop.stop_requested()) return {failure(ErrorCode::cancelled)};
            if(auto error=pocketxr::rpc::decode_error(reply)) return {error};
            auto model=pocketxr::rpc::decode(reply.at("model"));
            if(model.kind!=read->model) return {failure(ErrorCode::invalid_response)};
            return {{},{},{},std::move(model)};
        } catch(...) { return {failure(ErrorCode::invalid_response)}; }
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
        local_session=&session;
        // Install a context-free baseline immediately. This covers requests
        // made before Android delivers the Activity or Context. The handlers
        // are registered again with the game's external-files state once the
        // context arrives.
        venture::ovrplatform::register_emulated_handlers(session, AppIdentity{}, {});
        venture::ovrplatform::register_progression_handlers(session, {
            true, true, true, true, true});
        session.register_handler("ovr_Application_GetVersion",{local_version,"ApplicationVersion"});
        session.register_handler("ovr_CloudStorage2_GetUserDirectoryPath",{local_directory,"String"});
        auto service=[&](std::string_view name,std::string_view model) {
            session.register_handler(name,{[name](Provider &provider,const RequestArgs &args,std::stop_token stop) {
                return provider.service(name,args,stop);
            },std::string(model)});
        };
        for(auto read:pocketxr::rpc::reads)
            if(read.route!=pocketxr::rpc::Route::identity) service(read.name,read.model);
        for(auto name:pocketxr::assets::reads)
            service(name,pocketxr::assets::model_for(name));
        std::map<std::string_view,hle::Handler> handlers;
        for (const auto &entry : exports()) handlers.emplace(entry.name,entry.handler);
        // Games can ask before Android supplies a Context. Borrow by value so
        // that the first empty string stays valid without hiding the real tag.
        handlers.insert_or_assign("ovr_GetLoggedInUserLocale",+[](hle::CallContext &ctx) {
            ctx.return_x(static_cast<Session *>(ctx.user())->enum_string(host_locale()));
        });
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

void register_local_storage() {
    {
        std::lock_guard lock(context_mutex);
        if(local_storage_registered || !local_session || !application) return;
    }
    const auto root=game_directory(false);
    if(!root.is_absolute()) return;
    const auto cloud=root/"cloud/data";
    std::error_code error;
    std::filesystem::create_directories(cloud,error);
    if(error) return;
    std::lock_guard lock(context_mutex);
    if(local_storage_registered || !local_session) return;
    venture::ovrplatform::register_cloud_storage_handler(*local_session,cloud.string(),cloud);
    local_storage_registered=true;
}

void register_local_handlers() {
    Session *session_ptr=nullptr;
    {
        std::lock_guard lock(context_mutex);
        if(local_handlers_registered || !local_session || !application) return;
        session_ptr=local_session;
    }
    const auto root=game_directory(false);
    if(!root.is_absolute()) return;
    const auto state=root/"platform-state";
    std::error_code error;
    std::filesystem::create_directories(state,error);
    if(error) return;
    std::lock_guard lock(context_mutex);
    if(local_handlers_registered || !session_ptr) return;
    venture::ovrplatform::register_emulated_handlers(*session_ptr, AppIdentity{}, state);
    venture::ovrplatform::register_progression_handlers(*session_ptr, {
        true, true, true, true, true});
    local_handlers_registered=true;
}

std::uint32_t dispatch(NativeContext &context) noexcept {
    const auto id=context.x[16];
    if (!id || id>=std::size(names)) { context.x[0]=0; return VENTURE_NATIVE_EXIT_NONE; }
    try {
        auto &state=platform();
        NativeContextCpu cpu(context);
        hle::CallContext call(cpu,state.functions[id],hle::Registers(context.x));
        const std::string_view name=names[id];
        // OVR_Platform.h puts (appId, activity, JNIEnv*) in the first three
        // arguments on Android. Unity's one-argument wrappers have a different ABI.
        if(name=="ovr_PlatformInitializeAndroid" || name=="ovr_PlatformInitializeAndroidAsynchronous" ||
           name=="ovr_PlatformInitializeAndroidWithOptions" || name=="ovr_PlatformInitializeAndroidAsynchronousWithOptions")
            remember_application(reinterpret_cast<JNIEnv *>(context.x[2]),reinterpret_cast<jobject>(context.x[1]));
        state.functions[id].handler(call);
        // Log API names only. Payloads, identifiers and credentials never
        // enter this diagnostic; polling does not produce an unbounded log.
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

std::string venture::ovrplatform::host_locale() {
    std::lock_guard lock(context_mutex);
    return game_locale;
}

// The Horizon Java client and the native SDK must share identity, queues and
// lifetime. Loading the bridge by itself never creates an account grant.
venture::ovrplatform::Session& venture::java::headset_platform_session() {
    return platform().session;
}

extern "C" JNIEXPORT void JNICALL
Java_horizonos_supplement_hzplatformclientcore_HorizonPlatformCore_nativeAttach(
        JNIEnv *env,jclass,jobject context) {
    remember_application(env,context);
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm,void *) {
    JNIEnv *env=nullptr;
    if (vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6)!=JNI_OK) return JNI_ERR;
    auto unity=env->FindClass("com/unity3d/player/UnityPlayer");
    auto activity_field=unity?env->GetStaticFieldID(unity,"currentActivity","Landroid/app/Activity;"):nullptr;
    jobject context=activity_field?env->GetStaticObjectField(unity,activity_field):nullptr;
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (context) {
        remember_application(env,context);
        env->DeleteLocalRef(context);
    }
    if (unity) env->DeleteLocalRef(unity);
    return JNI_VERSION_1_6;
}
