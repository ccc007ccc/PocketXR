// SPDX-License-Identifier: GPL-3.0-or-later
#include "common/android/native_host.h"
#include "common/platform/android/jni.h"
#include <algorithm>

// Keep APK parsing in the unprivileged app. PackageManager supplies the manifest
// fields, ZipFile supplies the library entries, Venture selects the components.
extern "C" JNIEXPORT jobjectArray JNICALL Java_org_pocketxr_QuestComponents_select(
        JNIEnv *env,jclass,jobjectArray entries,jint min_sdk,jint target_sdk,jint api) {
    using namespace venture::android;
    namespace host=native_host;
    try {
        Manifest manifest;
        manifest.min_sdk=min_sdk;
        manifest.target_sdk=target_sdk;
        std::vector<std::string> names;
        auto count=env->GetArrayLength(entries);
        for(jsize i=0;i<count;++i) {
            auto entry=static_cast<jstring>(env->GetObjectArrayElement(entries,i));
            if(!entry) return nullptr;
            names.push_back(utf8(env,entry));
            env->DeleteLocalRef(entry);
        }
        host::HostProfile phone;
        phone.abis={"arm64-v8a"};
        phone.android_api=api;
        phone.xr_extensions.emplace("XR_KHR_opengl_es_enable",1);
        const auto plan=host::plan(host::profile(manifest,names),phone);
        // Only native, extracted ARM64 games with a switchable XR entry point.
        // No rewriting of the manifest, DEX, signatures or engine libraries.
        if(plan.execution!=host::Execution::native || plan.abi!="arm64-v8a" || !plan.blockers.empty() ||
            !plan.supplies_xr_loader()) return nullptr;
        auto result=env->NewObjectArray(plan.replace.size(),env->FindClass("java/lang/String"),nullptr);
        if(!result) return nullptr;
        jsize i=0;
        for(const auto &r:plan.replace) {
            auto value=java_string(env,r.library);
            if(!value) return nullptr;
            env->SetObjectArrayElement(result,i++,value);
            env->DeleteLocalRef(value);
            if(env->ExceptionCheck()) return nullptr;
        }
        return result;
    } catch(...) { return nullptr; }
}
