// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio.h"
#include "profile.h"
#include "runtime_bridge.h"
#include "pcm_ring.h"
#include "xrt/xrt_instance.h"
#include <jni.h>
#include <android/log.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <link.h>
#include <mutex>
#include <poll.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
std::mutex lifetime_mutex,state_mutex;
std::jthread speaker_thread;
std::weak_ptr<PocketXRStreamBackend> transport;
PocketXRPCMRing microphone;
unsigned microphone_users=0;
bool microphone_enabled=false;
std::atomic<bool> speaker_enabled{};
int64_t last_timestamp=0;
std::atomic<uint64_t> microphone_received{0},microphone_read{0};
std::atomic<uint64_t> microphone_nonzero{0};
std::atomic<uint64_t> speaker_read_frames{0},speaker_sent_frames{0};
std::atomic<int> speaker_source{0};
std::atomic<bool> speaker_running{false};
std::string direct_statistics;
struct DirectSource {
    void *library=nullptr;
    std::size_t (*read)(std::int16_t *,std::size_t,int64_t *)=nullptr;
    void (*statistics)(char *,std::size_t)=nullptr;
    ~DirectSource() { if(library) dlclose(library); }
    bool find() {
        if(library) return true;
        std::vector<std::string> names;
        dl_iterate_phdr([](dl_phdr_info *info,std::size_t,void *value) {
            if(info->dlpi_name && std::string_view(info->dlpi_name).ends_with("/libpxaud0.so"))
                static_cast<std::vector<std::string> *>(value)->emplace_back(info->dlpi_name);
            return 0;
        },&names);
        for(const auto &name:names) {
            auto *candidate=dlopen(name.c_str(),RTLD_NOW|RTLD_NOLOAD);
            if(!candidate) continue;
            auto reader=reinterpret_cast<decltype(read)>(dlsym(candidate,"pocketxr_aaudio_read_pcm16"));
            auto stats=reinterpret_cast<decltype(statistics)>(dlsym(candidate,"pocketxr_aaudio_statistics"));
            if(reader && stats) { library=candidate; read=reader; statistics=stats; return true; }
            dlclose(candidate);
        }
        return false;
    }
};
struct LocalFrame {
    JNIEnv *env;
    explicit LocalFrame(JNIEnv *value):env(value) { if (env->PushLocalFrame(48)!=JNI_OK) throw std::bad_alloc(); }
    ~LocalFrame() { if (env->ExceptionCheck()) env->ExceptionClear(); env->PopLocalFrame(nullptr); }
};
void stop_speaker() {
    speaker_thread.request_stop();
    if (speaker_thread.joinable()) speaker_thread.join();
}
}

int pocketxr_open_audio_pipe(const xrt_instance_info *info) {
    if (!info || !info->platform_info.vm || !info->platform_info.context) return -1;
    auto *vm=reinterpret_cast<JavaVM *>(info->platform_info.vm);
    JNIEnv *env=nullptr;
    if (vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6)!=JNI_OK) return -1;
    try {
        LocalFrame frame(env);
        auto context=reinterpret_cast<jobject>(info->platform_info.context);
        auto type=env->GetObjectClass(context);
        auto method=type?env->GetMethodID(type,"getContentResolver","()Landroid/content/ContentResolver;"):nullptr;
        auto resolver=method?env->CallObjectMethod(context,method):nullptr;
        auto uri_type=env->FindClass("android/net/Uri");
        auto bundle_type=env->FindClass("android/os/Bundle");
        auto resolver_type=resolver?env->GetObjectClass(resolver):nullptr;
        if (!resolver || !uri_type || !bundle_type || !resolver_type || env->ExceptionCheck()) return -1;
        auto parse=env->GetStaticMethodID(uri_type,"parse","(Ljava/lang/String;)Landroid/net/Uri;");
        auto call=env->GetMethodID(resolver_type,"call",
            "(Landroid/net/Uri;Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;");
        auto get=env->GetMethodID(bundle_type,"getParcelable","(Ljava/lang/String;)Landroid/os/Parcelable;");
        if (!parse || !call || !get || env->ExceptionCheck()) return -1;
        auto uri=env->CallStaticObjectMethod(uri_type,parse,env->NewStringUTF("content://org.pocketxr.platform"));
        auto reply=env->CallObjectMethod(resolver,call,uri,env->NewStringUTF("audio"),nullptr,nullptr);
        if (!reply || env->ExceptionCheck()) return -1;
        auto descriptor=env->CallObjectMethod(reply,get,env->NewStringUTF("audio"));
        if (!descriptor || env->ExceptionCheck()) return -1;
        auto descriptor_type=env->GetObjectClass(descriptor);
        auto detach=descriptor_type?env->GetMethodID(descriptor_type,"detachFd","()I"):nullptr;
        if (!detach) return -1;
        auto fd=env->CallIntMethod(descriptor,detach);
        if (env->ExceptionCheck()) return -1;
        return fd;
    } catch (...) { if (env->ExceptionCheck()) env->ExceptionClear(); return -1; }
}

