// SPDX-License-Identifier: GPL-3.0-or-later
#include <jni.h>
#include <dlfcn.h>
#include <chrono>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

extern "C" JNIEXPORT jint JNICALL Java_org_pocketxr_fixture_Probe_startXR(JNIEnv *env,jclass,jobject context) {
    void *lib = dlopen("libopenxr_loader.so", RTLD_NOW);
    if (!lib) return -100;
    auto get = reinterpret_cast<PFN_xrGetInstanceProcAddr>(dlsym(lib,"xrGetInstanceProcAddr"));
    PFN_xrInitializeLoaderKHR init = nullptr;
    if (!get || get(XR_NULL_HANDLE,"xrInitializeLoaderKHR",reinterpret_cast<PFN_xrVoidFunction *>(&init)) != XR_SUCCESS || !init) return -101;
    JavaVM *vm = nullptr;
    env->GetJavaVM(&vm);
    XrLoaderInitInfoAndroidKHR info{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR, nullptr, vm, context};
    return init(reinterpret_cast<XrLoaderInitInfoBaseHeaderKHR *>(&info));
}

extern "C" JNIEXPORT jint JNICALL Java_org_pocketxr_fixture_Probe_startSDK(JNIEnv *env,jclass,jobject context) {
    void *lib = dlopen("libovrplatformloader.so", RTLD_NOW);
    if (!lib) return -100;
    auto init = reinterpret_cast<int (*)(const char *,jobject,JNIEnv *)>(dlsym(lib,"ovr_PlatformInitializeAndroid"));
    if (!init) return -101;
    return init("1234567890",context,env);
}

namespace {
template<class T> T entry(void *lib,const char *name) {
    auto value=reinterpret_cast<T>(dlsym(lib,name));
    if (!value) throw std::runtime_error(name);
    return value;
}
void check(bool value,const char *where) {
    if (!value) throw std::runtime_error(where);
}
}

extern "C" JNIEXPORT void JNICALL Java_org_pocketxr_fixture_Probe_earlyLocale(JNIEnv *env,jclass) {
    try {
        static void *lib=dlopen("libovrplatformloader.so",RTLD_NOW);
        check(lib,"missing loader");
        auto locale=entry<const char *(*)()>(lib,"ovr_GetLoggedInUserLocale")();
        check(locale && !*locale,"unexpected locale before receiving a context");
    } catch (const std::exception &failure) {
        env->ThrowNew(env->FindClass("java/lang/IllegalStateException"),failure.what());
    }
}

