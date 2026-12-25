// SPDX-License-Identifier: GPL-3.0-or-later
// The handshake follows WiVRn v26.11's server/driver/wivrn_connection.cpp.
// Copyright (C) 2022 Guillaume Meunier and Patrick Nicolas (upstream handshake).
#include "receiver_protocol.h"
#include "notification.h"
#ifndef POCKETXR_STREAM_LIBRARY
#include "wivrn_input.h"
#endif
#include "wivrn_sockets.h"
#include "secrets.h"
#include "smp.h"
#include "codec_probe.h"
#include "stream_transport.h"
#include "stream_traffic.h"
#include "wivrn_timing.h"
#include <android/log.h>
#include <media/NdkMediaCodec.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <poll.h>
#include <set>
#include <sstream>
#include <thread>
#include <vector>
#include <iterator>
#include <sys/socket.h>
#include <sys/system_properties.h>
#include <arpa/inet.h>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Incoming = wivrn::from_headset::packets;
using Control = wivrn::typed_socket<wivrn::TCP, Incoming, wivrn::to_headset::packets>;
using Stream = wivrn::typed_socket<wivrn::UDP, Incoming, wivrn::to_headset::packets>;
using Views = wivrn::to_headset::video_stream_data_shard::view_info_t;
using Shard = wivrn::to_headset::video_stream_data_shard;
static void sample(uint64_t &average,int64_t start,int64_t end) {
    if(start<=0 || end<=start || end-start>1'000'000'000) return;
    const auto ns=static_cast<uint64_t>(end-start);
    average=average ? (average*7+ns)/8 : ns;
}
static int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }
#ifndef POCKETXR_STREAM_LIBRARY
static std::atomic<bool> interrupted{false};
static void interrupt(int) { interrupted = true; }
#endif

