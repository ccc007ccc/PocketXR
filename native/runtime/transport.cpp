// SPDX-License-Identifier: GPL-3.0-or-later
#include "transport.h"
#include "game_foveation.h"
#include "auto_bitrate.h"
#include "audio.h"
#include "phone_panel.h"
#include "preview.h"
#include "profile.h"
#include "spaces.h"
#include "stream_backend.h"
#include "encoder_selection.h"
#include "xrt/xrt_instance.h"
#include "util/comp_layer_accum.h"
#include "math/m_api.h"
#include <jni.h>
#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <thread>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <stdexcept>
#include <unistd.h>

namespace {
std::mutex stream_mutex;
std::mutex sample_mutex;
std::atomic<uint64_t> encoded_frames{},encoded_bytes{},encode_time_us{};
std::atomic<uint64_t> app_deliveries{},fresh_projections{},reused_projections{};
std::atomic<uint64_t> swap_peak_ns{},fence_peak_ns{},skipped_frames{};
std::atomic<uint64_t> broker_replies{};
std::atomic<int> encoder_target{},rejected_target{},active_encoder{};
std::atomic<bool> video_rejected{};
std::atomic<uint64_t> source_extent{};
std::jthread telemetry;
std::condition_variable_any telemetry_wake;
std::mutex telemetry_mutex;
std::shared_ptr<PocketXRStreamBackend> stream;
// Unity probes VrApi, destroys its no-frame instance, and immediately
// initializes again. Hand off only a ready, unused WiVRn connection. The
// Activity, preview, audio and telemetry remain instance-scoped.
std::shared_ptr<PocketXRStreamBackend> probe;
struct ProbeConfig {
    PocketXRBackendConfig backend;
    int protocol, deadzone, scale, video_codec, encoder_backend;
    bool operator==(const ProbeConfig &) const = default;
};
ProbeConfig probe_config{};
std::jthread probe_timeout;
std::atomic<bool> submitted_video{};
std::shared_ptr<PocketXRStreamBackend> current_stream() { std::lock_guard lock(stream_mutex); return stream; }
// Keep runtime broker calls off the codec and tracking threads.
void start_telemetry(const xrt_instance_info *info,const std::shared_ptr<PocketXRStreamBackend>& backend) {
    auto vm=reinterpret_cast<JavaVM *>(info->platform_info.vm);
    JNIEnv *env=nullptr;
    if(!vm || vm->GetEnv(reinterpret_cast<void **>(&env),JNI_VERSION_1_6)!=JNI_OK) return;
    auto context=env->NewGlobalRef(reinterpret_cast<jobject>(info->platform_info.context));
    if(!context) return;
    auto initial=pocketxr_current_profile();
    auto panel=pocketxr_create_panel(env,context,backend->pin(),initial.backend);
    encoded_frames=0;encoded_bytes=0;encode_time_us=0;
    app_deliveries=0;fresh_projections=0;reused_projections=0;
    skipped_frames=0;swap_peak_ns=0;fence_peak_ns=0;
    video_rejected=false;
    source_extent=0;
    telemetry=std::jthread([vm,context,backend,panel,initial,mode=initial.phone_preview](std::stop_token token) mutable {
        using namespace std::chrono;
        JNIEnv *jni=nullptr;
        if(vm->AttachCurrentThread(&jni,nullptr)!=JNI_OK) return;
        auto type=jni->GetObjectClass(context);
        auto resolver=jni->CallObjectMethod(context,jni->GetMethodID(type,"getContentResolver","()Landroid/content/ContentResolver;"));
        auto uri_type=jni->FindClass("android/net/Uri");
        auto bundle=jni->FindClass("android/os/Bundle");
        auto uri=jni->CallStaticObjectMethod(uri_type,jni->GetStaticMethodID(uri_type,"parse","(Ljava/lang/String;)Landroid/net/Uri;"),
            jni->NewStringUTF("content://org.khronos.openxr.runtime_broker"));
        auto method=jni->NewStringUTF("session_sample");
        auto call=jni->GetMethodID(jni->GetObjectClass(resolver),"call",
            "(Landroid/net/Uri;Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;");
        auto ctor=jni->GetMethodID(bundle,"<init>","()V");
        auto put=jni->GetMethodID(bundle,"putInt","(Ljava/lang/String;I)V");
        auto get=jni->GetMethodID(bundle,"getInt","(Ljava/lang/String;I)I");
        // Stable keys are local to this attached telemetry thread, never the render path.
        auto get_bytes=jni->GetMethodID(bundle,"getByteArray","(Ljava/lang/String;)[B");
        auto notification=jni->NewStringUTF("phone_notification");
        auto bitrate=jni->NewStringUTF("total_bitrate_mbps");
        auto preview=jni->NewStringUTF("phone_preview");
        auto last=steady_clock::now();
        pocketxr_take_preview_statistics();
        auto refresh_panel=[&](int requested) {
            if(pocketxr_update_panel(jni,panel,requested)) return;
            // A newly posted SurfaceView is initially empty. Recheck only the
            // local view, without waiting another telemetry period or calling Binder.
            for(auto delay:{16,32,64,128}) {
                std::unique_lock lock(telemetry_mutex);
                telemetry_wake.wait_for(lock,token,milliseconds(delay),[]{return false;});
                lock.unlock();
                if(token.stop_requested() || !backend->connected() || pocketxr_update_panel(jni,panel,requested)) break;
            }
        };
        refresh_panel(backend->connected()?mode:-1);
        bool sent=false;
        uint64_t generation=0;
        PocketXRStreamMetrics previous{};
        pocketxr::AutoBitrate rate;
        while(!jni->ExceptionCheck() && call && ctor && put && get) {
            std::unique_lock lock(telemetry_mutex);
            telemetry_wake.wait_until(lock,token,last+seconds(1),[]{return false;});
            lock.unlock();
            auto now=steady_clock::now();
            auto ns=duration_cast<nanoseconds>(now-last).count();last=now;
            if(ns<=0 && !token.stop_requested()) continue;
            auto frames=encoded_frames.exchange(0),bytes=encoded_bytes.exchange(0),us=encode_time_us.exchange(0);
            auto delivered=app_deliveries.exchange(0);
            auto fresh=fresh_projections.exchange(0),reused=reused_projections.exchange(0);
            auto swap=swap_peak_ns.exchange(0),fence=fence_peak_ns.exchange(0),skipped=skipped_frames.exchange(0);
            auto phone=pocketxr_take_preview_statistics();
            bool active=!token.stop_requested() && backend->connected();
            if(active || sent) {
                if(jni->PushLocalFrame(112)!=JNI_OK) break;
                auto data=jni->NewObject(bundle,ctor);
                PocketXRStreamMetrics current_metrics{};
                bool continuous=false;
                auto write=[&](const char *key,int value){jni->CallVoidMethod(data,put,jni->NewStringUTF(key),value);};
                int measured_kbps=0;
                if(active) {
                    auto p=pocketxr_current_profile();
                    measured_kbps=std::lround(bytes*8.0e6/ns);
                    write("width",p.eye_width);write("height",p.eye_height);write("hz",p.refresh_hz);
                    write("fps",std::lround(frames*1.0e9/ns));write("kbps",measured_kbps);
                    write("encode_us",frames?us/frames:0);
                    write("app_fps",std::lround(delivered*1.0e9/ns));
                    write("fresh_fps",std::lround(fresh*1.0e9/ns));
                    write("reuse_fps",std::lround(reused*1.0e9/ns));
                    write("active_codec",bit(backend->video_encoder().codec));
                    write("active_encoder",active_encoder.load());
                    write("requested_encoder",p.encoder_backend);
                    write("game_foveation",p.game_foveation);
                    const int focus=pocketxr_game_foveation_status();
                    write("active_game_foveation",std::max(0,focus));
                    write("game_foveation_blocked",std::max(0,-focus));
                    write("live_controls",1);write("video_rejected",video_rejected.load());
                    write("render_width",p.render_width);write("render_height",p.render_height);
                    const auto src=source_extent.load(std::memory_order_relaxed);
                    write("source_width",int(src>>32));write("source_height",int(src&0xffffffffu));
                    write("render_scale_percent",p.render_scale_percent);
                    write("stream_limit_percent",p.stream_limit_percent);
                    write("video_queue",p.video_queue);write("keyframe_seconds",p.keyframe_seconds);
                    write("stick_deadzone",p.stick_deadzone);write("haptic_percent",p.haptic_percent);
                    write("game_audio",p.game_audio);write("headset_mic",p.headset_mic);
                    write("initial_audio",initial.game_audio);write("initial_mic",initial.headset_mic);
                    write("encoder_target",encoder_target.load());
                    write("rejected_target",rejected_target.load());
                    write("preview_mode",phone.mode);
                    write("preview_fps",std::lround(phone.frames*1.0e9/ns));
                    write("preview_limit",phone.limit);
                    const auto current=backend->generation();
                    auto m=backend->metrics();
                    current_metrics=m;
                    const bool same=sent && generation==current;
                    continuous=same;
                    write("auto_bitrate_cap",p.auto_bitrate_cap);
                    write("auto_bitrate_goal",p.auto_bitrate_goal);
                    if(!same) previous={};
                    const bool feedback=m.feedback_packets>previous.feedback_packets;
                    int client_fps=-1;
                    if(feedback && backend->video_layout()==PocketXRVideoLayout::IndependentEyes) {
                        if(same && m.stereo_displays && m.stereo_displays>=previous.stereo_displays)
                            client_fps=std::lround((m.stereo_displays-previous.stereo_displays)*1.0e9/ns);
                    } else if(feedback && m.frame_interval_ns) {
                        client_fps=std::lround(1.0e9/m.frame_interval_ns);
                    }
                    generation=current;
                    auto micros=[](uint64_t ns) {
                        return static_cast<int>(std::min<uint64_t>(ns/1000,INT32_MAX));
                    };
                    auto count=[](uint64_t value) {
                        return static_cast<int>(std::min<uint64_t>(value,INT32_MAX));
                    };
                    write("video_drops",count(m.queue_drops));
                    write("input_skips",count(skipped));
                    write("swap_peak_us",micros(swap));
                    write("fence_peak_us",micros(fence));
                    write("queue_us",micros(m.queue_ns));
                    write("send_us",micros(m.send_ns));
                    write("queue_depth",count(m.queue_depth));
                    write("loss_events",count(m.loss_events));
                    write("network_us",feedback?micros(m.network_ns):0);
                    write("decode_us",feedback?micros(m.decode_ns):0);
                    write("decoder_queue_us",feedback?micros(m.decoder_queue_ns):0);
                    write("pipeline_us",feedback?micros(m.pipeline_ns):0);
                    write("client_fps",client_fps);
                    write("rtt_us",micros(m.rtt_ns));
                }
                auto reply=jni->CallObjectMethod(resolver,call,uri,method,jni->NewStringUTF(active?backend->name().c_str():""),data);
                if(active && reply && !jni->ExceptionCheck()) {
                    broker_replies.fetch_add(1,std::memory_order_relaxed);
                    auto read=[&](const char *key,int fallback) {
                        if(jni->ExceptionCheck()) return fallback;
                        return jni->CallIntMethod(reply,get,jni->NewStringUTF(key),fallback);
                    };
                    auto p=pocketxr_current_profile();
                    p.total_bitrate_mbps=jni->CallIntMethod(reply,get,bitrate,p.total_bitrate_mbps);
                    p.phone_preview=jni->CallIntMethod(reply,get,preview,mode);
                    p.game_foveation=read("game_foveation",p.game_foveation);
                    p.video_queue=read("video_queue",p.video_queue);
                    p.haptic_percent=read("haptic_percent",p.haptic_percent);
                    p.stick_deadzone=read("stick_deadzone",p.stick_deadzone);
                    p.game_audio=read("game_audio",p.game_audio);
                    p.headset_mic=read("headset_mic",p.headset_mic);
                    p.keyframe_seconds=read("keyframe_seconds",p.keyframe_seconds);
                    const bool wivrn=backend->video_layout()==PocketXRVideoLayout::IndependentEyes;
                    if(wivrn) {
                        p.stream_limit_percent=read("stream_limit_percent",p.stream_limit_percent);
                        p.refresh_hz=read("refresh_hz",p.refresh_hz);
                        p.video_codec=read("video_codec",p.video_codec);
                        p.encoder_backend=read("encoder_backend",p.encoder_backend);
                    } else {
                        // Packed protocols negotiate audio channels at connect time.
                        if(!initial.game_audio) p.game_audio=0;
                        if(!initial.headset_mic) p.headset_mic=0;
                    }
                    if(!jni->ExceptionCheck() && backend->connected() && generation==backend->generation()) {
                        if (auto payload=static_cast<jbyteArray>(jni->CallObjectMethod(reply,get_bytes,notification))) {
                            auto length=jni->GetArrayLength(payload);
                            if (length>0 && length<=32768) {
                                std::string message(length,'\0');
                                jni->GetByteArrayRegion(payload,0,length,reinterpret_cast<jbyte *>(message.data()));
                                if (!jni->ExceptionCheck()) backend->notification(std::move(message));
                            }
                        }
                        const bool automatic=read("auto_bitrate",p.auto_bitrate_cap?1:0)==1;
                        p.auto_bitrate_cap=automatic?std::clamp(read("bitrate_cap_mbps",200),10,200):0;
                        p.auto_bitrate_goal=std::clamp(read("bitrate_goal_mbps",100),10,automatic?p.auto_bitrate_cap:200);
                        p.total_bitrate_mbps=rate.update(p.auto_bitrate_cap,p.auto_bitrate_goal,p.total_bitrate_mbps,
                            p.refresh_hz,wivrn?2u:1u,ns,previous,current_metrics,continuous,
                            rejected_target.load(),encoder_target.load(),measured_kbps);
                        pocketxr::update_live(p);
                        const auto live=pocketxr_current_profile();
                        mode=live.phone_preview;
                        backend->set_video_queue(live.video_queue);
                        backend->enable_audio(live.game_audio,live.headset_mic);
                        pocketxr_audio_settings(live.game_audio,live.headset_mic);
                    }
                }
                if(jni->ExceptionCheck()) jni->ExceptionClear();
                jni->PopLocalFrame(nullptr);
                previous=current_metrics;
                sent=active;
            }
            if(token.stop_requested()) break;
            refresh_panel(active?mode:-1);
        }
        if(jni->ExceptionCheck()) jni->ExceptionClear();
        pocketxr_update_panel(jni,panel,0);
        if(panel) jni->DeleteGlobalRef(panel);
        jni->DeleteGlobalRef(context);
        vm->DetachCurrentThread();
    });
}
xrt_pose pose(const XrPosef &p) {
    return {{p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w},
            {p.position.x,p.position.y,p.position.z}};
}
XrPosef pose(const xrt_pose &p) {
    return {{p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w},
            {p.position.x,p.position.y,p.position.z}};
}
xrt_space_relation relation(const PocketXRPose &p) {
    xrt_space_relation result{}; result.pose=pose(p.pose);
    result.linear_velocity={p.linear_velocity.x,p.linear_velocity.y,p.linear_velocity.z};
    result.angular_velocity={p.angular_velocity.x,p.angular_velocity.y,p.angular_velocity.z};
    uint32_t flags=0;
    if(p.flags&(1u<<0)) flags|=XRT_SPACE_RELATION_ORIENTATION_VALID_BIT;
    if(p.flags&(1u<<1)) flags|=XRT_SPACE_RELATION_POSITION_VALID_BIT;
    if(p.flags&(1u<<2)) flags|=XRT_SPACE_RELATION_ORIENTATION_TRACKED_BIT;
    if(p.flags&(1u<<3)) flags|=XRT_SPACE_RELATION_POSITION_TRACKED_BIT;
    if(p.flags&(1u<<4)) flags|=XRT_SPACE_RELATION_LINEAR_VELOCITY_VALID_BIT;
    if(p.flags&(1u<<5)) flags|=XRT_SPACE_RELATION_ANGULAR_VELOCITY_VALID_BIT;
    result.relation_flags=static_cast<xrt_space_relation_flags>(flags); return result;
}
void tracking(const PocketXRTracking &packet) {
    std::lock_guard lock(sample_mutex);
    pocketxr_tracking state{}; pocketxr_get_tracking(&state);
    state.timestamp_ns=packet.timestamp_ns; state.source_timestamp_ns=packet.source_timestamp_ns;
    state.head=relation(packet.head);
    for(int eye=0;eye<2;++eye) {
        state.grip[eye]=relation(packet.grip[eye]); state.aim[eye]=relation(packet.aim[eye]);
        state.eyes[eye]=pose(packet.eyes[eye]);
        const auto &f=packet.fov[eye]; state.fov[eye]={f.angleLeft,f.angleRight,f.angleUp,f.angleDown};
    }
    state.connected=(state.head.relation_flags&XRT_SPACE_RELATION_ORIENTATION_VALID_BIT)!=0;
    pocketxr_update_tracking(&state);
}
void inputs(std::span<const PocketXRInput> packet,float deadzone) {
    std::lock_guard lock(sample_mutex);
    pocketxr_tracking state{}; pocketxr_get_tracking(&state);
    for(const auto &v:packet) {
        if(!std::isfinite(v.value)) continue;
        state.input_timestamp_ns=std::max(state.input_timestamp_ns,v.timestamp_ns);
        const float analog=std::clamp(v.value,0.f,1.f);
        const float axis=std::copysign(std::clamp((std::abs(v.value)-deadzone)/(1.f-deadzone),0.f,1.f),v.value);
        const bool button=v.value>0.5f;
        switch(v.id) {
        case PocketXRInputId::LeftTrigger: state.trigger[0]=analog; break;
        case PocketXRInputId::RightTrigger: state.trigger[1]=analog; break;
        case PocketXRInputId::LeftSqueeze: state.squeeze[0]=analog; break;
        case PocketXRInputId::RightSqueeze: state.squeeze[1]=analog; break;
        case PocketXRInputId::LeftStickX: state.stick[0].x=axis; break;
        case PocketXRInputId::LeftStickY: state.stick[0].y=axis; break;
        case PocketXRInputId::RightStickX: state.stick[1].x=axis; break;
        case PocketXRInputId::RightStickY: state.stick[1].y=axis; break;
        case PocketXRInputId::LeftStickClick: state.stick_click[0]=button; break;
        case PocketXRInputId::RightStickClick: state.stick_click[1]=button; break;
        case PocketXRInputId::A: state.a=button; break;
        case PocketXRInputId::B: state.b=button; break;
        case PocketXRInputId::X: state.x=button; break;
        case PocketXRInputId::Y: state.y=button; break;
        case PocketXRInputId::Menu: state.menu=button; break;
        default: break;
        }
    }
    pocketxr_update_tracking(&state);
}
std::string files_directory(const xrt_instance_info *info) {
    if(!info || !info->platform_info.vm || !info->platform_info.context) throw std::runtime_error("No Android context for stream state");
    auto *vm=reinterpret_cast<JavaVM*>(info->platform_info.vm);
    auto context=reinterpret_cast<jobject>(info->platform_info.context);
    JNIEnv *env=nullptr;
    if(vm->GetEnv(reinterpret_cast<void**>(&env),JNI_VERSION_1_6)!=JNI_OK) throw std::runtime_error("Runtime thread is not attached to Java");
    jclass clazz=env->GetObjectClass(context);
    jmethodID get_files=env->GetMethodID(clazz,"getFilesDir","()Ljava/io/File;");
    jobject file=get_files ? env->CallObjectMethod(context,get_files) : nullptr;
    env->DeleteLocalRef(clazz);
    if(env->ExceptionCheck() || !file) { env->ExceptionClear(); throw std::runtime_error("Cannot get Android files directory"); }
    clazz=env->GetObjectClass(file);
    jmethodID get_path=env->GetMethodID(clazz,"getAbsolutePath","()Ljava/lang/String;");
    auto path=get_path ? static_cast<jstring>(env->CallObjectMethod(file,get_path)) : nullptr;
    env->DeleteLocalRef(clazz); env->DeleteLocalRef(file);
    if(env->ExceptionCheck() || !path) { env->ExceptionClear(); throw std::runtime_error("Cannot get stream state path"); }
    const char *chars=env->GetStringUTFChars(path,nullptr);
    if(!chars) { env->DeleteLocalRef(path); throw std::runtime_error("Cannot read stream state path"); }
    std::string result=chars; env->ReleaseStringUTFChars(path,chars); env->DeleteLocalRef(path); return result;
}
}

