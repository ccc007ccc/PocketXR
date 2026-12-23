// SPDX-License-Identifier: GPL-3.0-or-later
#include "stream_backend.h"
#include "stream_transport.h"
#include "runtime/link_quality.h"
#include "alvr/bridge.h"
#include <android/log.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace {
// The WiVRn wire format orders velocity validity before pose tracking.
// PocketXRPose uses the opposite order for both head and controller poses.
constexpr uint32_t pose_flags(uint8_t wire) {
    using namespace wivrn::from_headset;
    return ((wire & orientation_valid) ? 1u : 0u) |
           ((wire & position_valid) ? 2u : 0u) |
           ((wire & orientation_tracked) ? 4u : 0u) |
           ((wire & position_tracked) ? 8u : 0u) |
           ((wire & linear_velocity_valid) ? 16u : 0u) |
           ((wire & angular_velocity_valid) ? 32u : 0u);
}
static_assert(pose_flags(wivrn::from_headset::orientation_tracked | wivrn::from_headset::position_tracked)==12);
static_assert(pose_flags(wivrn::from_headset::linear_velocity_valid | wivrn::from_headset::angular_velocity_valid)==48);
class WiVRnBackend final : public PocketXRStreamBackend {
    std::unique_ptr<PocketXRStream> stream;
    static PocketXRPose convert(const wivrn::from_headset::tracking::pose &p) {
        return {p.pose,p.linear_velocity,p.angular_velocity,pose_flags(p.flags)};
    }
public:
    WiVRnBackend(const PocketXRBackendConfig &config,PocketXRBackendCallbacks observer,PocketXRProtocol mode) {
        PocketXRRemoteCallbacks cb;
        using Receivers=PocketXRRemoteCallbacks::Receivers;
        cb.receivers=mode==PocketXRProtocol::Auto ? Receivers::Both :
            mode==PocketXRProtocol::PocketXR ? Receivers::PocketXR : Receivers::WiVRn;
        cb.eye_width=config.eye_width; cb.eye_height=config.eye_height; cb.refresh_hz=config.refresh_hz;
        cb.journal_directory=config.journal_directory; cb.speaker=config.game_audio;cb.video_queue=config.video_queue;
        cb.connection=observer.connection; cb.recenter=observer.recenter;
        cb.tracking=[observer](const auto &packet,int64_t offset) {
            PocketXRTracking state; state.timestamp_ns=packet.timestamp-offset; state.source_timestamp_ns=packet.timestamp;
            for(const auto &p:packet.device_poses) switch(p.device) {
                case wivrn::device_id::HEAD: state.head=convert(p); break;
                case wivrn::device_id::LEFT_GRIP: state.grip[0]=convert(p); break;
                case wivrn::device_id::RIGHT_GRIP: state.grip[1]=convert(p); break;
                case wivrn::device_id::LEFT_AIM: state.aim[0]=convert(p); break;
                case wivrn::device_id::RIGHT_AIM: state.aim[1]=convert(p); break;
                default: break;
            }
            for(int eye=0;eye<2;++eye) { state.eyes[eye]=packet.views[eye].pose; state.fov[eye]=packet.views[eye].fov; }
            if(observer.tracking) observer.tracking(state);
        };
        cb.inputs=[observer](const auto &packet,int64_t offset) {
            static const std::pair<wivrn::device_id,PocketXRInputId> ids[]={
                {wivrn::device_id::LEFT_TRIGGER_VALUE,PocketXRInputId::LeftTrigger},{wivrn::device_id::RIGHT_TRIGGER_VALUE,PocketXRInputId::RightTrigger},
                {wivrn::device_id::LEFT_SQUEEZE_VALUE,PocketXRInputId::LeftSqueeze},{wivrn::device_id::RIGHT_SQUEEZE_VALUE,PocketXRInputId::RightSqueeze},
                {wivrn::device_id::LEFT_THUMBSTICK_X,PocketXRInputId::LeftStickX},{wivrn::device_id::LEFT_THUMBSTICK_Y,PocketXRInputId::LeftStickY},
                {wivrn::device_id::RIGHT_THUMBSTICK_X,PocketXRInputId::RightStickX},{wivrn::device_id::RIGHT_THUMBSTICK_Y,PocketXRInputId::RightStickY},
                {wivrn::device_id::LEFT_THUMBSTICK_CLICK,PocketXRInputId::LeftStickClick},{wivrn::device_id::RIGHT_THUMBSTICK_CLICK,PocketXRInputId::RightStickClick},
                {wivrn::device_id::A_CLICK,PocketXRInputId::A},{wivrn::device_id::B_CLICK,PocketXRInputId::B},
                {wivrn::device_id::LEFT_X_CLICK,PocketXRInputId::X},{wivrn::device_id::LEFT_Y_CLICK,PocketXRInputId::Y},{wivrn::device_id::LEFT_MENU_CLICK,PocketXRInputId::Menu}};
            std::vector<PocketXRInput> values;
            for(const auto &value:packet.values) for(auto [wire,id]:ids) if(value.id==wire) values.push_back({id,value.value,value.last_change_time-offset});
            if(observer.inputs) observer.inputs(values);
        };
        cb.allow_mic=config.headset_mic;
        cb.microphone=[observer](const auto &packet,int64_t) { if(observer.microphone) observer.microphone(packet.payload,packet.timestamp); };
        cb.configure_video=[this,observer](auto &w,auto &h,auto &hz,const auto &info,int decoders) {
            PocketXRHeadsetInfo peer{info.system_name,info.render_eye_width,info.render_eye_height,
                info.microphone?info.microphone->sample_rate:0,info.available_refresh_rates,decoders};
            if(observer.configure_video) observer.configure_video(w,h,hz,peer);
            set_video_encoder(peer.encoder);
            return peer.encoder.codec;
        };
        stream=std::make_unique<PocketXRStream>(config.state_directory,std::move(cb),config.pairing_pin);
    }
    std::string name() const override { return stream->pocketxr_receiver()?"pocketxr":"wivrn"; }
    std::string pin() const override { return stream->pin(); }
    bool connected() const override { return stream->connected(); }
    uint64_t generation() const override { return stream->generation(); }
    PocketXRVideoLayout video_layout() const override { return PocketXRVideoLayout::IndependentEyes; }
    bool begin_frame(int frame,const PocketXRFrameViews &info) override {
        PocketXRStream::Views views{}; views.display_time=info.display_time_ns;
        for(int eye=0;eye<2;++eye) { views.pose[eye]=info.pose[eye];views.fov[eye]=info.fov[eye];
            views.foveation[eye].x={info.eye_width}; views.foveation[eye].y={info.eye_height}; }
        views.alpha=false; return stream->begin_frame(frame,views);
    }
    void encoded(const PocketXRCodecPacket &packet) override { stream->encoded(packet); }
    bool haptic(int h,int64_t d,float f,float a) override { return stream->haptic(h,d,f,a); }
    void notification(std::string message) override { stream->notification(std::move(message)); }
    bool speaker(std::span<const uint8_t> p,int64_t t) override { return stream->speaker(p,t); }
    bool microphone(bool value) override { return stream->microphone(value); }
    unsigned take_keyframe_request() override { return stream->take_keyframe_request(); }
    uint64_t video_drops() const override { return stream->video_drops(); }
    PocketXRStreamMetrics metrics() const override { return stream->metrics(); }
    void set_video_queue(unsigned limit) override { stream->set_video_queue(limit); }
    bool reconfigure_video(const pocketxr::VideoEncoder &encoder,uint16_t w,uint16_t h,int hz) override {
        if(!stream->reconfigure_video(encoder.codec,w,h,hz)) return false;
        set_video_encoder(encoder);
        return true;
    }
    void enable_audio(bool speaker,bool mic) override { stream->enable_audio(speaker,mic); }
    void set_enabled(bool value) override { stream->set_enabled(value); }
    std::string statistics() const override { return stream->statistics(); }
    void stop() override { stream->stop(); }
};
class AlvrBackend final : public PocketXRStreamBackend {
    PocketXRBackendCallbacks observer;
    pxr_alvr_handle *handle=nullptr;
    std::once_flag stopped;
    std::string requested_name;
    static PocketXRPose pose(const pxr_pose &p) {
        return {{{p.orientation[0],p.orientation[1],p.orientation[2],p.orientation[3]},
                  {p.position[0],p.position[1],p.position[2]}},
                 {p.linear_velocity[0],p.linear_velocity[1],p.linear_velocity[2]},
                 {p.angular_velocity[0],p.angular_velocity[1],p.angular_velocity[2]},p.flags};
    }
public:
    AlvrBackend(PocketXRProtocol protocol,const PocketXRBackendConfig &config,PocketXRBackendCallbacks cb):observer(std::move(cb)),
        requested_name(protocol==PocketXRProtocol::ALXR?"alxr":protocol==PocketXRProtocol::ALVR?"alvr":"auto") {
        static_assert(sizeof(pxr_pose)==56 && sizeof(pxr_tracking)==440);
        pxr_callbacks callbacks{}; callbacks.user=this;
        callbacks.configure=[](void *user,const pxr_peer *info,uint32_t *w,uint32_t *h,float *hz) {
            auto &self=*static_cast<AlvrBackend *>(user);
            try {
                PocketXRHeadsetInfo peer{std::string(info->model,strnlen(info->model,sizeof(info->model))),info->eye_width,info->eye_height,
                    info->microphone_rate,{info->refresh_rates,info->refresh_rates+std::min<uint32_t>(info->refresh_count,16)}};
                auto width=static_cast<uint16_t>(*w),height=static_cast<uint16_t>(*h);
                if(self.observer.configure_video) self.observer.configure_video(width,height,*hz,peer);
                self.set_video_encoder(peer.encoder);
                *w=width;*h=height;return true;
            } catch(const std::exception &e) { __android_log_print(ANDROID_LOG_WARN,"PocketXRStream","ALVR candidate: %s",e.what());return false; }
        };
        callbacks.tracking=[](void *user,const pxr_tracking *p) {
            auto &self=*static_cast<AlvrBackend *>(user);PocketXRTracking state;
            state.timestamp_ns=p->timestamp_ns;state.source_timestamp_ns=p->source_timestamp_ns;state.head=pose(p->head);
            for(int eye=0;eye<2;++eye) {state.grip[eye]=pose(p->grip[eye]);state.aim[eye]=pose(p->aim[eye]);state.eyes[eye]=pose(p->eyes[eye]).pose;
                const auto &f=p->fov[eye];state.fov[eye]={f.left,f.right,f.up,f.down};}
            if(self.observer.tracking) self.observer.tracking(state);
        };
        callbacks.inputs=[](void *user,const pxr_input *p,size_t count) {
            auto &self=*static_cast<AlvrBackend *>(user);std::vector<PocketXRInput> input;
            for(size_t i=0;i<count;++i) if(p[i].id<=static_cast<uint32_t>(PocketXRInputId::Menu)) input.push_back({static_cast<PocketXRInputId>(p[i].id),p[i].value,p[i].timestamp_ns});
            if(self.observer.inputs) self.observer.inputs(input);
        };
        callbacks.connection=[](void *user,bool value) {auto &self=*static_cast<AlvrBackend *>(user);if(self.observer.connection) self.observer.connection(value);};
        callbacks.microphone=[](void *user,const uint8_t *p,size_t count,int64_t time) {auto &self=*static_cast<AlvrBackend *>(user);if(self.observer.microphone) self.observer.microphone({p,count},time);};
        callbacks.recenter=[](void *user,int64_t id) {auto &self=*static_cast<AlvrBackend *>(user);return self.observer.recenter && self.observer.recenter(id);};
        std::ostringstream json;json<<"{\"protocol\":\""<<(protocol==PocketXRProtocol::ALVR?"alvr":protocol==PocketXRProtocol::ALXR?"alxr":"auto")
            <<"\",\"headset_address\":"<<std::quoted(config.headset_address)
            <<",\"headset_model\":"<<std::quoted(config.headset_model)
            <<",\"eye_width\":"<<config.eye_width<<",\"eye_height\":"<<config.eye_height<<",\"refresh_hz\":"<<config.refresh_hz
            <<",\"video_queue\":"<<config.video_queue<<",\"transport\":\""<<(config.transport_tcp?"tcp":"udp")<<"\""
            <<",\"game_audio\":"<<(config.game_audio?"true":"false")<<",\"headset_mic\":"<<(config.headset_mic?"true":"false")
            <<",\"total_bitrate_mbps\":"<<config.total_bitrate_mbps<<"}";
        handle=pxr_alvr_create(json.str().c_str(),&callbacks);
        if(!handle) throw std::runtime_error("ALVR backend initialization failed");
    }
    ~AlvrBackend() override { stop();pxr_alvr_destroy(handle); }
    std::string name() const override { auto protocol=pxr_alvr_protocol(handle);return protocol==18?"alxr":protocol==20?"alvr":requested_name; }
    std::string pin() const override { return ""; }
    bool connected() const override { return pxr_alvr_connected(handle); }
    uint64_t generation() const override { return pxr_alvr_generation(handle); }
    PocketXRVideoLayout video_layout() const override { return PocketXRVideoLayout::SideBySide; }
    bool begin_frame(int frame,const PocketXRFrameViews &views) override { return pxr_alvr_begin_frame(handle,frame,views.source_timestamp_ns); }
    void encoded(const PocketXRCodecPacket &packet) override { pxr_alvr_encoded(handle,packet.frame,packet.flags,packet.data,packet.bytes); }
    bool haptic(int h,int64_t d,float f,float a) override { return pxr_alvr_haptic(handle,h,d,f,a); }
    bool speaker(std::span<const uint8_t> p,int64_t) override { return pxr_alvr_speaker(handle,p.data(),p.size()); }
    bool microphone(bool value) override { return pxr_alvr_microphone(handle,value); }
    unsigned take_keyframe_request() override { return pxr_alvr_take_keyframe_request(handle); }
    uint64_t video_drops() const override { return pxr_alvr_video_drops(handle); }
    PocketXRStreamMetrics metrics() const override {
        PocketXRStreamMetrics result{};
        pxr_alvr_metrics(handle,&result);
        return result;
    }
    void set_video_queue(unsigned limit) override { pxr_alvr_set_video_queue(handle,limit); }
    void set_enabled(bool value) override { pxr_alvr_set_enabled(handle,value); }
    std::string statistics() const override { char result[8192]{};pxr_alvr_statistics(handle,result,sizeof(result));return result; }
    void stop() override { std::call_once(stopped,[this] {pxr_alvr_stop(handle);}); }
};
class AutoBackend final : public PocketXRStreamBackend {
    PocketXRBackendCallbacks callbacks;
    PocketXRHeadsetInfo candidates[2];
    std::atomic<int> selected{-1};
    std::atomic<uint64_t> epoch{0};
    std::atomic<bool> enabled{true};
    std::once_flag stopped;
    std::mutex callback_mutex;
    std::condition_variable wake;
    bool negotiating[2]{},congested[2]{};
    float refresh[2]{};
    // Destroy workers before the callbacks' mutex and condition variable, including on construction failure.
    std::shared_ptr<PocketXRStreamBackend> children[2];
    std::jthread manager;
    PocketXRBackendCallbacks wrap(int id) {
        PocketXRBackendCallbacks result;
        result.configure_video=[this,id](auto &w,auto &h,auto &hz,auto &peer) {
            std::lock_guard lock(callback_mutex);
            if(!enabled || (selected!=-1 && selected!=id)) throw std::runtime_error("Another protocol is active");
            if(callbacks.configure_video) callbacks.configure_video(w,h,hz,peer);
            candidates[id]=peer;
            refresh[id]=hz;
            negotiating[id]=true;
        };
        result.connection=[this,id](bool value) {
            std::unique_lock lock(callback_mutex);
            negotiating[id]=false;
            if(value) {
                // Discovery and configuration are speculative. Only a ready session owns media.
                // Only defer a previously congested backend when the other
                // candidate is already negotiating. Never interrupt play.
                if(congested[id] && !congested[1-id] && negotiating[1-id])
                    wake.wait_for(lock,std::chrono::milliseconds(150),[&]{
                        return !enabled || selected!=-1 || !negotiating[1-id];
                    });
                if(!enabled || selected!=-1) return;
                if(callbacks.commit_video) callbacks.commit_video(candidates[id]);
                ++epoch;
                selected=id;
            } else if(selected!=id) { wake.notify_all(); return; }
            if(callbacks.connection) callbacks.connection(value);
            if(!value) selected=-1;
            wake.notify_all();
        };
        result.tracking=[this,id](const auto &state) {std::lock_guard lock(callback_mutex);if(selected==id && callbacks.tracking) callbacks.tracking(state);};
        result.inputs=[this,id](auto input) {std::lock_guard lock(callback_mutex);if(selected==id && callbacks.inputs) callbacks.inputs(input);};
        result.microphone=[this,id](auto input,int64_t stamp) {std::lock_guard lock(callback_mutex);if(selected==id && callbacks.microphone) callbacks.microphone(input,stamp);};
        result.recenter=[this,id](int64_t stamp) {std::lock_guard lock(callback_mutex);return selected==id && callbacks.recenter && callbacks.recenter(stamp);};
        return result;
    }
    std::shared_ptr<PocketXRStreamBackend> active() const {int id=selected.load();return id>=0?children[id]:nullptr;}
public:
    AutoBackend(const PocketXRBackendConfig &config,PocketXRBackendCallbacks observer):callbacks(std::move(observer)) {
        children[0]=std::make_shared<WiVRnBackend>(config,wrap(0),PocketXRProtocol::Auto);
        children[1]=std::make_shared<AlvrBackend>(PocketXRProtocol::Auto,config,wrap(1));
        manager=std::jthread([this](std::stop_token stop) {
            std::unique_lock lock(callback_mutex);
            while(!stop.stop_requested()) {
                const int id=selected.load();
                const bool running=enabled.load();
                const auto generation=epoch.load();
                for(int i=0;i<2;++i) children[i]->set_enabled(running && (id==-1||id==i));
                auto changed=[&] {return stop.stop_requested() || id!=selected || running!=enabled || generation!=epoch;};
                if(id<0 || !running) {wake.wait(lock,changed);continue;}
                PocketXRStreamMetrics previous{};
                int streak=0;
                auto last=std::chrono::steady_clock::now();
                while(!wake.wait_for(lock,std::chrono::seconds(1),changed)) {
                    const auto now=std::chrono::steady_clock::now();
                    const auto m=children[id]->metrics();
                    if(m.video_sent>previous.video_sent && m.feedback_packets>previous.feedback_packets) {
                        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(now-last).count();
                        const bool slow=pocketxr::congested_link(m,previous,refresh[id],ns,id==0 ? 2 : 1);
                        streak=slow ? std::max(streak,0)+1 : std::min(streak,0)-1;
                        if(streak>=3) congested[id]=true;
                        if(streak<=-3) congested[id]=false;
                    } else streak=0;
                    last=now;
                    previous=m;
                }
            }
        });
    }
    ~AutoBackend() override {stop();}
    std::string name() const override {auto backend=active();return backend?backend->name():"auto";}
    std::string pin() const override {return children[0]->pin();}
    bool connected() const override {auto b=active();return b && b->connected();}
    uint64_t generation() const override {return epoch;}
    pocketxr::VideoEncoder video_encoder() const override {
        auto b=active(); return b ? b->video_encoder() : pocketxr::VideoEncoder{};
    }
    PocketXRVideoLayout video_layout() const override {auto b=active();return b?b->video_layout():PocketXRVideoLayout::IndependentEyes;}
    bool begin_frame(int frame,const PocketXRFrameViews &views) override {auto b=active();return b && b->begin_frame(frame,views);}
    void encoded(const PocketXRCodecPacket &packet) override {if(auto b=active()) b->encoded(packet);}
    bool haptic(int h,int64_t d,float f,float a) override {auto b=active();return b && b->haptic(h,d,f,a);}
    void notification(std::string message) override { if(auto b=active()) b->notification(std::move(message)); }
    bool speaker(std::span<const uint8_t> p,int64_t t) override {auto b=active();return b && b->speaker(p,t);}
    bool microphone(bool value) override {auto b=active();return b && b->microphone(value);}
    unsigned take_keyframe_request() override {auto b=active();return b ? b->take_keyframe_request() : 0;}
    uint64_t video_drops() const override {auto b=active();return b?b->video_drops():0;}
    PocketXRStreamMetrics metrics() const override {auto b=active();return b?b->metrics():PocketXRStreamMetrics{};}
    void set_video_queue(unsigned limit) override { if(auto b=active()) b->set_video_queue(limit); }
    void enable_audio(bool speaker,bool mic) override { if(auto b=active()) b->enable_audio(speaker,mic); }
    bool reconfigure_video(const pocketxr::VideoEncoder &encoder,uint16_t w,uint16_t h,int hz) override {
        auto b=active();
        if(!b || !b->reconfigure_video(encoder,w,h,hz)) return false;
        std::lock_guard lock(callback_mutex);
        if(active()!=b) return false;
        refresh[0]=hz;
        return true;
    }
    void set_enabled(bool value) override {{std::lock_guard lock(callback_mutex);enabled=value;}wake.notify_all();}
    std::string statistics() const override {return "{\"selected_backend\":\""+name()+"\",\"connection_generations\":"+std::to_string(epoch.load())+
        ",\"wivrn\":"+children[0]->statistics()+",\"alvr_family\":"+children[1]->statistics()+"}";}
    void stop() override {std::call_once(stopped,[this] {
        {std::lock_guard lock(callback_mutex);enabled=false;manager.request_stop();}
        wake.notify_all();if(manager.joinable()) manager.join();for(auto &b:children) if(b) b->stop();
    });}
};
}
std::shared_ptr<PocketXRStreamBackend> pocketxr_create_backend(PocketXRProtocol protocol,const PocketXRBackendConfig &config,PocketXRBackendCallbacks cb) {
    if(protocol==PocketXRProtocol::Auto) return std::make_shared<AutoBackend>(config,std::move(cb));
    auto candidate=std::make_shared<PocketXRHeadsetInfo>();
    cb.configure_video=[candidate,configure=cb.configure_video](auto &w,auto &h,auto &hz,auto &peer) {
        if(configure) configure(w,h,hz,peer);
        *candidate=peer;
    };
    cb.connection=[candidate,commit=cb.commit_video,notify=cb.connection,active=false](bool value) mutable {
        if(value==active) return;
        active=value;
        if(value && commit) commit(*candidate);
        if(notify) notify(value);
    };
    if(protocol==PocketXRProtocol::WiVRn || protocol==PocketXRProtocol::PocketXR)
        return std::make_shared<WiVRnBackend>(config,std::move(cb),protocol);
    if(protocol!=PocketXRProtocol::ALVR && protocol!=PocketXRProtocol::ALXR)
        throw std::invalid_argument("Unsupported receiver mode");
    return std::make_shared<AlvrBackend>(protocol,config,std::move(cb));
}