void pocketxr_start_audio(const xrt_instance_info *info,const std::shared_ptr<PocketXRStreamBackend> &stream) {
    std::lock_guard lifetime(lifetime_mutex);
    stop_speaker();
    { std::lock_guard lock(state_mutex); transport=stream; last_timestamp=0; microphone_users=0; microphone.clear(); direct_statistics.clear(); }
    speaker_read_frames=0; speaker_sent_frames=0; speaker_source=0; microphone_received=0; microphone_read=0; microphone_nonzero=0;
    auto initial=pocketxr_current_profile();
    speaker_enabled=initial.game_audio;
    { std::lock_guard lock(state_mutex); microphone_enabled=initial.headset_mic; }
    xrt_instance_info copy{};
    if(info) copy=*info;
    auto *vm=reinterpret_cast<JavaVM *>(copy.platform_info.vm);
    JNIEnv *caller=nullptr;
    jobject context=nullptr;
    if(vm && vm->GetEnv(reinterpret_cast<void **>(&caller),JNI_VERSION_1_6)==JNI_OK && copy.platform_info.context)
        context=caller->NewGlobalRef(reinterpret_cast<jobject>(copy.platform_info.context));
    copy.platform_info.context=context;
    auto directory=pocketxr_capture_directory();
    speaker_thread=std::jthread([copy,vm,context,directory,weak=std::weak_ptr(stream)](std::stop_token stop) {
        JNIEnv *env=nullptr;
        bool attached=vm && vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6)==JNI_EDETACHED;
        if(attached && vm->AttachCurrentThread(&env,nullptr)!=JNI_OK) env=nullptr;
        DirectSource direct;
        int fd=-1;
        std::array<uint8_t,3844> buffer{};
        std::array<std::int16_t,1920> samples{};
        std::size_t remaining=0;
        auto next_source=std::chrono::steady_clock::now();
        auto next_report=next_source;
        speaker_running=true;
        auto report=[&] {
            if(direct.library) {
                std::array<char,1024> value{}; direct.statistics(value.data(),value.size());
                std::lock_guard lock(state_mutex); direct_statistics=value.data();
            }
            if(!directory.empty()) {
                std::ofstream output(directory+"/audio-live.tmp"); output<<pocketxr_audio_statistics()<<'\n'; output.close();
                if(output) { std::error_code error; std::filesystem::rename(directory+"/audio-live.tmp",directory+"/audio-live.json",error); }
            }
        };
        auto submit=[&](std::span<const uint8_t> pcm,int64_t timestamp) {
            speaker_read_frames+=pcm.size()/4;
            if(auto stream=weak.lock(); speaker_enabled && stream && stream->speaker(pcm,timestamp)) speaker_sent_frames+=pcm.size()/4;
        };
        while (!stop.stop_requested()) {
            auto now=std::chrono::steady_clock::now();
            if(!speaker_enabled) {
                if(fd>=0) { ::close(fd); fd=-1; remaining=0; }
                speaker_running=false;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            speaker_running=true;
            if(now>=next_source) {
                if(direct.find()) {
                    if(fd>=0) { ::close(fd); fd=-1; remaining=0; }
                    speaker_source=1;
                } else if(fd<0 && env && context) {
                    fd=pocketxr_open_audio_pipe(&copy);
                    if(fd>=0) speaker_source=2;
                }
                next_source=now+std::chrono::milliseconds(500);
            }
            if(now>=next_report) { report(); next_report=now+std::chrono::seconds(1); }
            if(direct.library) {
                int64_t timestamp=0;
                auto count=direct.read(samples.data(),samples.size(),&timestamp);
                if(count && count<=samples.size() && count%2==0)
                    submit({reinterpret_cast<const uint8_t *>(samples.data()),count*sizeof(std::int16_t)},timestamp);
                else std::this_thread::sleep_for(std::chrono::milliseconds(4));
                continue;
            }
            if(fd<0) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); continue; }
            pollfd descriptor{fd,POLLIN,0};
            int ready=::poll(&descriptor,1,100);
            if (ready<0) { if (errno==EINTR) continue; ::close(fd); fd=-1; remaining=0; speaker_source=0; continue; }
            if (!ready) continue;
            auto size=::read(fd,buffer.data()+remaining,buffer.size()-remaining);
            if (size<=0) { if (size<0 && errno==EINTR) continue; ::close(fd); fd=-1; remaining=0; speaker_source=0; continue; }
            auto bytes=remaining+static_cast<std::size_t>(size);
            auto complete=bytes-bytes%4;
            for (std::size_t begin=0;begin<complete;begin+=1920) {
                    auto count=std::min<std::size_t>(1920,complete-begin);
                    auto time=std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                    submit({buffer.data()+begin,count},time);
            }
            remaining=bytes-complete;
            if (remaining) std::memmove(buffer.data(),buffer.data()+complete,remaining);
        }
        if(fd>=0) ::close(fd);
        speaker_running=false; report();
        if(env && context) env->DeleteGlobalRef(context);
        if(env && attached) vm->DetachCurrentThread();
    });
}
void pocketxr_stop_audio() {
    std::lock_guard lifetime(lifetime_mutex);
    stop_speaker();
    std::lock_guard lock(state_mutex);
    transport.reset(); microphone_users=0; last_timestamp=0; microphone.clear();
}
void pocketxr_audio_settings(bool speaker,bool mic) {
    speaker_enabled=speaker;
    std::lock_guard lock(state_mutex);
    if(microphone_enabled==mic) return;
    microphone_enabled=mic;
    last_timestamp=0; microphone.clear();
    if(microphone_users) if(auto stream=transport.lock()) stream->microphone(mic);
}
void pocketxr_audio_connection(bool connected) {
    std::lock_guard lock(state_mutex);
    last_timestamp=0; microphone.clear();
    if (connected && microphone_enabled && microphone_users) if (auto stream=transport.lock()) stream->microphone(true);
}
void pocketxr_audio_microphone(std::span<const uint8_t> pcm,int64_t timestamp) {
    std::lock_guard lock(state_mutex);
    if (!microphone_enabled || !microphone_users || timestamp<=last_timestamp || pcm.size()%2 || pcm.size()>9600) return;
    last_timestamp=timestamp;
    // Wire bytes may be unaligned after packet headers; copy before PCM access.
    std::array<std::int16_t,4800> storage;
    auto samples=std::span(storage).first(pcm.size()/2);
    if (!samples.empty()) std::memcpy(samples.data(),pcm.data(),pcm.size());
    microphone_nonzero+=std::count_if(samples.begin(),samples.end(),[](auto sample) { return sample!=0; });
    microphone.push(samples); microphone_received+=samples.size();
}
extern "C" bool pocketxr_microphone_start() {
    std::lock_guard lock(state_mutex);
    auto stream=transport.lock();
    if (!stream || !stream->connected()) return false;
    if (!microphone_users) { microphone.clear(); last_timestamp=0; if (microphone_enabled && !stream->microphone(true)) return false; }
    ++microphone_users; return true;
}
extern "C" void pocketxr_microphone_stop() {
    std::lock_guard lock(state_mutex);
    if (microphone_users && --microphone_users==0) {
        if (auto stream=transport.lock()) stream->microphone(false);
        microphone.clear(); last_timestamp=0;
    }
}
extern "C" std::size_t pocketxr_microphone_available() { return microphone.available(); }
extern "C" std::size_t pocketxr_microphone_read_float(float *output,std::size_t count) {
    if (!output) return 0;
    auto read=microphone.read<float>({output,std::min<std::size_t>(count,4800)}); microphone_read+=read; return read;
}
extern "C" std::size_t pocketxr_microphone_read_pcm16(std::int16_t *output,std::size_t count) {
    if (!output) return 0;
    auto read=microphone.read<std::int16_t>({output,std::min<std::size_t>(count,4800)}); microphone_read+=read; return read;
}
std::string pocketxr_audio_statistics() {
    std::lock_guard lock(state_mutex);
    return "{\"speaker_source\":\""+std::string(speaker_source==1?"game_aaudio":speaker_source==2?"android_playback_capture":"none")+
        "\",\"speaker_running\":"+(speaker_running?"true":"false")+
        ",\"speaker_read_frames\":"+std::to_string(speaker_read_frames.load())+
        ",\"speaker_sent_frames\":"+std::to_string(speaker_sent_frames.load())+
        ",\"direct_capture\":"+(direct_statistics.empty()?"null":direct_statistics)+
        ",\"microphone_received_samples\":"+std::to_string(microphone_received.load())+
        ",\"microphone_read_samples\":"+std::to_string(microphone_read.load())+
        ",\"microphone_nonzero_samples\":"+std::to_string(microphone_nonzero.load())+
        ",\"microphone_buffered_samples\":"+std::to_string(microphone.available())+
        ",\"microphone_dropped_samples\":"+std::to_string(microphone.dropped())+"}";
}