static XrQuaternionf multiply(XrQuaternionf a, XrQuaternionf b) {
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y, a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w, a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
static XrPosef compose(XrPosef a, XrPosef b) {
    auto p = multiply(multiply(a.orientation, {b.position.x,b.position.y,b.position.z,0}),
                      {-a.orientation.x,-a.orientation.y,-a.orientation.z,a.orientation.w});
    return {multiply(a.orientation,b.orientation), {a.position.x+p.x,a.position.y+p.y,a.position.z+p.z}};
}
static std::string fingerprint(const std::string& key) {
    std::array<unsigned char,SHA256_DIGEST_LENGTH> digest{};
    SHA256(reinterpret_cast<const unsigned char*>(key.data()),key.size(),digest.data());
    std::ostringstream out;
    for (auto byte : digest) out << std::hex << std::setw(2) << std::setfill('0') << unsigned(byte);
    return out.str();
}
class PeerSession {
    struct Frame {
        int eye, index;
        int64_t begin, end, queued;
        Views views;
        std::vector<uint8_t> bytes;
    };
    Control control;
    Stream stream{-1};
    pocketxr::StreamTraffic traffic;
    sockaddr_in6 peer{};
    const std::atomic<bool> &cancellation;
    PocketXRRemoteCallbacks callbacks;
    std::atomic<bool> live{true};
    std::atomic<bool> time_synced{false};
    std::atomic<unsigned> keyframe_requests{0};
    std::atomic<int64_t> offset{0};
    std::atomic<int64_t> last_rtt{0};
    std::atomic<uint64_t> tracking_count{0}, input_count{0}, feedback_count{0}, displayed_count{0}, sent_count{0}, dropped_count{0};
    std::atomic<uint64_t> speaker_packets{0},speaker_samples{0},microphone_packets{0},microphone_samples{0};
    std::atomic<bool> mic_enabled{false};
    std::atomic<bool> speaker_available{false},microphone_available{false};
    mutable std::mutex mutex;
    std::mutex stop_mutex;
    std::condition_variable changed;
    std::optional<wivrn::from_headset::tracking> tracking;
    int64_t last_recenter_request=0,pending_recenter_request=0;
    std::map<int,Views> frame_views;
    std::array<std::vector<uint8_t>,2> configuration;
    std::array<bool,2> waiting_for_idr{};
    std::array<int64_t,2> last_keyframe{-1,-1};
    std::array<size_t,2> queued{};
    PocketXRStreamMetrics timings{};
    pocketxr::DeliveryWindow delivery;
    uint64_t network_skips=0;
    pocketxr::ClockOffset clock_offset;
    pocketxr::DisplayTiming display_timing;
    int64_t last_display=0;
    std::deque<Frame> pending;
    static constexpr size_t batch_size=16;
    std::array<wivrn::serialization_packet,batch_size> batch;
    std::map<std::pair<uint8_t,uint64_t>,wivrn::from_headset::feedback> feedbacks;
    std::deque<std::pair<uint8_t,uint64_t>> feedback_order;
    std::deque<int64_t> round_trips;
    std::thread receiver, sender;
    wivrn::from_headset::headset_info_packet info{};
    std::filesystem::path state;
    int width=1280, height=1280;
    bool pocketxr_client=false;
    float refresh_hz=72;
    pocketxr::Codec active_codec=pocketxr::Codec::Auto;
    int decoder_mask=0;
    bool sending=false;
    std::string feedback_name;
    std::ofstream feedback_journal;
    std::ofstream traffic_journal;
    std::pair<Incoming,int> receive(std::chrono::seconds timeout, bool udp=false) {
        auto deadline = Clock::now()+timeout;
        while (Clock::now()<deadline && !cancellation && live) {
            if (auto packet=control.receive_pending()) return {std::move(*packet),-1};
            pollfd fds[2]={{control.get_fd(),POLLIN,0},{udp ? stream.get_fd() : -1,POLLIN,0}};
            int result=::poll(fds,2,100);
            if (result<0) { if (errno==EINTR) continue; throw std::system_error(errno,std::generic_category()); }
            if (fds[0].revents&(POLLERR|POLLHUP)) throw std::runtime_error("Control connection closed");
            if (fds[0].revents&POLLIN) if (auto packet=control.receive()) return {std::move(*packet),-1};
            if (udp && (fds[1].revents&POLLIN)) {
                auto [packet,address]=stream.receive_from_raw();
                if (memcmp(&address.sin6_addr,&peer.sin6_addr,sizeof(peer.sin6_addr))==0)
                    return {packet.deserialize<Incoming>(),ntohs(address.sin6_port)};
            }
        }
        throw std::runtime_error("Handshake timed out or was interrupted");
    }
    void fail(const char* stage,const std::exception& failure) {
        if (live.exchange(false)) std::cerr << stage << ": " << failure.what() << '\n';
        changed.notify_all();
    }
    void handle(Incoming packet) {
        if (auto* pose=std::get_if<wivrn::from_headset::tracking>(&packet)) {
            ++tracking_count;
            const auto request=pose->production_timestamp>0?pose->production_timestamp:pose->timestamp;
            if ((pose->state_flags&wivrn::from_headset::tracking::recentered) && request>last_recenter_request) {
                last_recenter_request=request; pending_recenter_request=request;
            }
            if (pose->view_flags&XR_VIEW_STATE_ORIENTATION_VALID_BIT) {
                if (time_synced && callbacks.tracking) callbacks.tracking(*pose,offset.load());
                if (time_synced && pending_recenter_request && callbacks.recenter &&
                        callbacks.recenter(pending_recenter_request)) pending_recenter_request=0;
                std::lock_guard lock(mutex);
                tracking=std::move(*pose);
                changed.notify_all();
            }
        } else if (auto* hand=std::get_if<wivrn::from_headset::hand_tracking>(&packet)) {
            if (info.hand_tracking && time_synced && callbacks.hand) callbacks.hand(*hand,offset.load());
        } else if (auto* sync=std::get_if<wivrn::from_headset::timesync_response>(&packet)) {
            auto received=now_ns();
            if(!clock_offset.update(sync->query,received,sync->response)) return;
            offset=clock_offset.offset();
            last_rtt=received-sync->query;
            { std::lock_guard lock(mutex); round_trips.push_back(last_rtt); if (round_trips.size()>600) round_trips.pop_front(); }
            time_synced=true; changed.notify_all();
        } else if (auto* feedback=std::get_if<wivrn::from_headset::feedback>(&packet)) {
            ++feedback_count;
            if (feedback->displayed>0) ++displayed_count;
            if (feedback_journal) {
                const auto &value=*feedback;
                feedback_journal<<"{\"frame\":"<<value.frame_index<<",\"eye\":"<<unsigned(value.stream_index)
                    <<",\"encode_begin\":"<<value.encode_begin<<",\"encode_end\":"<<value.encode_end
                    <<",\"send_begin\":"<<value.send_begin<<",\"send_end\":"<<value.send_end
                    <<",\"received_first_packet\":"<<value.received_first_packet
                    <<",\"received_last_packet\":"<<value.received_last_packet
                    <<",\"sent_to_decoder\":"<<value.sent_to_decoder
                    <<",\"received_from_decoder\":"<<value.received_from_decoder
                    <<",\"blitted\":"<<value.blitted<<",\"predicted_display_time\":"<<value.displayed<<"}\n";
            }
            std::lock_guard lock(mutex);
            auto key=std::pair{feedback->stream_index,feedback->frame_index};
            auto [entry,first]=feedbacks.try_emplace(key);
            if (first) feedback_order.push_back(key);
            auto &previous=entry->second;
            const auto &f=*feedback;
            if(f.stream_index<2) {
                if(!previous.received_last_packet && f.received_last_packet>0)
                    delivery.received(f.stream_index,f.frame_index,now_ns());
                // The client sends multiple reports per picture, including
                // repeat displays. Sample each stage only on its first report.
                if(first && !f.sent_to_decoder && !f.received_last_packet &&
                    f.frame_index<=INT32_MAX && int64_t(f.frame_index)>=last_keyframe[f.stream_index]) {
                    ++timings.loss_events;
                    keyframe_requests.fetch_or(1u<<f.stream_index);
                }
                if(!previous.received_last_packet) sample(timings.network_ns,f.send_begin,f.received_last_packet);
                if(!previous.received_from_decoder)
                    sample(timings.decode_ns,f.sent_to_decoder,f.received_from_decoder);
                if(!previous.blitted && f.times_displayed<=1)
                    sample(timings.decoder_queue_ns,f.received_from_decoder,f.blitted);
                if(!previous.displayed && f.displayed && f.times_displayed<=1) {
                    sample(timings.vsync_ns,f.blitted,f.displayed);
                    sample(timings.pipeline_ns,f.encode_begin,f.displayed);
                    if(display_timing.observe(f.frame_index,f.stream_index,f.received_from_decoder,
                                              f.blitted,f.displayed,frame_period()) && f.displayed>last_display) {
                        sample(timings.frame_interval_ns,last_display,f.displayed);
                        last_display=f.displayed;
                        ++timings.stereo_displays;
                    }
                }
            }
            // Keep the earliest valid stage across reordered reports. Reprojection
            // of the same frame can arrive tens of milliseconds after first use.
            auto merge=[](int64_t &old,int64_t value) {
                if(value>0 && (old<=0 || value<old)) old=value;
            };
            merge(previous.encode_begin,f.encode_begin);
            merge(previous.received_last_packet,f.received_last_packet);
            merge(previous.received_from_decoder,f.received_from_decoder);
            merge(previous.blitted,f.blitted);
            merge(previous.displayed,f.displayed);
            while (feedback_order.size()>4096) { feedbacks.erase(feedback_order.front()); feedback_order.pop_front(); }
        } else if (auto* input=std::get_if<wivrn::from_headset::inputs>(&packet)) {
            input_count+=input->values.size();
            if (time_synced && callbacks.inputs) callbacks.inputs(*input,offset.load());
        } else if (auto* audio=std::get_if<wivrn::audio_data>(&packet)) {
            if (time_synced && mic_enabled && callbacks.microphone && audio->payload.size()%2==0
                    && audio->payload.size()<=9600 && audio->timestamp>0) {
                ++microphone_packets; microphone_samples+=audio->payload.size()/2;
                callbacks.microphone(*audio,offset.load());
            }
        } else if (std::holds_alternative<wivrn::from_headset::get_application_list>(packet)) {
            control.send(wivrn::to_headset::application_list{"en","","",{{"pocketxr.test","PocketXR test scene"}}});
        } else if (std::holds_alternative<wivrn::from_headset::get_running_applications>(packet)) {
            control.send(wivrn::to_headset::running_applications{{{"PocketXR test scene",1,false,true}}});
        }
    }
    void receive_loop() {
        try {
            auto next_sync=Clock::now();
            unsigned queries=0;
            while (live && !cancellation) {
                // A TCP read or recvmmsg can exhaust POLLIN while messages
                // remain in the wire library's userspace buffers.
                while (live && !cancellation) {
                    auto tcp=control.receive_pending();
                    auto udp=stream.receive_pending();
                    if (!tcp && !udp) break;
                    if (tcp) handle(std::move(*tcp));
                    if (udp) handle(std::move(*udp));
                }
                if (Clock::now()>=next_sync) {
                    control.send(wivrn::to_headset::timesync_query{now_ns()});
                    next_sync=Clock::now()+(++queries<20 ? 15ms : 100ms);
                }
                pollfd fds[2]={{control.get_fd(),POLLIN,0},{stream.get_fd(),POLLIN,0}};
                const auto wait=std::chrono::ceil<std::chrono::milliseconds>(next_sync-Clock::now());
                int result=::poll(fds,2,std::max<int64_t>(0,wait.count()));
                if (result<0) { if (errno==EINTR) continue; throw std::system_error(errno,std::generic_category()); }
                for (auto& fd:fds) if (fd.revents&(POLLERR|POLLHUP)) throw std::runtime_error("Peer disconnected");
                if (fds[0].revents&POLLIN) if (auto packet=control.receive()) handle(std::move(*packet));
                if (fds[1].revents&POLLIN) if (auto packet=stream.receive()) handle(std::move(*packet));
            }
        } catch (const std::exception& failure) { fail("Receiver",failure); }
        live=false; changed.notify_all();
    }
    void send_frame(Frame& frame) {
        const bool udp=stream.get_fd()>=0;
        if(udp && !traffic.before_send(stream.get_fd(),frame.index))
            __android_log_print(ANDROID_LOG_WARN,"PocketXRStream","UDP class comparison stopped at frame %d",frame.index);
        const auto begin=now_ns();
        const auto delta=offset.load();
        // Serialization may borrow view metadata as well as the payload.
        std::array<Shard,batch_size> shards{};
        size_t count=0;
        for (size_t position=0,part=0; position<frame.bytes.size(); ++part) {
            if(!count && (!live || cancellation)) return;
            auto &shard=shards[count];
            shard.view_info.reset();
            if(position==0) shard.view_info=frame.views;
            shard.stream_item_idx=frame.eye;
            shard.frame_idx=frame.index;
            shard.shard_idx=part;
            // Budget both optional fields even for a one-shard frame. Leave
            // room for UDP, IPv6 and the wire header on a 1500 byte LAN.
            const size_t limit=udp ? Shard::max_payload_size-wivrn::serialized_size(shard.view_info)
                                       -sizeof(Shard::timing_info_t) : 16*1024;
            auto size=std::min(limit,frame.bytes.size()-position);
            if (position+size==frame.bytes.size()) shard.timing_info={frame.begin+delta,frame.end+delta,begin+delta,now_ns()+delta};
            shard.payload={frame.bytes.data()+position,size};
            // The wire library encrypts disjoint spans of the owned frame in place.
            Stream::serialize(batch[count++],shard);
            position+=size;
            if(count==(udp ? batch.size() : 2) || position==frame.bytes.size()) {
                auto packets=std::span(batch).first(count);
                if(udp) stream.send_many_raw(packets);
                else control.send_many_raw(packets);
                count=0;
            }
        }
        const auto end=now_ns();
        if(traffic_journal.is_open())
            traffic_journal<<"{\"frame\":"<<frame.index<<",\"eye\":"<<frame.eye
                           <<",\"dscp\":"<<traffic.dscp()<<"}\n";
        std::lock_guard lock(mutex);
        sending=false;
        delivery.finish();
        sample(timings.queue_ns,frame.queued,begin);
        sample(timings.send_ns,begin,end);
        ++sent_count;
    }
    void send_loop() {
        try {
            while (live && !cancellation) {
                Frame frame;
                {
                    std::unique_lock lock(mutex);
                    changed.wait_for(lock,100ms,[&]{return !live || !pending.empty();});
                    if (!live) break;
                    if (pending.empty()) continue;
                    frame=std::move(pending.front()); pending.pop_front();
                    --queued[frame.eye];
                    sending=true;
                    delivery.start(frame.eye,frame.index,now_ns());
                }
                send_frame(frame);
                changed.notify_all();
            }
        } catch (const std::exception& failure) { fail("Sender",failure); }
    }

public:
    PeerSession(wivrn::TCP&& tcp,const std::string& pin,std::filesystem::path directory,
                const std::atomic<bool>& cancel, PocketXRRemoteCallbacks observer={})
        : control(std::move(tcp)),cancellation(cancel),callbacks(std::move(observer)),state(std::move(directory)) {
        if (!callbacks.journal_directory.empty()) {
            std::filesystem::create_directories(callbacks.journal_directory);
            feedback_name="feedback-"+std::to_string(now_ns())+".jsonl";
            feedback_journal.open(callbacks.journal_directory+"/"+feedback_name);
            if (!feedback_journal) throw std::runtime_error("Cannot record decoder feedback");
        }
        sockaddr_in6 local{}; socklen_t length=sizeof(local);
        if (getsockname(control.get_fd(),reinterpret_cast<sockaddr*>(&local),&length)<0) throw std::system_error(errno,std::generic_category());
        length=sizeof(peer);
        if (getpeername(control.get_fd(),reinterpret_cast<sockaddr*>(&peer),&length)<0) throw std::system_error(errno,std::generic_category());
        stream=Stream(); stream.bind(local);
        auto greeting=std::get<wivrn::from_headset::crypto_handshake>(receive(10s).first);
        using Receivers=PocketXRRemoteCallbacks::Receivers;
        pocketxr_client=greeting.protocol_version==pocketxr::receiver_version;
        const bool compatible=greeting.protocol_version==wivrn::protocol_version;
        if (!(pocketxr_client && callbacks.receivers!=Receivers::WiVRn) &&
            !(compatible && callbacks.receivers!=Receivers::PocketXR)) {
            control.send(wivrn::to_headset::crypto_handshake{.state=wivrn::to_headset::crypto_handshake::crypto_state::incompatible_version});
            std::ostringstream error; error<<"Unsupported receiver version "<<std::hex<<greeting.protocol_version;
            throw std::runtime_error(error.str());
        }
        if(pocketxr_client) state/="pocketxr";
        auto client_key=crypto::key::from_public_key(greeting.public_key);
        const auto identity=fingerprint(client_key.public_key());
        std::set<std::string> known;
        std::filesystem::create_directories(state);
        std::ifstream stored(state/"paired-keys.txt");
        for (std::string line;std::getline(stored,line);) known.insert(line);
        bool paired=known.contains(identity);
        auto server_key=crypto::key::generate_x448_keypair();
        control.send(wivrn::to_headset::crypto_handshake{
            .public_key=server_key.public_key(),
            .state=paired ? wivrn::to_headset::crypto_handshake::crypto_state::client_already_paired
                          : wivrn::to_headset::crypto_handshake::crypto_state::pin_needed});
        if (!paired) {
            crypto::smp check;
            auto first=std::get<wivrn::from_headset::pin_check_1>(receive(120s).first).message;
            control.send(wivrn::to_headset::pin_check_2{check.step2(first,pin)});
            auto third=std::get<wivrn::from_headset::pin_check_3>(receive(10s).first).message;
            auto [last,matched]=check.step4(third);
            control.send(wivrn::to_headset::pin_check_4{last});
            if (!matched) throw std::runtime_error("Incorrect pairing PIN");
        }
        secrets keys{server_key,client_key,paired ? "000000" : pin};
        control.set_aes_key_and_ivs(keys.control_key,keys.control_iv_from_headset,keys.control_iv_to_headset);
        stream.set_aes_key_and_ivs(keys.stream_key,keys.stream_iv_header_from_headset,keys.stream_iv_header_to_headset);
        if (!std::holds_alternative<wivrn::from_headset::crypto_handshake>(receive(10s).first)) throw std::runtime_error("Missing encryption confirmation");
        control.send(wivrn::to_headset::handshake{ntohs(local.sin6_port)});
        auto [confirmation,port]=receive(10s,true);
        if (!std::holds_alternative<wivrn::from_headset::handshake>(confirmation)) throw std::runtime_error("Missing stream handshake");
        if (port>=0) {
            peer.sin6_port=htons(port);
            stream.connect(peer);
            stream.set_send_buffer_size(5*1024*1024);
            if(pocketxr_client) {
                char mode[PROP_VALUE_MAX]{};
                __system_property_get("debug.pocketxr.dscp",mode);
                if(!traffic.configure(stream.get_fd(),IN6_IS_ADDR_V4MAPPED(&peer.sin6_addr),mode,
                                      !callbacks.journal_directory.empty()))
                    __android_log_print(ANDROID_LOG_WARN,"PocketXRStream","UDP video marking unavailable");
                else if(traffic.dscp()>=0 && !callbacks.journal_directory.empty())
                    traffic_journal.open(callbacks.journal_directory+"/traffic-"+std::to_string(now_ns())+".jsonl");
            }
        }
        else stream=Stream(-1);
        control.send(wivrn::to_headset::handshake{ntohs(local.sin6_port)});
        info=std::get<wivrn::from_headset::headset_info_packet>(receive(10s).first);
        if (!paired) { std::ofstream out(state/"paired-keys.txt",std::ios::app); out<<identity<<'\n'; }
        std::cerr<<"Paired headset connected: "<<info.system_name<<"\n";
    }
    ~PeerSession() { stop(); }
    bool pocketxr_receiver() const { return pocketxr_client; }
    void start() {
        width=callbacks.eye_width; height=callbacks.eye_height; refresh_hz=callbacks.refresh_hz;
        using pocketxr::Codec;
        int decoders=0;
        for(const auto &cap:info.supported_codecs) {
            if(cap.codec==wivrn::h265) decoders|=bit(Codec::HEVC);
            if(cap.codec==wivrn::h264) decoders|=bit(Codec::AVC);
            if(cap.codec==wivrn::av1) decoders|=bit(Codec::AV1);
        }
        // Older peers may omit capabilities entirely. A raw-only list is explicit.
        if(info.supported_codecs.empty()) decoders=bit(Codec::HEVC);
        if(!decoders) throw std::runtime_error("Headset offers no compressed video codec");
        Codec selected=Codec::HEVC;
        if(callbacks.configure_video) {
            auto w=static_cast<uint16_t>(width),h=static_cast<uint16_t>(height);
            selected=callbacks.configure_video(w,h,refresh_hz,info,decoders); width=w; height=h;
        }
        active_codec=selected; decoder_mask=decoders;
        if(!(decoders & bit(selected))) throw std::runtime_error("No common video codec");
        const auto codec=selected==Codec::AVC ? wivrn::h264 : selected==Codec::AV1 ? wivrn::av1 : wivrn::h265;
        __android_log_print(ANDROID_LOG_INFO,"PocketXRStream","Headset %s: reported=%ux%u, stream=%dx%d @ %.0f Hz, decoders=%d codec=%d",
            info.system_name.c_str(),info.render_eye_width,info.render_eye_height,width,height,refresh_hz,decoders,bit(selected));
        if(!info.available_refresh_rates.empty() && std::none_of(info.available_refresh_rates.begin(),info.available_refresh_rates.end(),
            [&](float value) { return std::abs(value-refresh_hz)<0.1f; }))
            throw std::runtime_error("Headset does not support the configured refresh rate");
        control.send(wivrn::to_headset::video_stream_description{uint16_t(width),uint16_t(height),{codec,codec,wivrn::raw},refresh_hz,refresh_hz});
        wivrn::to_headset::audio_stream_description audio{};
        speaker_available=callbacks.speaker && info.speaker && info.speaker->sample_rate==48000 && info.speaker->num_channels==2;
        microphone_available=callbacks.allow_mic && callbacks.microphone && info.microphone && info.microphone->sample_rate==48000 && info.microphone->num_channels==1;
        if (speaker_available) audio.speaker=wivrn::to_headset::audio_stream_description::device{2,48000};
        if (microphone_available) audio.microphone=wivrn::to_headset::audio_stream_description::device{1,48000};
        control.send(std::move(audio));
        control.send(wivrn::to_headset::refresh_rate_change{refresh_hz});
        wivrn::to_headset::tracking_control request{
            {{wivrn::device_id::HEAD,35'000'000},{wivrn::device_id::LEFT_GRIP,35'000'000},
             {wivrn::device_id::RIGHT_GRIP,35'000'000},{wivrn::device_id::LEFT_AIM,35'000'000},
             {wivrn::device_id::RIGHT_AIM,35'000'000}},35'000'000};
        if (info.hand_tracking && callbacks.hand) {
            request.pattern.push_back({wivrn::device_id::LEFT_HAND,request.motions_to_photons});
            request.pattern.push_back({wivrn::device_id::RIGHT_HAND,request.motions_to_photons});
        }
        control.send(std::move(request));
        control.send(wivrn::to_headset::stream_tab_change{wivrn::stream_tab::hidden});
        receiver=std::thread([this]{receive_loop();});
        try { sender=std::thread([this]{send_loop();}); } catch (...) { stop(); throw; }
        std::unique_lock lock(mutex);
        auto deadline=Clock::now()+15s;
        while (live && !cancellation && !(tracking && time_synced) && Clock::now()<deadline)
            changed.wait_for(lock,50ms);
        if (!live || cancellation || !tracking || !time_synced)
            throw std::runtime_error("No synchronized headset tracking; keep Quest awake and active");
    }
    void set_video_queue(unsigned limit) {
        std::lock_guard lock(mutex);
        callbacks.video_queue=std::clamp(limit,1u,4u);
    }
    void enable_audio(bool speaker,bool mic) {
        // A disabled channel stays silent. Open newly requested channels only
        // after the user enables them, then restore the microphone gate.
        const bool sound=speaker_available || (speaker && info.speaker && info.speaker->sample_rate==48000 && info.speaker->num_channels==2);
        const bool input=microphone_available || (mic && callbacks.microphone && info.microphone && info.microphone->sample_rate==48000 && info.microphone->num_channels==1);
        if(!healthy() || (sound==speaker_available && input==microphone_available)) return;
        wivrn::to_headset::audio_stream_description audio{};
        if(sound) audio.speaker=wivrn::to_headset::audio_stream_description::device{2,48000};
        if(input) audio.microphone=wivrn::to_headset::audio_stream_description::device{1,48000};
        try {
            control.send(std::move(audio));
            speaker_available=sound; microphone_available=input;
            if(mic_enabled && mic) microphone(true);
        } catch(const std::exception &e) { fail("Audio settings",e); }
    }
    bool reconfigure_video(pocketxr::Codec selected,uint16_t w,uint16_t h,int hz) {
        using pocketxr::Codec;
        if(!(decoder_mask&bit(selected)) || (!info.available_refresh_rates.empty() &&
           std::none_of(info.available_refresh_rates.begin(),info.available_refresh_rates.end(),
                        [hz](float rate){return std::abs(rate-hz)<0.1f;}))) return false;
        // Old encoders are already drained. Never let their queued shards or
        // MediaCodec parameter sets cross into the next decoder configuration.
        std::unique_lock lock(mutex);
        if(!changed.wait_for(lock,150ms,[&]{return !live || (!sending && pending.empty());}) || !healthy()) return false;
        if(w!=width || h!=height || hz!=refresh_hz || selected!=active_codec) {
            const auto codec=selected==Codec::AVC?wivrn::h264:selected==Codec::AV1?wivrn::av1:wivrn::h265;
            try {
                control.send(wivrn::to_headset::video_stream_description{w,h,{codec,codec,wivrn::raw},float(hz),float(hz)});
            } catch(const std::exception &e) { fail("Video settings",e); return false; }
            width=w; height=h; refresh_hz=hz; active_codec=selected;
            display_timing={}; last_display=0;
        }
        delivery={}; configuration={}; frame_views.clear(); waiting_for_idr.fill(true);
        keyframe_requests=3;
        return true;
    }
    bool begin_frame(int index) {
        if (!live || cancellation) return false;
        if (index%144==0) progress();
        std::lock_guard lock(mutex);
        if (!tracking) return false;
        XrPosef head{{0,0,0,1},{0,0,0}};
        for (const auto& pose:tracking->device_poses) if (pose.device==wivrn::device_id::HEAD) head=pose.pose;
        Views views{};
        // The diagnostic path receives timestamps in the headset clock already.
        views.display_time=display_timing.target(index,tracking->timestamp,frame_period());
        for (int eye=0;eye<2;++eye) {
            views.pose[eye]=compose(head,tracking->views[eye].pose);
            views.fov[eye]=tracking->views[eye].fov;
            views.foveation[eye].x={uint16_t(width)};
            views.foveation[eye].y={uint16_t(height)};
        }
        views.alpha=false;
        frame_views[index]=std::move(views);
        while (frame_views.size()>128) frame_views.erase(frame_views.begin());
        return true;
    }
    int64_t frame_period() const { return std::llround(1.0e9/refresh_hz); }
    bool begin_frame(int index, const Views& application_views) {
        if (!live || cancellation || !time_synced) return false;
        std::lock_guard lock(mutex);
        if(stream.get_fd()>=0 && !delivery.admit(index,now_ns(),std::max(queued[0],queued[1]),
                                                 std::clamp<size_t>(callbacks.video_queue,1,4))) {
            ++network_skips;
            return false;
        }
        Views views=application_views;
        views.display_time=display_timing.target(index,views.display_time+offset.load(),frame_period());
        frame_views[index]=std::move(views);
        while (frame_views.size()>128) frame_views.erase(frame_views.begin());
        return true;
    }
    bool healthy() const { return live && !cancellation; }
    unsigned take_keyframe_request() { return keyframe_requests.exchange(0); }
    uint64_t video_drops() const { return dropped_count.load(std::memory_order_relaxed); }
    PocketXRStreamMetrics metrics() const {
        std::lock_guard lock(mutex);
        auto result=timings;
        result.queue_drops=dropped_count;
        result.queue_depth=std::max(queued[0],queued[1]);
        result.video_sent=sent_count;
        result.feedback_packets=feedback_count;
        result.rtt_ns=std::max<int64_t>(0,last_rtt.load());
        return result;
    }
    void notification(std::string message) {
        if (!pocketxr_client || !healthy()) return;
        auto notification=pocketxr::notification_for_receiver(std::move(message),info.variant);
        if(!notification) return;
        try {
            control.send(wivrn::to_headset::server_message{
                .kind = wivrn::to_headset::server_message::kind::toast_urgent,
                .msg = std::move(*notification)});
        } catch (const std::exception &error) { fail("Notification",error); }
    }
    bool speaker(std::span<const uint8_t> pcm,int64_t timestamp) {
        if (!healthy() || !speaker_available || !time_synced || pcm.empty() || pcm.size()%4 || pcm.size()>3840) return false;
        try {
            std::vector<uint8_t> bytes(pcm.begin(),pcm.end());
            control.send(wivrn::audio_data{.timestamp=timestamp+offset.load(),.payload=bytes});
            ++speaker_packets; speaker_samples+=pcm.size()/4;
            return true;
        } catch (const std::exception &error) { fail("Speaker",error); return false; }
    }
    bool microphone(bool enabled) {
        if (!healthy() || !microphone_available) return false;
        try {
            mic_enabled=enabled;
            control.send(wivrn::to_headset::feature_control{wivrn::to_headset::feature_control::microphone,enabled});
            return true;
        } catch (const std::exception &error) { mic_enabled=false; fail("Microphone",error); return false; }
    }
    bool haptic(int hand, int64_t duration, float frequency, float amplitude) {
        if (!healthy() || hand<0 || hand>1 || !std::isfinite(frequency) || !std::isfinite(amplitude)) return false;
        try {
            control.send(wivrn::to_headset::haptics{
                hand==0 ? wivrn::device_id::LEFT_CONTROLLER_HAPTIC : wivrn::device_id::RIGHT_CONTROLLER_HAPTIC,
                std::chrono::nanoseconds(std::clamp<int64_t>(duration,0,10'000'000'000)),
                std::max(0.f,frequency),std::clamp(amplitude,0.f,1.f)});
            return true;
        } catch (const std::exception& error) { fail("Haptics",error); return false; }
    }
    void encoded(const PocketXRCodecPacket& packet) {
        std::lock_guard lock(mutex);
        if (!live) return;
        if (packet.flags&AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) {
            configuration[packet.eye].assign(packet.data,packet.data+packet.bytes);
            return;
        }
        auto &waiting=waiting_for_idr[packet.eye];
        auto view=frame_views.find(packet.frame);
        if (view==frame_views.end()) {
            ++dropped_count; waiting=true; keyframe_requests.fetch_or(1u<<packet.eye); return;
        }
        // The two video streams have independent reference chains. Keep already
        // queued pictures intact and suppress dependent pictures on the lost eye.
        const bool key=packet.flags&1;
        if (waiting && !key) { ++dropped_count; return; }
        const auto limit=std::clamp<size_t>(callbacks.video_queue,1,4);
        auto &depth=queued[packet.eye];
        if (depth>=limit && key) {
            auto removed=std::erase_if(pending,[&](const Frame &f){return f.eye==packet.eye;});
            dropped_count+=removed;
            depth-=removed;
        }
        if (depth>=limit) {
            ++dropped_count; waiting=true; keyframe_requests.fetch_or(1u<<packet.eye); return;
        }
        waiting=false;
        Frame frame{packet.eye,packet.frame,packet.encode_begin_ns,packet.encode_end_ns,now_ns(),view->second,{}};
        if (key) {
            last_keyframe[packet.eye]=packet.frame;
            // An IDR already queued for this eye covers any unconsumed loss.
            keyframe_requests.fetch_and(~(1u<<packet.eye));
            frame.bytes.reserve(configuration[packet.eye].size()+packet.bytes);
            frame.bytes=configuration[packet.eye];
        }
        frame.bytes.insert(frame.bytes.end(),packet.data,packet.data+packet.bytes);
        pending.push_back(std::move(frame));
        ++depth;
        changed.notify_all();
    }
    // The name is valid for the lifetime of this session. A failed flush invalidates it.
    std::string_view stop() {
        std::lock_guard stop_lock(stop_mutex);
        live=false; changed.notify_all();
        if (control.get_fd()>=0) ::shutdown(control.get_fd(),SHUT_RDWR);
        if (stream.get_fd()>=0) ::shutdown(stream.get_fd(),SHUT_RDWR);
        if (receiver.joinable()) receiver.join();
        if (sender.joinable()) sender.join();
        if (feedback_journal) feedback_journal.flush();
        if (traffic_journal.is_open()) traffic_journal.flush();
        return feedback_journal ? std::string_view(feedback_name) : std::string_view{};
    }
    void statistics() const {
        std::cout<<statistics_json()<<'\n';
    }
    std::string statistics_json() const {
        std::lock_guard lock(mutex);
        std::ostringstream result;
        std::vector<int64_t> rtts(round_trips.begin(),round_trips.end());
        std::sort(rtts.begin(),rtts.end());
        int64_t p95=rtts.empty() ? -1 : rtts[(rtts.size()-1)*95/100];
        result<<"{\"tracking_packets\":"<<tracking_count<<",\"input_values\":"<<input_count
              <<",\"feedback_packets\":"<<feedback_count<<",\"displayed_feedback\":"<<displayed_count
              <<",\"video_frames_sent\":"<<sent_count<<",\"queue_drops\":"<<dropped_count<<",\"network_skips\":"<<network_skips
              <<",\"pending_video_frames\":"<<pending.size()<<",\"clock_offset_ns\":"<<offset
              <<",\"queue_ns\":"<<timings.queue_ns<<",\"send_ns\":"<<timings.send_ns
              <<",\"network_ns\":"<<timings.network_ns<<",\"loss_events\":"<<timings.loss_events
              <<",\"decode_ns\":"<<timings.decode_ns<<",\"decoder_queue_ns\":"<<timings.decoder_queue_ns
              <<",\"vsync_ns\":"<<timings.vsync_ns<<",\"pipeline_ns\":"<<timings.pipeline_ns
              <<",\"frame_interval_ns\":"<<timings.frame_interval_ns
              <<",\"stereo_displays\":"<<timings.stereo_displays<<",\"display_lead_ns\":"<<display_timing.lead_ns()
              <<",\"last_round_trip_ns\":"<<last_rtt<<",\"round_trip_p95_ns\":"<<p95
              <<",\"speaker_packets\":"<<speaker_packets<<",\"speaker_samples\":"<<speaker_samples
              <<",\"microphone_packets\":"<<microphone_packets<<",\"microphone_samples\":"<<microphone_samples
              <<",\"feedback_window_frames\":"<<feedbacks.size()<<'}';
        return result.str();
    }
    void progress() const {
        std::cerr<<"stream: sent="<<sent_count<<" tracking="<<tracking_count
                 <<" feedback="<<feedback_count<<" drops="<<dropped_count<<'\n';
    }
    void feedback_statistics() {
        std::lock_guard lock(mutex);
        std::vector<double> decode,display;
        size_t decoded=0,submitted=0;
        for (const auto& [identity,value]:feedbacks) {
            if (value.received_from_decoder>0) ++decoded;
            if (value.displayed>0) ++submitted;
            if (value.received_from_decoder>value.encode_begin && value.encode_begin>0)
                decode.push_back((value.received_from_decoder-value.encode_begin)/1e6);
            if (value.displayed>value.encode_begin && value.encode_begin>0)
                display.push_back((value.displayed-value.encode_begin)/1e6);
        }
        auto percentile=[](std::vector<double> values,double p) {
            if (values.empty()) return -1.0;
            std::sort(values.begin(),values.end());
            return values[static_cast<size_t>((values.size()-1)*p)];
        };
        std::cout<<"{\"unique_feedback_frames\":"<<feedbacks.size()<<",\"decoded_frames\":"<<decoded
                 <<",\"display_submitted_frames\":"<<submitted<<",\"encode_to_decoded_p50_ms\":"<<percentile(decode,0.5)
                 <<",\"encode_to_decoded_p95_ms\":"<<percentile(decode,0.95)
                 <<",\"encode_to_predicted_display_p50_ms\":"<<percentile(display,0.5)
                 <<",\"encode_to_predicted_display_p95_ms\":"<<percentile(display,0.95)<<"}\n";
    }
};

struct PocketXRStream::Impl {
    std::string pairing_pin, directory;
    PocketXRRemoteCallbacks callbacks;
    std::atomic<bool> stopping{false}, is_connected{false}, enabled{true}, peer_cancelled{false};
    std::atomic<uint64_t> connection_generation{0};
    mutable std::mutex mutex;
    std::mutex join_mutex;
    std::shared_ptr<PeerSession> peer;
    std::string last_statistics="{}";
    std::filesystem::path disconnect_summary;
    std::optional<wivrn::TCPListener> listener;
    std::mutex enable_mutex;
    std::condition_variable enabled_changed;
    std::thread worker;

    Impl(std::string state, PocketXRRemoteCallbacks observer, const std::string& pin)
        : pairing_pin(pin),directory(std::move(state)),callbacks(std::move(observer)) {
        if (pairing_pin.empty()) {
            uint32_t entropy;
            if (RAND_bytes(reinterpret_cast<unsigned char*>(&entropy),sizeof(entropy))!=1)
                throw std::runtime_error("PIN entropy unavailable");
            std::ostringstream value; value<<std::setw(6)<<std::setfill('0')<<(entropy%1000000);
            pairing_pin=value.str();
        }
        if (pairing_pin.size()!=6 || pairing_pin.find_first_not_of("0123456789")!=std::string::npos)
            throw std::runtime_error("PIN must contain six digits");
        std::filesystem::create_directories(directory);
        // Auto counts its own successful connections across protocols.
        if (!callbacks.journal_directory.empty() && callbacks.receivers!=PocketXRRemoteCallbacks::Receivers::Both) {
            disconnect_summary=callbacks.journal_directory+"/transport-disconnect-summary.json";
            invalidate_summary();
        }
        // A temporarily busy WiVRn port must not prevent the ALVR family from starting.
        try { listener.emplace(9757); }
        catch(const std::system_error &error) {
            if(error.code().value()!=EADDRINUSE) throw;
        }
        __android_log_print(ANDROID_LOG_INFO,"PocketXRStream","Receiver listener on port 9757");
        worker=std::thread([this] { run(); });
    }
    std::shared_ptr<PeerSession> current() const { std::lock_guard lock(mutex); return peer; }
    void invalidate_summary() const noexcept {
        if (disconnect_summary.empty()) return;
        std::error_code error;
        std::filesystem::remove(disconnect_summary,error);
        if (error) __android_log_print(ANDROID_LOG_WARN,"PocketXRStream","Cannot clear disconnect summary");
    }
    // A game may wait for reconnection and never destroy its XR instance.
    // Keep the drained peer's statistics separate from the final runtime summary.
    void save_disconnect(std::string_view stats,std::string_view journal) const noexcept {
        if (disconnect_summary.empty() || journal.empty() || !stats.ends_with('}')) return;
        try {
            auto temporary=disconnect_summary;
            temporary+=".tmp";
            std::ofstream output(temporary);
            output<<stats.substr(0,stats.size()-1)<<",\"connection_generations\":"<<connection_generation.load()
                  <<",\"journal\":\""<<journal<<"\"}\n";
            output.close();
            std::error_code error;
            if (output) {
                std::filesystem::rename(temporary,disconnect_summary,error);
                if (!error) return;
            }
            std::filesystem::remove(temporary,error);
        } catch (...) { /* Optional capture failures must not interrupt reconnection. */ }
        __android_log_print(ANDROID_LOG_WARN,"PocketXRStream","Cannot publish disconnect summary");
    }
    void run() {
        while (!stopping) {
            if (!enabled) {
                listener.reset();
                std::unique_lock lock(enable_mutex);
                enabled_changed.wait(lock,[&] { return stopping || enabled; });
                continue;
            }
            try {
                if (!listener) listener.emplace(9757);
                pollfd descriptor{listener->get_fd(),POLLIN,0};
                int status=::poll(&descriptor,1,100);
                if (status<0) { if (errno==EINTR) continue; throw std::system_error(errno,std::generic_category()); }
                if (!(descriptor.revents&POLLIN)) continue;
                peer_cancelled=false;
                if (stopping || !enabled) { peer_cancelled=true; continue; }
                auto [socket,address]=listener->accept(); (void)address;
                invalidate_summary();
                auto session=std::make_shared<PeerSession>(std::move(socket),pairing_pin,directory,peer_cancelled,callbacks);
                { std::lock_guard lock(mutex); peer=session; }
                session->start();
                ++connection_generation;
                is_connected=true;
                if (callbacks.connection) callbacks.connection(true);
                __android_log_print(ANDROID_LOG_INFO,"PocketXRStream","Headset connected with synchronized tracking");
                while (!stopping && enabled && session->healthy()) std::this_thread::sleep_for(50ms);
            } catch (const std::exception& error) {
                if (!stopping) __android_log_print(ANDROID_LOG_ERROR,"PocketXRStream","Connection: %s",error.what());
                if (!listener) std::this_thread::sleep_for(250ms);
            }
            if (auto session=current()) {
                const auto journal=session->stop();
                auto stats=session->statistics_json();
                if (is_connected) save_disconnect(stats,journal);
                std::lock_guard lock(mutex); last_statistics=std::move(stats); peer.reset();
            }
            is_connected=false;
            if (callbacks.connection) callbacks.connection(false);
        }
    }
    void stop() {
        std::lock_guard join_lock(join_mutex);
        { std::lock_guard lock(enable_mutex); stopping=true; }
        enabled_changed.notify_all();
        peer_cancelled=true;
        if (auto session=current()) session->stop();
        if (worker.joinable()) worker.join();
        listener.reset();
    }
    ~Impl() { stop(); }
};

PocketXRStream::PocketXRStream(const std::string& directory, PocketXRRemoteCallbacks callbacks, const std::string& pin)
    : impl(std::make_unique<Impl>(directory,std::move(callbacks),pin)) {}
PocketXRStream::~PocketXRStream() = default;
bool PocketXRStream::pocketxr_receiver() const {
    auto peer=impl->current();
    return peer ? peer->pocketxr_receiver() : impl->callbacks.receivers==PocketXRRemoteCallbacks::Receivers::PocketXR;
}
void PocketXRStream::set_video_queue(unsigned limit) {
    if(connected()) if(auto session=impl->current()) session->set_video_queue(limit);
}
void PocketXRStream::enable_audio(bool speaker,bool mic) {
    if(connected()) if(auto session=impl->current()) session->enable_audio(speaker,mic);
}
bool PocketXRStream::reconfigure_video(pocketxr::Codec codec,uint16_t w,uint16_t h,int hz) {
    auto session=impl->current();
    return connected() && session && session->reconfigure_video(codec,w,h,hz);
}
void PocketXRStream::set_enabled(bool value) {
    { std::lock_guard lock(impl->enable_mutex); impl->enabled=value; if(!value) impl->peer_cancelled=true; }
    impl->enabled_changed.notify_all();
}
const std::string& PocketXRStream::pin() const { return impl->pairing_pin; }
bool PocketXRStream::connected() const { return impl->is_connected; }
uint64_t PocketXRStream::generation() const { return impl->connection_generation; }
bool PocketXRStream::begin_frame(int frame, const Views& views) {
    if (!impl->is_connected) return false;
    auto peer=impl->current(); return peer && peer->begin_frame(frame,views);
}
void PocketXRStream::encoded(const PocketXRCodecPacket& packet) {
    if (packet.eye<0 || packet.eye>1) return;
    // Codec configuration belongs to this connection only. A reconnect
    // creates fresh encoders and can negotiate a different bitstream.
    if (impl->is_connected) if (auto peer=impl->current()) peer->encoded(packet);
}
unsigned PocketXRStream::take_keyframe_request() {
    auto peer=impl->current(); return peer ? peer->take_keyframe_request() : 0;
}
uint64_t PocketXRStream::video_drops() const {
    auto peer=impl->current(); return peer ? peer->video_drops() : 0;
}
PocketXRStreamMetrics PocketXRStream::metrics() const {
    auto peer=impl->current(); return peer ? peer->metrics() : PocketXRStreamMetrics{};
}
bool PocketXRStream::haptic(int hand, int64_t duration, float frequency, float amplitude) {
    auto peer=impl->current(); return peer && peer->haptic(hand,duration,frequency,amplitude);
}
void PocketXRStream::notification(std::string message) {
    if (auto peer=impl->current()) peer->notification(std::move(message));
}
bool PocketXRStream::speaker(std::span<const uint8_t> pcm,int64_t timestamp) {
    auto peer=impl->current(); return peer && peer->speaker(pcm,timestamp);
}
bool PocketXRStream::microphone(bool enabled) {
    auto peer=impl->current(); return peer && peer->microphone(enabled);
}
std::string PocketXRStream::statistics() const {
    std::string result;
    if (auto peer=impl->current()) result=peer->statistics_json();
    else { std::lock_guard lock(impl->mutex); result=impl->last_statistics; }
    if (result.empty() || result.back()!='}') return result;
    result.pop_back();
    if (result.size()>1) result+=',';
    return result+"\"connection_generations\":"+std::to_string(impl->connection_generation.load())+
           ",\"enabled\":"+(impl->enabled?"true":"false")+"}";
}
void PocketXRStream::stop() { impl->stop(); }

#ifndef POCKETXR_STREAM_LIBRARY
int main(int argc,char** argv) {
    try {
        const bool check_receiver=argc>=2 && std::string_view(argv[1])=="--receiver-check";
        if (argc>3) throw std::runtime_error("Usage: pocketxr_stream_server [PIN|--receiver-check [SECONDS]]");
        uint32_t entropy;
        if (RAND_bytes(reinterpret_cast<unsigned char*>(&entropy),sizeof(entropy))!=1) throw std::runtime_error("PIN entropy unavailable");
        std::ostringstream random; random<<std::setw(6)<<std::setfill('0')<<(entropy%1000000);
        std::string pin=argc>1 && !check_receiver ? argv[1] : random.str();
        if (pin.size()!=6 || pin.find_first_not_of("0123456789")!=std::string::npos) throw std::runtime_error("PIN must contain six digits");
        int seconds=argc>2 ? std::stoi(argv[2]) : 20;
        if (seconds<1 || seconds>300) throw std::runtime_error("Duration must be 1..300 seconds");
        std::signal(SIGINT,interrupt); std::signal(SIGTERM,interrupt);
        wivrn::TCPListener listener(9757);
        std::cout<<"PocketXR listening on port 9757; pairing PIN "<<pin<<std::endl;
        auto deadline=Clock::now()+180s;
        while (!interrupted && Clock::now()<deadline) {
            pollfd fd{listener.get_fd(),POLLIN,0};
            int result=::poll(&fd,1,100);
            if (result<0) { if (errno==EINTR) continue; throw std::system_error(errno,std::generic_category()); }
            if (!(fd.revents&POLLIN)) continue;
            auto [tcp,address]=listener.accept();
            // Counts only. No game, real notifications, microphone or pose recording.
            PocketXRRemoteCallbacks callbacks;
            unsigned hand_packets=0, optical=0, contact_frames=0;
            bool cards=false;
            if (check_receiver) {
                callbacks.receivers=PocketXRRemoteCallbacks::Receivers::PocketXR;
                callbacks.configure_video=[&](auto &,auto &,float &,const auto &info,int) {
                    cards=info.variant==pocketxr::notification_variant;
                    return pocketxr::Codec::HEVC;
                };
                callbacks.hand=[&](const auto &packet,int64_t offset) {
                    auto hand=pocketxr::decode_hand(packet,offset);
                    if (!hand) return;
                    ++hand_packets;
                    if (hand->active && !hand->controller) ++optical;
                };
                callbacks.inputs=[&](const auto &packet,int64_t offset) {
                    for (const auto &input:pocketxr::decode_inputs(packet,offset)) {
                        if (input.id>=PocketXRInputId::LeftTriggerTouch && input.id<=PocketXRInputId::YTouch && input.value>0.5f) {
                            ++contact_frames;
                            break;
                        }
                    }
                };
            }
            PeerSession session(std::move(tcp),pin,"private/stream-server",interrupted,std::move(callbacks));
            session.start();
            PocketXRCodecHooks hooks;
            hooks.begin_frame=[&](int frame) {
                if (check_receiver && frame==72)
                    // A synthetic blue and orange 64 px chat icon.
                    session.notification("PXN3\torg.test\t周末骑行 🚲\t明天九点在东门集合，记得带上头盔和水。\t"
                        "iVBORw0KGgoAAAANSUhEUgAAAEAAAABAAgMAAADXB5lNAAAADFBMVEUAAAA4bfb_ihL___8JfFUsAAAAYkl"
                        "EQVR4nGMMZUAFTAyjAngFWBgYGFbBeWGDx2HECoQ1fItgCGsgTgsLSvoIxaKCcRUDA0LR6sHmW3wCLAwM"
                        "DKtZAxhWo6n4j67lDbrAATSB3-i2fEAT-H8ATeAPZU4fLAIAGiIQJPDOOPsAAAAASUVORK5CYII"
                        "\t80\t19\t1\t3\t1\t"+pocketxr::GlassMaterial{}.encode());
                if (check_receiver && frame==288)
                    session.notification("PXN2\torg.test\tPocketXR · 100%\t\t\t60\t30\t0\t1\t0");
                if (check_receiver && frame==504) {
                    pocketxr::GlassMaterial stress;
                    stress.values[0]=38;
                    stress.values[7]=1;
                    session.notification("PXN3\torg.test\tTeam sync\tDesign review in five minutes\t\t100\t55\t3\t2\t0\t"+
                                         stress.encode());
                }
                return session.begin_frame(frame);
            };
            hooks.encoded=[&](const PocketXRCodecPacket& packet){session.encoded(packet);};
            std::vector<std::string> arguments={"pocketxr","video/hevc","1280","1280","72",std::to_string(seconds),"2"};
            std::vector<char*> raw; for (auto& argument:arguments) raw.push_back(argument.data());
            int status=pocketxr_run_codec_probe(raw.size(),raw.data(),true,&hooks);
            session.stop(); session.statistics(); session.feedback_statistics();
            if (check_receiver) {
                std::cout<<"{\"cards_supported\":"<<(cards?"true":"false")<<",\"hand_packets\":"<<hand_packets
                         <<",\"optical_samples\":"<<optical<<",\"contact_frames\":"<<contact_frames<<"}\n";
                if (!cards || session.metrics().stereo_displays==0) return 1;
            }
            return status;
        }
        throw std::runtime_error("No headset connected before deadline");
    } catch (const std::exception& failure) { std::cerr<<"PocketXR: "<<failure.what()<<'\n'; return 1; }
}
#endif
