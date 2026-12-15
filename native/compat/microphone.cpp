// SPDX-License-Identifier: GPL-3.0-or-later
// The game's OVR microphone reads actual WiVRn headset PCM from the runtime.
#include "android_game/platform/microphone.h"
#include <android/log.h>
#include <atomic>
#include <chrono>
#include <dlfcn.h>
#include <link.h>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace venture::ovrplatform {
namespace {
struct Runtime {
    void *library=nullptr;
    bool (*start)()=nullptr;
    void (*stop)()=nullptr;
    std::size_t (*available)()=nullptr;
    std::size_t (*read_float)(float *,std::size_t)=nullptr;
    std::size_t (*read_pcm16)(std::int16_t *,std::size_t)=nullptr;
};
Runtime runtime() {
    static std::mutex mutex;
    static Runtime instance;
    std::lock_guard lock(mutex);
    if (instance.library) return instance;
    std::string name;
    dl_iterate_phdr([](dl_phdr_info *info,std::size_t,void *value) {
        if (info->dlpi_name && std::string_view(info->dlpi_name).ends_with("/libpocketxr_openxr.so")) {
            *static_cast<std::string *>(value)=info->dlpi_name; return 1;
        }
        return 0;
    },&name);
    if (name.empty()) return instance;
    auto *library=dlopen(name.c_str(),RTLD_NOW|RTLD_NOLOAD);
    if (!library) return instance;
    Runtime found;
    found.start=reinterpret_cast<decltype(found.start)>(dlsym(library,"pocketxr_microphone_start"));
    found.stop=reinterpret_cast<decltype(found.stop)>(dlsym(library,"pocketxr_microphone_stop"));
    found.available=reinterpret_cast<decltype(found.available)>(dlsym(library,"pocketxr_microphone_available"));
    found.read_float=reinterpret_cast<decltype(found.read_float)>(dlsym(library,"pocketxr_microphone_read_float"));
    found.read_pcm16=reinterpret_cast<decltype(found.read_pcm16)>(dlsym(library,"pocketxr_microphone_read_pcm16"));
    if (!found.start || !found.stop || !found.available || !found.read_float || !found.read_pcm16) { dlclose(library); return instance; }
    // The runtime has NODELETE because Android callbacks can outlive a session.
    found.library=library; instance=found; return instance;
}
struct Microphone {
    std::mutex operation;
    std::atomic<bool> started=false,closing=false;
    std::atomic<std::uintptr_t> callback=0,user=0;
    std::thread notifier;
};
std::mutex registry_mutex;
std::map<std::uint64_t,std::shared_ptr<Microphone>> microphones;
std::uint64_t next_handle=1;
std::shared_ptr<Microphone> find(std::uint64_t handle) {
    std::lock_guard lock(registry_mutex);
    auto found=microphones.find(handle);
    return found==microphones.end()?nullptr:found->second;
}
void create(hle::CallContext &call) {
    auto mic=std::make_shared<Microphone>();
    mic->notifier=std::thread([mic] {
        while (!mic->closing) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            auto callback=mic->callback.load();
            if (!mic->closing && mic->started && callback) {
                auto source=runtime();
                if (source.available && source.available())
                    reinterpret_cast<void (*)(void *)>(callback)(reinterpret_cast<void *>(mic->user.load()));
            }
        }
    });
    std::lock_guard lock(registry_mutex);
    auto handle=next_handle++;
    microphones.emplace(handle,std::move(mic)); call.return_x(handle);
}
void destroy(hle::CallContext &call) {
    std::shared_ptr<Microphone> mic;
    { std::lock_guard lock(registry_mutex);
      auto found=microphones.find(call.x(0)); if (found==microphones.end()) return;
      mic=std::move(found->second); microphones.erase(found); }
    mic->closing=true;
    auto source=runtime();
    { std::lock_guard lock(mic->operation);
      if (mic->started.exchange(false) && source.stop) source.stop(); }
    if (mic->notifier.joinable()) {
        if (mic->notifier.get_id()==std::this_thread::get_id()) mic->notifier.detach();
        else mic->notifier.join();
    }
}
void start(hle::CallContext &call) {
    auto mic=find(call.x(0)); if (!mic) return;
    std::lock_guard lock(mic->operation);
    if (mic->closing || mic->started.exchange(true)) return;
    auto source=runtime();
    if (!source.start || !source.start()) {
        mic->started=false;
        __android_log_print(ANDROID_LOG_WARN,"PocketXRPlatform","Quest microphone unavailable; enable it in WiVRn");
    }
}
void stop(hle::CallContext &call) {
    auto mic=find(call.x(0)); if (!mic) return;
    std::lock_guard lock(mic->operation);
    if (!mic->started.exchange(false)) return;
    auto source=runtime(); if (source.stop) source.stop();
}
void available(hle::CallContext &call) {
    auto mic=find(call.x(0)); auto source=runtime();
    call.return_x(mic && mic->started && source.available?source.available():0);
}
void max_size(hle::CallContext &call) { call.return_x(find(call.x(0))?4800:0); }
void pcm_float(hle::CallContext &call) {
    auto mic=find(call.x(0)); auto source=runtime();
    call.return_x(mic && mic->started && source.read_float?
        source.read_float(reinterpret_cast<float *>(call.x(1)),call.x(2)):0);
}
void pcm16(hle::CallContext &call) {
    auto mic=find(call.x(0)); auto source=runtime();
    call.return_x(mic && mic->started && source.read_pcm16?
        source.read_pcm16(reinterpret_cast<std::int16_t *>(call.x(1)),call.x(2)):0);
}
void callback(hle::CallContext &call) {
    auto mic=find(call.x(0)); if (!mic) return;
    mic->user=call.x(2); mic->callback=call.x(1);
}
void hint(hle::CallContext &) {}
const Export table[]{
    {"ovr_Microphone_Create",create},{"ovr_Microphone_Destroy",destroy},
    {"ovr_Microphone_Start",start},{"ovr_Microphone_Stop",stop},
    {"ovr_Microphone_GetNumSamplesAvailable",available},{"ovr_Microphone_GetOutputBufferMaxSize",max_size},
    {"ovr_Microphone_GetPCM",pcm16},{"ovr_Microphone_GetPCMFloat",pcm_float},{"ovr_Microphone_ReadData",pcm_float},
    {"ovr_Microphone_SetAudioDataAvailableCallback",callback},{"ovr_Microphone_SetAcceptableRecordingDelayHint",hint},
};
}
std::span<const Export> native_microphone_exports() { return table; }
}