bool pocketxr_change_stream(const pocketxr::VideoEncoder &encoder,int width,int height,int hz) {
    auto active=current_stream();
    return active && active->connected() && active->reconfigure_video(encoder,width,height,hz);
}
void pocketxr_note_source(int width,int height) {
    source_extent.store(uint64_t(uint32_t(width))<<32 | uint32_t(height),std::memory_order_relaxed);
}
void pocketxr_video_rejected(bool rejected) { video_rejected=rejected; }
void pocketxr_encoder_backend(int backend) { active_encoder=backend; }
void pocketxr_encoder_bitrate(int active,int rejected) {
    encoder_target=active;
    rejected_target=rejected;
}
void pocketxr_note_skipped_frame() { skipped_frames.fetch_add(1,std::memory_order_relaxed); }
uint64_t pocketxr_broker_replies() { return broker_replies.load(std::memory_order_relaxed); }
void pocketxr_finish_probe(bool resume) {
    if(probe_timeout.joinable()) {
        probe_timeout.request_stop();
        probe_timeout.join();
    }
    if(!resume && probe) { probe->stop(); probe.reset(); }
    if(!probe) probe_config={};
}
void pocketxr_note_submit(int64_t swap_ns,int64_t fence_wait_ns) {
    auto peak=[](auto &value,uint64_t ns) {
        auto old=value.load(std::memory_order_relaxed);
        while(old<ns && !value.compare_exchange_weak(old,ns,std::memory_order_relaxed)) {}
    };
    peak(swap_peak_ns,swap_ns);
    peak(fence_peak_ns,fence_wait_ns);
}
void pocketxr_start_stream(const xrt_instance_info *info) {
    PocketXRBackendCallbacks callbacks;
    auto profile=pocketxr_current_profile();
    callbacks.configure_video=[](uint16_t &width,uint16_t &height,float &hz,auto &info) {
        pocketxr_stream_profile resolved{};
        if(!pocketxr_profile_headset(info.eye_width,info.eye_height,info.model.c_str(),info.wivrn_decoders,&resolved))
            throw std::runtime_error("Unsupported headset resolution/profile");
        width=resolved.eye_width; height=resolved.eye_height; hz=resolved.refresh_hz;
        info.encoder=pocketxr::select_encoder(width,height,resolved.video_codec,info.wivrn_decoders);
    };
    callbacks.commit_video=[](const auto &info) {
        pocketxr_profile_headset(info.eye_width,info.eye_height,info.model.c_str(),info.wivrn_decoders,nullptr);
    };
    callbacks.tracking=tracking;
    callbacks.inputs=[](auto packet){inputs(packet,pocketxr_current_profile().stick_deadzone/100.f);};
    callbacks.recenter=pocketxr_recenter_spaces;
    callbacks.connection=[](bool connected) {
        if(!connected) { std::lock_guard lock(sample_mutex); pocketxr_tracking state{}; pocketxr_update_tracking(&state); }
        pocketxr_notify_connection(connected);
        pocketxr_audio_connection(connected);
    };
    callbacks.microphone=pocketxr_audio_microphone;
    const char *pin=std::getenv("POCKETXR_PAIRING_PIN");
    std::shared_ptr<PocketXRStreamBackend> created;
    PocketXRBackendConfig config;
    config.state_directory=files_directory(info)+"/pocketxr-stream-state";
    config.journal_directory=pocketxr_capture_directory();
    config.headset_address=profile.headset_address;
    config.headset_model=profile.headset_model;
    config.video_queue=profile.video_queue;config.transport_tcp=profile.transport_tcp;
    config.game_audio=profile.game_audio;config.headset_mic=profile.headset_mic;
    config.eye_width=profile.eye_width;config.eye_height=profile.eye_height;config.refresh_hz=profile.refresh_hz;
    config.total_bitrate_mbps=profile.total_bitrate_mbps;config.pairing_pin=pin?pin:"";
    ProbeConfig current_config{config,profile.backend,profile.stick_deadzone,profile.render_scale_percent,profile.video_codec,profile.encoder_backend};
    if(probe && probe->connected() && probe->video_layout()==PocketXRVideoLayout::IndependentEyes && current_config==probe_config) {
        created=std::move(probe);
        __android_log_print(ANDROID_LOG_INFO,"PocketXRStream","Reused initial VrApi probe connection");
    } else {
        pocketxr_finish_probe(false);
        created=pocketxr_create_backend(static_cast<PocketXRProtocol>(profile.backend),config,std::move(callbacks));
    }
    submitted_video=false;
    // A custom diagnostic PIN is never retained for handoff.
    probe_config=config.pairing_pin.empty() ? std::move(current_config) : ProbeConfig{};
    pocketxr_start_audio(info,created);
    start_telemetry(info,created);
    auto directory=pocketxr_capture_directory();
    if (directory.empty()) {
        if (auto path=std::getenv("POCKETXR_SCENE_INFO_DIR")) directory=path;
    }
    if(!directory.empty()) {
        std::filesystem::create_directories(directory);
        std::ofstream record(directory+"/stream-info.json");
        const char *requested[]={"wivrn","alvr","alxr","auto","pocketxr"};
        record<<"{\"requested_backend\":"<<std::quoted(requested[profile.backend])
            <<",\"wivrn_port\":9757,\"alvr_control_port\":9943,\"alvr_stream_port\":9944,\"pairing_pin\":"
            <<std::quoted(created->pin())<<",\"headset_address\":"<<std::quoted(config.headset_address)
            <<",\"automatic_discovery\":"<<(profile.backend>=1 && profile.backend<=3 && config.headset_address.empty()?"true":"false")<<"}\n";
    }
    std::lock_guard lock(stream_mutex); stream=std::move(created);
}
void pocketxr_stop_stream(bool allow_probe_handoff) {
    if(telemetry.joinable()) {telemetry.request_stop();telemetry.join();}
    std::shared_ptr<PocketXRStreamBackend> old;
    { std::lock_guard lock(stream_mutex); old=std::move(stream); }
    pocketxr_stop_audio();
    if(allow_probe_handoff && old && !submitted_video && !probe_config.backend.state_directory.empty() &&
       old->connected() && old->video_layout()==PocketXRVideoLayout::IndependentEyes) {
        probe=std::move(old);
        try {
            probe_timeout=std::jthread([](std::stop_token token) {
                std::mutex mutex;
                std::condition_variable_any wake;
                std::unique_lock lock(mutex);
                wake.wait_for(lock,token,std::chrono::milliseconds(500),[]{return false;});
                // The next instance joins this thread before inspecting probe.
                if(!token.stop_requested()) {probe->stop();probe.reset();probe_config={};}
            });
            return;
        } catch(...) { old=std::move(probe); }
    }
    probe_config={};
    if(old) old->stop();
    auto directory=pocketxr_capture_directory();
    if(!directory.empty()) {
        if(old) { std::ofstream summary(directory+"/transport-summary.json"); summary<<old->statistics()<<'\n'; }
        std::ofstream audio(directory+"/audio-summary.json"); audio<<pocketxr_audio_statistics()<<'\n';
        std::ofstream spaces(directory+"/space-summary.json"); spaces<<pocketxr_space_statistics()<<'\n';
    }
}
bool pocketxr_stream_frame(int index,const comp_layer_accum &layers,const pocketxr_tracking &state) {
    auto transport=current_stream(); if(!transport) return false;
    PocketXRFrameViews views{}; views.display_time_ns=layers.data.display_time_ns;
    const comp_layer *projection=nullptr;
    for(uint32_t i=0;i<layers.layer_count;++i)
        if(layers.layers[i].data.type==XRT_LAYER_PROJECTION || layers.layers[i].data.type==XRT_LAYER_PROJECTION_DEPTH) { projection=&layers.layers[i]; break; }
    const auto profile=pocketxr_current_profile();
    views.eye_width=profile.eye_width;views.eye_height=profile.eye_height;
    for(int eye=0;eye<2;++eye) {
        xrt_pose p{}; xrt_fov f{};
        if(projection) {
            auto &v=projection->data.type==XRT_LAYER_PROJECTION ? projection->data.proj.v[eye] : projection->data.depth.v[eye];
            p=v.pose; f=v.fov; views.display_time_ns=projection->data.timestamp;
            if(projection->data.flags & XRT_LAYER_COMPOSITION_VIEW_SPACE_BIT)
                math_pose_transform(&state.head.pose,&v.pose,&p);
        } else { math_pose_transform(&state.head.pose,&state.eyes[eye],&p); f=state.fov[eye]; }
        views.pose[eye]=pose(p); views.fov[eye]={f.angle_left,f.angle_right,f.angle_up,f.angle_down};
    }
    views.source_timestamp_ns=pocketxr_tracking_source_for_time(views.display_time_ns);
    // WiVRn schedules the composited pair, including any quad updates or
    // heartbeat. Keep the original projection's tracking key for ALVR.
    views.display_time_ns=layers.data.display_time_ns;
    submitted_video=true;
    return transport->begin_frame(index,views);
}
extern "C" void pocketxr_note_app_delivery() {
    app_deliveries.fetch_add(1,std::memory_order_relaxed);
}
void pocketxr_note_projection(bool fresh) {
    (fresh ? fresh_projections : reused_projections).fetch_add(1, std::memory_order_relaxed);
}
void pocketxr_stream_encoded(const PocketXRCodecPacket &packet) {
    if(auto transport=current_stream()) {
        if(packet.frame>=0 && !(packet.flags&2)) {
            encoded_bytes.fetch_add(packet.bytes,std::memory_order_relaxed);
            if(packet.eye==0) {
                encoded_frames.fetch_add(1,std::memory_order_relaxed);
                encode_time_us.fetch_add(std::max<int64_t>(0,packet.encode_end_ns-packet.encode_begin_ns)/1000,std::memory_order_relaxed);
            }
        }
        transport->encoded(packet);
    }
}
uint64_t pocketxr_stream_generation() { auto transport=current_stream(); return transport ? transport->generation() : 0; }
xrt_result_t pocketxr_stream_haptic(int hand,int64_t duration,float frequency,float amplitude) {
    auto gain=pocketxr_current_profile().haptic_percent;
    if(!gain) return XRT_SUCCESS;
    amplitude*=gain/100.f;
    auto transport=current_stream();
    return transport && transport->haptic(hand,duration,frequency,amplitude) ? XRT_SUCCESS : XRT_ERROR_INPUT_UNSUPPORTED;
}

bool pocketxr_stream_connected() {auto value=current_stream();return value && value->connected();}
PocketXRVideoLayout pocketxr_stream_layout() {auto value=current_stream();return value?value->video_layout():PocketXRVideoLayout::IndependentEyes;}
pocketxr::VideoEncoder pocketxr_video_encoder() {
    auto transport=current_stream();
    return transport ? transport->video_encoder() : pocketxr::VideoEncoder{};
}
std::string pocketxr_stream_name() {auto value=current_stream();return value?value->name():"offline";}
unsigned pocketxr_stream_keyframe_requested() {auto value=current_stream();return value ? value->take_keyframe_request() : 0;}
