// SPDX-License-Identifier: GPL-3.0-or-later
// Observe output PCM in the game's AAudio callbacks; system playback stays intact.
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <map>
#include <memory>
#include <mutex>
#include <link.h>
#include <chrono>
#include <thread>
#include <time.h>

extern "C" __attribute__((visibility("hidden"))) void *pocketxr_aaudio_resolve(const char *name) noexcept {
    static void *library=dlopen("/system/lib64/libaaudio.so",RTLD_NOW|RTLD_LOCAL);
    auto *function=library?dlsym(library,name):nullptr;
    if(!function) {
        __android_log_print(ANDROID_LOG_FATAL,"PocketXRAudio","System AAudio function unavailable: %s",name);
        std::abort();
    }
    return function;
}

namespace {
template<class T> T original(const char *name) { return reinterpret_cast<T>(pocketxr_aaudio_resolve(name)); }
struct RemoteMicrophone {
    void *library=nullptr;
    bool (*start)()=nullptr;
    void (*stop)()=nullptr;
    std::size_t (*read_float)(float *,std::size_t)=nullptr;
    std::size_t (*read_pcm16)(std::int16_t *,std::size_t)=nullptr;
};
RemoteMicrophone remote_microphone() {
    static std::mutex mutex;
    static RemoteMicrophone value;
    std::lock_guard lock(mutex);
    if(value.library) return value;
    std::string name;
    dl_iterate_phdr([](dl_phdr_info *info,std::size_t,void *out) {
        if(info->dlpi_name && std::string_view(info->dlpi_name).ends_with("/libpocketxr_openxr.so")) {
            *static_cast<std::string *>(out)=info->dlpi_name; return 1;
        }
        return 0;
    },&name);
    auto *library=name.empty()?nullptr:dlopen(name.c_str(),RTLD_NOW|RTLD_NOLOAD);
    if(!library) return value;
    RemoteMicrophone found;
    found.start=reinterpret_cast<decltype(found.start)>(dlsym(library,"pocketxr_microphone_start"));
    found.stop=reinterpret_cast<decltype(found.stop)>(dlsym(library,"pocketxr_microphone_stop"));
    found.read_float=reinterpret_cast<decltype(found.read_float)>(dlsym(library,"pocketxr_microphone_read_float"));
    found.read_pcm16=reinterpret_cast<decltype(found.read_pcm16)>(dlsym(library,"pocketxr_microphone_read_pcm16"));
    if(!found.start || !found.stop || !found.read_float || !found.read_pcm16) { dlclose(library); return value; }
    found.library=library; value=found; return value;
}
struct State {
    AAudioStream_dataCallback callback=nullptr;
    void *user=nullptr;
    int rate=0,channels=0,format=0,direction=AAUDIO_DIRECTION_OUTPUT;
    bool virtual_microphone=false;
    RemoteMicrophone remote;
    std::atomic<bool> microphone_started{false};
    std::atomic<int64_t> delivered_frames{0};
    std::array<float,4800> float_input{};
    std::array<std::int16_t,4800> pcm_input{};
};
std::mutex registry_mutex,queue_mutex;
std::map<AAudioStreamBuilder *,std::shared_ptr<State>> builders;
std::map<AAudioStream *,std::shared_ptr<State>> streams;
struct Packet { std::array<std::int16_t,960> samples{}; std::size_t count=0; int64_t time=0; };
std::array<Packet,10> queue;
std::size_t head=0,queued=0;
std::atomic<uint64_t> captured_frames{0},nonzero_samples{0},dropped_frames{0},unsupported_frames{0};
std::atomic<int> peak{0},open_outputs{0};
std::atomic<int> open_virtual_inputs{0};
std::atomic<uint64_t> quest_microphone_frames{0};
int64_t now_ns() {
    timespec value{}; clock_gettime(CLOCK_MONOTONIC,&value);
    return static_cast<int64_t>(value.tv_sec)*1'000'000'000+value.tv_nsec;
}
std::shared_ptr<State> builder_state(AAudioStreamBuilder *builder) {
    std::lock_guard lock(registry_mutex);
    auto found=builders.find(builder); return found==builders.end()?nullptr:found->second;
}
std::shared_ptr<State> stream_state(AAudioStream *stream) {
    std::lock_guard lock(registry_mutex);
    auto found=streams.find(stream); return found==streams.end()?nullptr:found->second;
}
void stop_microphone(State &state) {
    if(state.microphone_started.exchange(false) && state.remote.stop) state.remote.stop();
}
std::size_t read_microphone(State &state,void *audio,std::size_t frames) {
    if(!state.microphone_started) return 0;
    auto count=state.format==AAUDIO_FORMAT_PCM_FLOAT
        ?state.remote.read_float(static_cast<float *>(audio),frames)
        :state.remote.read_pcm16(static_cast<std::int16_t *>(audio),frames);
    quest_microphone_frames+=count;
    return count;
}
void configure(State &state,AAudioStream *stream) {
    static auto rate=original<decltype(&AAudioStream_getSampleRate)>("AAudioStream_getSampleRate");
    static auto channels=original<decltype(&AAudioStream_getChannelCount)>("AAudioStream_getChannelCount");
    static auto format=original<decltype(&AAudioStream_getFormat)>("AAudioStream_getFormat");
    static auto direction=original<decltype(&AAudioStream_getDirection)>("AAudioStream_getDirection");
    state.rate=rate(stream); state.channels=channels(stream); state.format=format(stream);
    if(!state.virtual_microphone) state.direction=direction(stream);
}
void publish(const State &state,const void *audio,int frames) noexcept {
    if(!audio || frames<=0 || state.direction!=AAUDIO_DIRECTION_OUTPUT) return;
    if(state.rate!=48000 || state.channels!=2 ||
            (state.format!=AAUDIO_FORMAT_PCM_I16 && state.format!=AAUDIO_FORMAT_PCM_FLOAT)) {
        unsupported_frames+=frames; return;
    }
    std::unique_lock lock(queue_mutex,std::try_to_lock);
    if(!lock.owns_lock()) { dropped_frames+=frames; return; }
    auto time=now_ns();
    for(int begin=0;begin<frames;begin+=480) {
        if(queued==queue.size()) { dropped_frames+=queue[head].count/2; head=(head+1)%queue.size(); --queued; }
        auto &packet=queue[(head+queued)%queue.size()];
        packet.count=static_cast<std::size_t>(std::min(480,frames-begin))*2;
        packet.time=time+static_cast<int64_t>(begin)*1'000'000'000/48000;
        uint64_t nonzero=0; int maximum=0;
        for(std::size_t sample=0;sample<packet.count;++sample) {
            std::int16_t value;
            auto index=static_cast<std::size_t>(begin)*2+sample;
            if(state.format==AAUDIO_FORMAT_PCM_I16) value=static_cast<const std::int16_t *>(audio)[index];
            else {
                float input=static_cast<const float *>(audio)[index];
                value=std::isfinite(input)?static_cast<std::int16_t>(std::clamp(input,-1.f,1.f)*32767.f):0;
            }
            packet.samples[sample]=value; nonzero+=value!=0; maximum=std::max(maximum,std::abs(static_cast<int>(value)));
        }
        captured_frames+=packet.count/2; nonzero_samples+=nonzero;
        peak.store(std::max(peak.load(),maximum)); ++queued;
    }
}
aaudio_data_callback_result_t callback(AAudioStream *stream,void *user,void *audio,int32_t frames) {
    auto &state=*static_cast<State *>(user);
    if(state.virtual_microphone) {
        if(frames<0 || frames>4800) return AAUDIO_CALLBACK_RESULT_STOP;
        // The original output stream supplies a real audio clock, without
        // opening the phone microphone. Its playback buffer remains silent.
        auto bytes=static_cast<std::size_t>(frames)*(state.format==AAUDIO_FORMAT_PCM_FLOAT?sizeof(float):sizeof(std::int16_t));
        std::memset(audio,0,bytes);
        if(!state.callback) return AAUDIO_CALLBACK_RESULT_CONTINUE;
        void *input=state.format==AAUDIO_FORMAT_PCM_FLOAT?static_cast<void *>(state.float_input.data())
                                                        :static_cast<void *>(state.pcm_input.data());
        std::memset(input,0,bytes);
        read_microphone(state,input,frames);
        auto result=state.callback(stream,state.user,input,frames);
        state.delivered_frames+=frames;
        if(result!=AAUDIO_CALLBACK_RESULT_CONTINUE) stop_microphone(state);
        return result;
    }
    auto result=state.callback(stream,state.user,audio,frames);
    if(result==AAUDIO_CALLBACK_RESULT_CONTINUE) publish(state,audio,frames);
    return result;
}
}