extern "C" JNIEXPORT void JNICALL Java_org_pocketxr_fixture_Probe_verifyNativeReads(JNIEnv *env,jclass) {
    try {
        void *lib=dlopen("libovrplatformloader.so",RTLD_NOW);
        check(lib,"missing loader");
        using Request=std::uint64_t;
        using Handle=void *;
        auto ready=entry<bool(*)()>(lib,"ovr_IsPlatformInitialized");
        check(ready(),"Horizon and C API did not share initialization");
        auto pop=entry<Handle(*)()>(lib,"ovr_PopMessage");
        auto id=entry<Request(*)(Handle)>(lib,"ovr_Message_GetRequestID");
        auto failed=entry<bool(*)(Handle)>(lib,"ovr_Message_IsError");
        auto release=entry<void(*)(Handle)>(lib,"ovr_FreeMessage");
        auto wait=[&](Request request,bool error=false) {
            for (int i=0;i<500;++i) {
                if (auto message=pop()) {
                    check(request && id(message)==request,"wrong queue or request ID");
                    check(failed(message)==error,"unexpected request status");
                    return message;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
            }
            throw std::runtime_error("missing completion");
        };
        auto message=wait(entry<Request(*)()>(lib,"ovr_Achievements_GetAllProgress")());
        auto items=entry<Handle(*)(Handle)>(lib,"ovr_Message_GetAchievementProgressArray")(message);
        auto item=entry<Handle(*)(Handle,std::size_t)>(lib,"ovr_AchievementProgressArray_GetElement")(items,0);
        auto count=entry<std::uint64_t(*)(Handle)>(lib,"ovr_AchievementProgress_GetCount");
        check(item && count(item)==17,"achievement model");
        release(message);
        check(!count(item),"stale model still live");
        const char *skus[]={"A",nullptr,"B"};
        message=wait(entry<Request(*)(const char **,int)>(lib,"ovr_IAP_GetProductsBySKU")(skus,3));
        check(entry<Handle(*)(Handle)>(lib,"ovr_Message_GetProductArray")(message),"product model");
        release(message);
        message=wait(entry<Request(*)(const char *,int,int,int)>(lib,"ovr_Leaderboard_GetEntries")("board",5,0,1),true);
        auto error=entry<Handle(*)(Handle)>(lib,"ovr_Message_GetError")(message);
        check(error && entry<int(*)(Handle)>(lib,"ovr_Error_GetCode")(error)==12074 &&
              entry<int(*)(Handle)>(lib,"ovr_Error_GetHttpCode")(error)==400,"lost service status");
        release(message);
        const auto text=[&](const char *name,Handle model) {
            auto result=entry<const char *(*)(Handle)>(lib,name)(model);
            check(result,"missing SDK string");
            return std::string_view(result);
        };
        auto locale=entry<const char *(*)()>(lib,"ovr_GetLoggedInUserLocale")();
        check(locale && std::string_view(locale)=="zh-Hans-CN","application locale");
        auto launch=entry<Handle(*)()>(lib,"ovr_ApplicationLifecycle_GetLaunchDetails")();
        check(launch && entry<int(*)(Handle)>(lib,"ovr_LaunchDetails_GetLaunchType")(launch)==1 &&
              text("ovr_LaunchDetails_GetLaunchSource",launch)=="library","normal launch details");
        message=wait(entry<Request(*)()>(lib,"ovr_AssetFile_GetList")());
        auto assets=entry<Handle(*)(Handle)>(lib,"ovr_Message_GetAssetDetailsArray")(message);
        check(assets && entry<std::size_t(*)(Handle)>(lib,"ovr_AssetDetailsArray_GetSize")(assets)==2,"asset pages");
        auto file=entry<Handle(*)(Handle,std::size_t)>(lib,"ovr_AssetDetailsArray_GetElement")(assets,1);
        auto assetId=entry<Request(*)(Handle)>(lib,"ovr_AssetDetails_GetAssetId");
        constexpr Request largeId=9999999999999999999ULL;
        check(file && assetId(file)==largeId && text("ovr_AssetDetails_GetDownloadStatus",file)=="installed" &&
              text("ovr_AssetDetails_GetMetadata",file)=="资源😀","installed asset");
        auto language=entry<Handle(*)(Handle)>(lib,"ovr_AssetDetails_GetLanguage")(file);
        check(language && text("ovr_LanguagePackInfo_GetNativeName",language)=="中文","language model");
        release(message);
        check(!assetId(file),"stale asset handle");
        auto payload=entry<Handle(*)(Handle)>(lib,"ovr_Message_GetAssetDetails");
        for(auto name:{"ovr_AssetFile_Status","ovr_AssetFile_StatusById"}) {
            message=wait(entry<Request(*)(Request)>(lib,name)(largeId));
            check(assetId(payload(message))==largeId,"asset id");
            release(message);
        }
        message=wait(entry<Request(*)(const char *)>(lib,"ovr_AssetFile_StatusByName")("missing.pak"));
        check(text("ovr_AssetDetails_GetDownloadStatus",payload(message))=="available","missing asset");
        release(message);
        message=wait(entry<Request(*)()>(lib,"ovr_LanguagePack_GetCurrent")());
        check(assetId(payload(message))==largeId,"current language");
        release(message);
        check(text("ovr_LaunchDetails_GetLaunchSource",launch)=="library","borrowed launch handle");
        check(!pop(),"duplicate native completion");
        dlclose(lib);
    } catch (const std::exception &failure) {
        env->ThrowNew(env->FindClass("java/lang/IllegalStateException"),failure.what());
    }
}
