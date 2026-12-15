// SPDX-License-Identifier: GPL-3.0-or-later
#include <android/log.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <jni.h>
#include <link.h>
#include <mutex>
#include "device_flag.h"

namespace {
std::mutex library_mutex;
void *original_library = nullptr;
void *original() {
    std::lock_guard lock(library_mutex);
    if (!original_library) original_library=dlopen("libpocketxr_original_oculusxr.so",RTLD_NOW|RTLD_LOCAL);
    if (!original_library) {
        __android_log_print(ANDROID_LOG_FATAL,"PocketXRUnity","Cannot load original Unity XR plugin: %s",dlerror());
        std::abort();
    }
    return original_library;
}
bool adapter_available() {
    static void *adapter=dlopen("libvrapi.so",RTLD_NOW|RTLD_LOCAL);
    if (!adapter) return false;
    auto version=reinterpret_cast<const char *(*)()>(dlsym(adapter,"vrapi_GetVersionString"));
    const char *name=version ? version() : nullptr;
    constexpr char prefix[]="Venture VrApi compatibility";
    return name && std::strncmp(name,prefix,sizeof(prefix)-1)==0;
}
void select_backend() {
    if (!adapter_available()) return;
    auto predicate=reinterpret_cast<bool (*)()>(dlsym(original(),"GetIsSupportedDevice"));
    if (!predicate || predicate()) return;
    Dl_info image{};
    if (!dladdr(reinterpret_cast<void *>(predicate),&image) || !image.dli_fbase
            || std::memcmp(reinterpret_cast<void *>(predicate),&pocketxr_unity_device_entry,sizeof(pocketxr_unity_device_entry))!=0) {
        __android_log_print(ANDROID_LOG_ERROR,"PocketXRUnity","Original device predicate does not match the build sample");
        return;
    }
    struct Range { uintptr_t address; bool writable=false; } range{
        reinterpret_cast<uintptr_t>(image.dli_fbase)+pocketxr_unity_device_flag};
    dl_iterate_phdr([](dl_phdr_info *info,size_t,void *value) {
        auto &range=*static_cast<Range *>(value);
        for(ElfW(Half) i=0;i<info->dlpi_phnum;++i) {
            const auto &segment=info->dlpi_phdr[i];
            auto begin=info->dlpi_addr+segment.p_vaddr;
            if(segment.p_type==PT_LOAD && (segment.p_flags&PF_W) && range.address>=begin && range.address<begin+segment.p_memsz)
                range.writable=true;
        }
        return range.writable?1:0;
    },&range);
    if (!range.writable) return;
    // This is the SDK's cached rendering-platform predicate. Selecting the
    // adapter before its normal initialization also enables its registration
    // path; authentication and other platform services retain their results.
    __atomic_store_n(reinterpret_cast<unsigned char *>(range.address),static_cast<unsigned char>(1),__ATOMIC_RELEASE);
    __android_log_print(ANDROID_LOG_INFO,"PocketXRUnity","Selected the OpenXR adapter in the original Unity XR plugin");
}
}

extern "C" __attribute__((visibility("hidden"))) void *pocketxr_unity_resolve(const char *name) noexcept {
    void *function=dlsym(original(),name);
    if (!function) {
        __android_log_print(ANDROID_LOG_FATAL,"PocketXRUnity","Original Unity XR function is missing: %s",name);
        std::abort();
    }
    __android_log_print(ANDROID_LOG_INFO,"PocketXRUnity","Forwarding original Unity XR function %s",name);
    return function;
}

extern "C" __attribute__((visibility("default"))) bool GetIsSupportedDevice() {
    // Preserve the SDK's result on its supported devices. On the phone the
    // native VrApi-to-OpenXR adapter supplies the required rendering backend.
    static auto sdk_supported=reinterpret_cast<bool (*)()>(pocketxr_unity_resolve("GetIsSupportedDevice"));
    select_backend();
    bool supported=sdk_supported();
    static std::atomic_flag reported=ATOMIC_FLAG_INIT;
    if (!reported.test_and_set())
        __android_log_print(ANDROID_LOG_INFO,"PocketXRUnity","Unity device query: OpenXR adapter available=%d",supported);
    return supported;
}
extern "C" __attribute__((visibility("default"))) jint JNI_OnLoad(JavaVM *vm,void *reserved) {
    static auto initialize=reinterpret_cast<jint (*)(JavaVM *,void *)>(pocketxr_unity_resolve("JNI_OnLoad"));
    jint result=initialize(vm,reserved);
    if(result!=JNI_ERR) select_backend();
    return result;
}
extern "C" __attribute__((visibility("default"))) void UnityPluginLoad(void *interfaces) {
    select_backend();
    static auto initialize=reinterpret_cast<void (*)(void *)>(pocketxr_unity_resolve("UnityPluginLoad"));
    initialize(interfaces);
}