extern "C" __attribute__((visibility("default"))) aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder **out) {
    static auto function=original<decltype(&AAudio_createStreamBuilder)>("AAudio_createStreamBuilder");
    auto result=function(out);
    if(result==AAUDIO_OK && out && *out) {
        std::lock_guard lock(registry_mutex); builders.emplace(*out,std::make_shared<State>());
    }
    return result;
}
extern "C" __attribute__((visibility("default"))) aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder *builder) {
    static auto function=original<decltype(&AAudioStreamBuilder_delete)>("AAudioStreamBuilder_delete");
    auto result=function(builder);
    if(result==AAUDIO_OK) { std::lock_guard lock(registry_mutex); builders.erase(builder); }
    return result;
}
extern "C" __attribute__((visibility("default"))) void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder *builder,AAudioStream_dataCallback value,void *user) {
    static auto function=original<decltype(&AAudioStreamBuilder_setDataCallback)>("AAudioStreamBuilder_setDataCallback");
    auto state=builder_state(builder);
    if(state) { state->callback=value; state->user=user; }
    function(builder,value,user);
}
extern "C" __attribute__((visibility("default"))) void AAudioStreamBuilder_setDirection(AAudioStreamBuilder *builder,aaudio_direction_t direction) {
    static auto function=original<decltype(&AAudioStreamBuilder_setDirection)>("AAudioStreamBuilder_setDirection");
    if(auto state=builder_state(builder)) {
        state->direction=direction; state->virtual_microphone=direction==AAUDIO_DIRECTION_INPUT;
    }
    function(builder,direction==AAUDIO_DIRECTION_INPUT?AAUDIO_DIRECTION_OUTPUT:direction);
}
extern "C" __attribute__((visibility("default"))) aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder *builder,AAudioStream **out) {
    static auto function=original<decltype(&AAudioStreamBuilder_openStream)>("AAudioStreamBuilder_openStream");
    auto selected=builder_state(builder);
    std::shared_ptr<State> state;
    if(selected) {
        state=std::make_shared<State>(); state->callback=selected->callback; state->user=selected->user;
        state->direction=selected->direction; state->virtual_microphone=selected->virtual_microphone;
        auto set_callback=original<decltype(&AAudioStreamBuilder_setDataCallback)>("AAudioStreamBuilder_setDataCallback");
        set_callback(builder,state->virtual_microphone || state->callback?callback:nullptr,
                     state->virtual_microphone || state->callback?state.get():state->user);
        if(state->virtual_microphone) {
            original<decltype(&AAudioStreamBuilder_setDirection)>("AAudioStreamBuilder_setDirection")(builder,AAUDIO_DIRECTION_OUTPUT);
            original<decltype(&AAudioStreamBuilder_setDeviceId)>("AAudioStreamBuilder_setDeviceId")(builder,AAUDIO_UNSPECIFIED);
        }
    }
    auto result=function(builder,out);
    if(result==AAUDIO_OK && out && *out && state) {
        configure(*state,*out);
        if(state->virtual_microphone && (state->rate!=48000 || state->channels!=1 ||
                (state->format!=AAUDIO_FORMAT_PCM_FLOAT && state->format!=AAUDIO_FORMAT_PCM_I16))) {
            original<decltype(&AAudioStream_close)>("AAudioStream_close")(*out); *out=nullptr;
            return AAUDIO_ERROR_UNIMPLEMENTED;
        }
        { std::lock_guard lock(registry_mutex); streams.emplace(*out,state); }
        if(state->direction==AAUDIO_DIRECTION_OUTPUT) ++open_outputs;
        if(state->virtual_microphone) ++open_virtual_inputs;
        __android_log_print(ANDROID_LOG_INFO,"PocketXRAudio","Game AAudio output: direction=%d rate=%d channels=%d format=%d",
                            state->direction,state->rate,state->channels,state->format);
        if(state->virtual_microphone) __android_log_print(ANDROID_LOG_INFO,"PocketXRAudio",
            "Game microphone source: Quest PCM; phone microphone is not opened (callback=%d)",state->callback!=nullptr);
    }
    return result;
}
extern "C" __attribute__((visibility("default"))) aaudio_result_t AAudioStream_close(AAudioStream *stream) {
    static auto function=original<decltype(&AAudioStream_close)>("AAudioStream_close");
    auto state=stream_state(stream);
    if(state) stop_microphone(*state);
    auto result=function(stream);
    if(result==AAUDIO_OK) {
        std::lock_guard lock(registry_mutex);
        auto found=streams.find(stream);
        if(found!=streams.end()) {
            if(found->second->direction==AAUDIO_DIRECTION_OUTPUT) --open_outputs;
            if(found->second->virtual_microphone) --open_virtual_inputs;
            streams.erase(found);
        }
    }
    return result;
}
extern "C" __attribute__((visibility("default"))) aaudio_result_t AAudioStream_requestStart(AAudioStream *stream) {
    auto state=stream_state(stream);
    if(state && state->virtual_microphone && !state->microphone_started) {
        state->remote=remote_microphone();
        if(!state->remote.start || !state->remote.start()) return AAUDIO_ERROR_DISCONNECTED;
        state->microphone_started=true;
    }
    auto result=original<decltype(&AAudioStream_requestStart)>("AAudioStream_requestStart")(stream);
    if(result!=AAUDIO_OK && state) stop_microphone(*state);
    return result;
}
extern "C" __attribute__((visibility("default"))) aaudio_result_t AAudioStream_requestStop(AAudioStream *stream) {
    if(auto state=stream_state(stream)) stop_microphone(*state);
    return original<decltype(&AAudioStream_requestStop)>("AAudioStream_requestStop")(stream);
}
extern "C" __attribute__((visibility("default"))) aaudio_result_t AAudioStream_requestPause(AAudioStream *stream) {
    if(auto state=stream_state(stream)) stop_microphone(*state);
    return original<decltype(&AAudioStream_requestPause)>("AAudioStream_requestPause")(stream);
}
extern "C" __attribute__((visibility("default"))) aaudio_direction_t AAudioStream_getDirection(AAudioStream *stream) {
    if(auto state=stream_state(stream); state && state->virtual_microphone) return AAUDIO_DIRECTION_INPUT;
    return original<decltype(&AAudioStream_getDirection)>("AAudioStream_getDirection")(stream);
}
extern "C" __attribute__((visibility("default"))) int64_t AAudioStream_getFramesRead(AAudioStream *stream) {
    if(auto state=stream_state(stream); state && state->virtual_microphone) return state->delivered_frames;
    return original<decltype(&AAudioStream_getFramesRead)>("AAudioStream_getFramesRead")(stream);
}
extern "C" __attribute__((visibility("default"))) aaudio_result_t AAudioStream_read(AAudioStream *stream,void *audio,int32_t frames,int64_t timeout) {
    auto state=stream_state(stream);
    if(!state || !state->virtual_microphone)
        return original<decltype(&AAudioStream_read)>("AAudioStream_read")(stream,audio,frames,timeout);
    if(!audio) return AAUDIO_ERROR_NULL;
    if(frames<0) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
    if(state->callback || !state->microphone_started) return AAUDIO_ERROR_INVALID_STATE;
    auto deadline=std::chrono::steady_clock::now()+std::chrono::nanoseconds(std::max<int64_t>(0,timeout));
    std::size_t read=0,bytes=state->format==AAUDIO_FORMAT_PCM_FLOAT?sizeof(float):sizeof(std::int16_t);
    do {
        auto count=read_microphone(*state,static_cast<uint8_t *>(audio)+read*bytes,
                                  std::min<std::size_t>(4800,frames-read));
        read+=count;
        if(read==static_cast<std::size_t>(frames) || !timeout || !state->microphone_started) break;
        if(!count) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while(std::chrono::steady_clock::now()<deadline);
    state->delivered_frames+=read;
    return static_cast<aaudio_result_t>(read);
}
extern "C" __attribute__((visibility("default"))) aaudio_result_t AAudioStream_write(AAudioStream *stream,const void *audio,int32_t frames,int64_t timeout) {
    static auto function=original<decltype(&AAudioStream_write)>("AAudioStream_write");
    auto result=function(stream,audio,frames,timeout);
    if(result>0) {
        std::shared_ptr<State> state;
        { std::lock_guard lock(registry_mutex); auto found=streams.find(stream); if(found!=streams.end()) state=found->second; }
        if(state) publish(*state,audio,result);
    }
    return result;
}

extern "C" __attribute__((visibility("default"))) std::size_t pocketxr_aaudio_read_pcm16(std::int16_t *output,std::size_t capacity,int64_t *timestamp) {
    if(!output || !timestamp) return 0;
    std::lock_guard lock(queue_mutex);
    auto time=now_ns();
    while(queued && time-queue[head].time>100'000'000) {
        dropped_frames+=queue[head].count/2; head=(head+1)%queue.size(); --queued;
    }
    if(!queued || capacity<queue[head].count) return 0;
    auto &packet=queue[head];
    std::memcpy(output,packet.samples.data(),packet.count*sizeof(std::int16_t));
    *timestamp=packet.time; auto count=packet.count;
    head=(head+1)%queue.size(); --queued; return count;
}
extern "C" __attribute__((visibility("default"))) void pocketxr_aaudio_statistics(char *output,std::size_t capacity) {
    if(!output || !capacity) return;
    std::snprintf(output,capacity,
        "{\"source\":\"game_aaudio\",\"sample_rate\":48000,\"channels\":2,\"captured_frames\":%llu,"
        "\"nonzero_samples\":%llu,\"peak_pcm16\":%d,\"dropped_frames\":%llu,\"unsupported_frames\":%llu,\"open_output_streams\":%d,"
        "\"microphone_source\":\"quest_stream\",\"virtual_input_streams\":%d,\"quest_microphone_frames\":%llu}",
        static_cast<unsigned long long>(captured_frames.load()),static_cast<unsigned long long>(nonzero_samples.load()),peak.load(),
        static_cast<unsigned long long>(dropped_frames.load()),static_cast<unsigned long long>(unsupported_frames.load()),open_outputs.load(),
        open_virtual_inputs.load(),static_cast<unsigned long long>(quest_microphone_frames.load()));
}
