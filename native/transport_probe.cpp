// SPDX-License-Identifier: GPL-3.0-or-later
// A phone-only WiVRn loopback diagnostic; this does not emulate real tracking
// or validate a headset's microphone, speakers, decoder or display.
#include "stream_transport.h"
#include "receiver_protocol.h"
#include "notification.h"
#include "wivrn_input.h"
#include "wivrn_sockets.h"
#include "secrets.h"
#include "smp.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <poll.h>
#include <thread>
#include <sys/socket.h>
#include <unistd.h>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Incoming = wivrn::to_headset::packets;
using Control = wivrn::typed_socket<wivrn::TCP, Incoming, wivrn::from_headset::packets>;
using Stream = wivrn::typed_socket<wivrn::UDP, Incoming, wivrn::from_headset::packets>;
static int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}
static void require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
template<class Predicate> static void until(Predicate predicate, const char *message) {
    const auto deadline = Clock::now() + 5s;
    while (!predicate()) {
        require(Clock::now() < deadline, message);
        std::this_thread::sleep_for(10ms);
    }
}
static std::vector<uint8_t> pcm(std::size_t samples) {
    std::vector<uint8_t> bytes(samples * sizeof(int16_t));
    for (std::size_t i = 0; i < samples; ++i) {
        const auto value = static_cast<int16_t>((i * 31 + 5000) % 32768);
        std::memcpy(bytes.data() + i * sizeof(value), &value, sizeof(value));
    }
    return bytes;
}
struct StateDirectory {
    std::filesystem::path path;
    explicit StateDirectory(const std::filesystem::path &parent) {
        std::filesystem::create_directories(parent);
        path = parent / ("loopback-state-" + std::to_string(getpid()) + "-" + std::to_string(now_ns()));
        require(std::filesystem::create_directory(path), "Cannot create isolated pairing state");
    }
    ~StateDirectory() { std::error_code error; std::filesystem::remove_all(path, error); }
};

class Client {
    Control control;
    Stream stream{-1};
    bool scene_tracking=false;
    bool hands_requested=false;
    Incoming receive(std::chrono::milliseconds timeout = 5000ms) {
        const auto deadline = Clock::now() + timeout;
        while (Clock::now() < deadline) {
            if (auto packet = control.receive_pending()) return std::move(*packet);
            pollfd descriptor{control.get_fd(), POLLIN, 0};
            const auto status = ::poll(&descriptor, 1, 20);
            if (status < 0) {
                if (errno == EINTR) continue;
                throw std::system_error(errno, std::generic_category());
            }
            if (descriptor.revents & (POLLERR | POLLHUP)) throw wivrn::socket_shutdown{};
            if (descriptor.revents & POLLIN)
                if (auto packet = control.receive()) return std::move(*packet);
        }
        throw std::runtime_error("Loopback packet timeout");
    }
    template<class T> T handshake_packet() {
        auto packet = receive();
        require(std::holds_alternative<T>(packet), "Unexpected loopback handshake packet");
        return std::get<T>(std::move(packet));
    }
    void tracking(int64_t recenter_id=0,bool valid=true) {
        wivrn::from_headset::tracking packet{};
        packet.production_timestamp = packet.timestamp = now_ns();
        if(recenter_id>0) {
            packet.production_timestamp=recenter_id;
            packet.state_flags=wivrn::from_headset::tracking::recentered;
        }
        packet.view_flags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
        if(!valid) packet.view_flags=0;
        for (auto &view : packet.views) {
            view.pose.orientation.w = 1;
            view.fov = {-0.85f, 0.85f, 0.85f, -0.85f};
        }
        packet.views[0].pose.position.x = -0.0315f;
        packet.views[1].pose.position.x = 0.0315f;
        wivrn::from_headset::tracking::pose head{};
        head.device = wivrn::device_id::HEAD;
        head.pose.orientation.w = 1;
        head.pose.position.y = 1.6f;
        head.flags = wivrn::from_headset::orientation_valid | wivrn::from_headset::position_valid;
        if (scene_tracking) {
            // VrApi Scene requires a tracked reference pose, even for a static test camera.
            packet.view_flags |= XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT;
            head.flags |= wivrn::from_headset::orientation_tracked | wivrn::from_headset::position_tracked;
        }
        packet.device_poses.push_back(head);
        control.send(std::move(packet));
    }
    bool service(Incoming &packet) {
        if (auto *sync = std::get_if<wivrn::to_headset::timesync_query>(&packet)) {
            control.send(wivrn::from_headset::timesync_response{sync->query, now_ns()});
            tracking();
            return true;
        }
        return false;
    }
public:
    static sockaddr_in6 address() {
        sockaddr_in6 value{};
        value.sin6_family = AF_INET6;
        value.sin6_addr = in6addr_loopback;
        value.sin6_port = htons(9757);
        return value;
    }
    Client(crypto::key &key, const std::string &pin, bool paired, bool udp=false, bool av1_only=false,
           uint64_t version=wivrn::protocol_version, bool expect_rejection=false, bool scene=false,
           bool cards=false) : control(address()) {
        control.send(wivrn::from_headset::crypto_handshake{
            .protocol_version = version,
            .public_key = key.public_key(), .name = "PocketXR explicit loopback probe"});
        auto greeting = handshake_packet<wivrn::to_headset::crypto_handshake>();
        using Status = wivrn::to_headset::crypto_handshake::crypto_state;
        if (expect_rejection) {
            require(greeting.state==Status::incompatible_version,"Foreign receiver reached pairing");
            return;
        }
        require(greeting.state == (paired ? Status::client_already_paired : Status::pin_needed),
                "Unexpected pairing state");
        if (!paired) {
            crypto::smp check;
            control.send(wivrn::from_headset::pin_check_1{check.step1(pin)});
            auto second = handshake_packet<wivrn::to_headset::pin_check_2>();
            control.send(wivrn::from_headset::pin_check_3{check.step3(second.message)});
            require(check.step5(handshake_packet<wivrn::to_headset::pin_check_4>().message),
                    "Loopback PIN verification failed");
        }
        auto server_key = crypto::key::from_public_key(greeting.public_key);
        secrets keys{key, server_key, paired ? "000000" : pin};
        control.set_aes_key_and_ivs(keys.control_key, keys.control_iv_to_headset, keys.control_iv_from_headset);
        control.send(wivrn::from_headset::crypto_handshake{});
        auto port=handshake_packet<wivrn::to_headset::handshake>().stream_port;
        if(udp) {
            stream=Stream();
            auto remote=address();
            remote.sin6_port=htons(port);
            stream.connect(remote);
            stream.set_aes_key_and_ivs(keys.stream_key,keys.stream_iv_header_to_headset,keys.stream_iv_header_from_headset);
            stream.send(wivrn::from_headset::handshake{});
        } else control.send(wivrn::from_headset::handshake{});
        handshake_packet<wivrn::to_headset::handshake>();
        wivrn::from_headset::headset_info_packet info{};
        info.render_eye_width = info.stream_eye_width = 1280;
        info.render_eye_height = info.stream_eye_height = 1280;
        info.available_refresh_rates = {72};
        if(udp) info.supported_codecs={{wivrn::av1,false},{wivrn::h264,false},{wivrn::raw,false}};
        if(av1_only) info.supported_codecs={{wivrn::av1,false}};
        info.speaker = wivrn::from_headset::headset_info_packet::audio_description{2, 48000};
        info.microphone = wivrn::from_headset::headset_info_packet::audio_description{1, 48000};
        info.system_name = "phone-only synthetic loopback";
        if(cards) {
            info.variant=pocketxr::notification_variant;
            info.hand_tracking=true;
        }
        if (scene) {
            scene_tracking=true;
            info.render_eye_width = info.stream_eye_width = 2064;
            info.render_eye_height = info.stream_eye_height = 2208;
            info.supported_codecs={{wivrn::h265,false}};
        }
        control.send(std::move(info));
    }
    // Discard the encoded stream on localhost. Never invent decode or display
    // timestamps. Sender measurements from this test exclude Wi-Fi and Quest.
    void consume_scene() {
        using Video=wivrn::to_headset::video_stream_description;
        using Shard=wivrn::to_headset::video_stream_data_shard;
        int64_t next=0;
        size_t stage=0;
        constexpr int widths[]={2064,2478,3096,2064};
        unsigned received[2]{};
        try {
            for (;;) {
                const auto now=now_ns();
                if (now>=next) {
                    tracking();
                    next=now+10'000'000;
                }
                auto packet=receive();
                if (service(packet)) continue;
                if (auto video=std::get_if<Video>(&packet)) {
                    require(stage<4 && video->width==widths[stage],"Unexpected Scene size transition");
                    if (stage) require(received[0]>30 && received[1]>30,"Missing stereo data");
                    received[0]=received[1]=0;
                    ++stage;
                    std::cout<<"Phone loopback "<<video->width<<"x"<<video->height<<std::endl;
                } else if (auto shard=std::get_if<Shard>(&packet)) {
                    if (shard->stream_item_idx<2 && shard->shard_idx==0) ++received[shard->stream_item_idx];
                }
            }
        } catch (const wivrn::socket_shutdown &) {
            // The Scene owns the connection and closes it after the final stage.
        } catch (const std::system_error &e) {
            if (e.code().value()!=ECONNRESET && e.code().value()!=EPIPE) throw;
        }
        require(stage==4 && received[0]>30 && received[1]>30,"Incomplete Scene size sequence");
    }
    template<class T> T take() {
        const auto deadline = Clock::now() + 5s;
        while (Clock::now() < deadline) {
            auto packet = receive();
            if (service(packet)) continue;
            if (auto *value = std::get_if<T>(&packet)) return std::move(*value);
        }
        throw std::runtime_error("Expected loopback packet not received");
    }
    template<class Server> void synchronize(Server &server, wivrn::video_codec expected=wivrn::h265) {
        auto video=take<wivrn::to_headset::video_stream_description>();
        require(video.codec[0]==expected && video.codec[1]==expected && video.codec[2]==wivrn::raw,
                "Wire codec mismatch");
        auto audio = take<wivrn::to_headset::audio_stream_description>();
        require(audio.speaker && audio.microphone && audio.speaker->sample_rate == 48000 &&
                audio.speaker->num_channels == 2 && audio.microphone->sample_rate == 48000 &&
                audio.microphone->num_channels == 1, "PCM format negotiation did not match the devices");
        const auto request=take<wivrn::to_headset::tracking_control>();
        auto count=[&](auto device) {
            return std::count_if(request.pattern.begin(),request.pattern.end(),[&](auto item) {
                return item.device==device && item.prediction_ns==request.motions_to_photons;
            });
        };
        hands_requested=count(wivrn::device_id::LEFT_HAND)==1 && count(wivrn::device_id::RIGHT_HAND)==1;
        auto packet = receive();
        while (!service(packet)) packet = receive();
        until([&] { return server.connected(); }, "Server did not accept synchronized loopback tracking");
    }
    void check_controls(PocketXRStream &server,bool cards) {
        require(hands_requested==cards,"Hand tracking capability ignored");
        const std::string sample="PXN1\torg.test\t单车 🚲\t出发啦！\tiVBORw0KGgo";
        server.notification("PXN1\tmalformed");
        server.notification(sample);
        auto toast=take<wivrn::to_headset::server_message>();
        require(toast.msg==(cards?sample:"单车 🚲\n出发啦！"),"Notification format or UTF-8 mismatch");
        const std::string styled="PXN2\torg.test\t标题 🏠\t\t\t60\t10\t3\t1\t0";
        server.notification("PXN2\torg.test\tinvalid\t\t\t60\t10\t3\t999\t0");
        server.notification(styled);
        toast=take<wivrn::to_headset::server_message>();
        require(toast.msg==(cards?styled:"标题 🏠"),"Styled notification negotiation failed");
        const std::string glass="PXN3\torg.test\tLiquid glass\t\t\t80\t50\t2\t3\t0\t"+pocketxr::GlassMaterial{}.encode();
        server.notification(glass);
        toast=take<wivrn::to_headset::server_message>();
        require(toast.msg==(cards?glass:"Liquid glass"),"Glass notification negotiation failed");
        if(!cards) return;
        using Hand=wivrn::from_headset::hand_tracking;
        Hand hand{}; hand.hand=Hand::right; hand.production_timestamp=now_ns(); hand.timestamp=now_ns()+35'000'000;
        for(auto &joint:hand.joints.emplace()) {
            joint.position.y=1.3f; joint.orientation=pack({0,0,0,1}); joint.flags=51; joint.radius=87;
        }
        stream.send(std::move(hand));
        stream.send(wivrn::from_headset::inputs{{{wivrn::device_id::LEFT_THUMBSTICK_TOUCH,1,now_ns()},
                                                {wivrn::device_id::RIGHT_TRIGGER_TOUCH,1,now_ns()}}});
    }
    void microphone(std::span<uint8_t> data, int64_t timestamp) {
        // WiVRn encrypts spans in place; keep the comparison reference intact.
        std::vector<uint8_t> bytes(data.begin(), data.end());
        control.send(wivrn::audio_data{.timestamp = timestamp, .payload = bytes});
    }
    void microphone_burst(std::span<uint8_t> data, std::size_t count) {
        std::vector<std::vector<uint8_t>> bytes(count, std::vector<uint8_t>(data.begin(), data.end()));
        std::vector<wivrn::serialization_packet> packets(count);
        auto timestamp = now_ns();
        for (std::size_t i = 0; i < count; ++i)
            Control::serialize(packets[i], wivrn::audio_data{
                .timestamp = timestamp + static_cast<int64_t>(i), .payload = bytes[i]});
        control.send_many_raw(packets);
    }
    void barrier() {
        take<wivrn::to_headset::application_list>();
    }
    void request_barrier() { control.send(wivrn::from_headset::get_application_list{}); }
    void close() { ::shutdown(control.get_fd(), SHUT_RDWR); }
    void recenter(int64_t id,bool valid=true) { tracking(id,valid); }
    void tracking_update() { tracking(); }
    void check_video(PocketXRStream &server) {
        using Shard=wivrn::to_headset::video_stream_data_shard;
        const bool udp=stream.get_fd()>=0;
        for(int frame=0;frame<2;++frame) {
            std::vector<uint8_t> bytes(frame ? 39997 : 1210);
            for(size_t i=0;i<bytes.size();++i) bytes[i]=i%251;
            PocketXRStream::Views views{};
            views.display_time=now_ns();
            views.pose[1].position.x=.032f;
            views.foveation[0].x={1280};
            require(server.begin_frame(frame,views),"Frame setup failed");
            const auto now=now_ns();
            server.encoded({0,frame,0,now-1000,now,1,bytes.data(),bytes.size()});
            size_t offset=0;
            for(unsigned part=0;offset<bytes.size();++part) {
                Shard shard{};
                if(udp) {
                    auto packet=stream.receive_pending();
                    if(!packet) {
                        pollfd fd{stream.get_fd(),POLLIN,0};
                        require(::poll(&fd,1,1000)==1,"Missing UDP shard");
                        packet=stream.receive();
                    }
                    require(packet.has_value(),"Empty UDP packet");
                    shard=std::get<Shard>(std::move(*packet));
                    require(wivrn::serialized_size(shard)+1+8+8+40<=1500,"Oversize UDP packet");
                } else shard=take<Shard>();
                require(shard.frame_idx==uint64_t(frame) && shard.stream_item_idx==0 && shard.shard_idx==part,
                        "Video sequence changed");
                require(shard.view_info.has_value()==(part==0) &&
                    (part || (shard.view_info->pose[1].position.x==.032f &&
                              shard.view_info->foveation[0].x==views.foveation[0].x)),"Damaged view metadata");
                require(!shard.payload.empty() && offset+shard.payload.size()<=bytes.size() &&
                    std::equal(shard.payload.begin(),shard.payload.end(),bytes.begin()+offset),"Video corruption");
                offset+=shard.payload.size();
                require(shard.timing_info.has_value()==(offset==bytes.size()),"Incorrect last shard");
                if(shard.timing_info) require(shard.timing_info->encode_end-shard.timing_info->encode_begin==1000,
                                              "Incorrect encode time");
            }
        }
        if(!udp) return;
        // No subsequent datagram to trigger POLLIN for the end of the batch.
        std::array<wivrn::serialization_packet,16> packets;
        std::array<wivrn::from_headset::feedback,16> reports{};
        for(size_t i=0;i<reports.size();++i) {
            auto &f=reports[i];
            f.frame_index=i+1;
            f.encode_begin=1'000'000;
            f.send_begin=5'000'000;
            f.received_last_packet=f.sent_to_decoder=10'000'000;
            f.received_from_decoder=16'000'000;
            f.blitted=19'000'000;
            f.displayed=25'000'000;
            Stream::serialize(packets[i],f);
        }
        // The wire send may encrypt borrowed spans in place.
        auto other=reports.front();
        stream.send_many_raw(packets);
        until([&]{return server.metrics().feedback_packets==reports.size();},"UDP reports stranded in receive buffer");
        auto m=server.metrics();
        require(m.network_ns==5'000'000 && m.decode_ns==6'000'000 && m.decoder_queue_ns==3'000'000 &&
                m.pipeline_ns==24'000'000 && !m.loss_events,"Incorrect headset metrics");
        other.stream_index=1;
        stream.send(wivrn::from_headset::feedback(other));
        until([&]{return server.metrics().stereo_displays==1;},"Missing first stereo display");
        other.times_displayed=2;
        other.displayed+=11'000'000;
        other.blitted+=11'000'000;
        stream.send(wivrn::from_headset::feedback(other));
        other.stream_index=0;
        stream.send(wivrn::from_headset::feedback(other));
        until([&]{return server.metrics().feedback_packets==reports.size()+3;},"Missing repeated displays");
        m=server.metrics();
        require(m.stereo_displays==1 && m.pipeline_ns==24'000'000 && m.decoder_queue_ns==3'000'000,
                "Reprojection distorted stereo timing");
        wivrn::from_headset::feedback loss{};
        loss.frame_index=17;
        loss.stream_index=1;
        stream.send(wivrn::from_headset::feedback(loss));
        until([&]{return server.metrics().loss_events==1;},"Missing right eye loss");
        require(server.take_keyframe_request()==2 && !server.take_keyframe_request(),
                "Loss must refresh only the right eye once");
        stream.send(wivrn::from_headset::feedback(loss));
        loss.frame_index=18;
        stream.send(wivrn::from_headset::feedback(loss));
        loss.stream_index=0;
        stream.send(wivrn::from_headset::feedback(loss));
        until([&]{return server.metrics().feedback_packets==reports.size()+7;},"Missing loss reports");
        require(server.metrics().loss_events==3 && server.take_keyframe_request()==3,
                "Loss reports must coalesce per eye");
    }
};

#ifdef POCKETXR_AUTO_PROBE
#include "stream_backend.h"
int main(int argc,char **argv) {
    try {
        require(argc==2,"Usage: pocketxr_auto_probe output-directory");
        StateDirectory state{argv[1]};
        PocketXRBackendConfig config{};
        config.state_directory=state.path.string();config.headset_address="127.0.0.1";
        config.headset_model="Meta Quest 3";
        std::atomic<int> connected=0,configured=0,committed=0,button=0,mics=0,centers=0;
        std::atomic<uint64_t> tracking=0;
        std::atomic<bool> valid=true;
        PocketXRBackendCallbacks cb{};
        cb.configure_video=[&](auto &,auto &,auto &,auto &peer) {
            ++configured;
            if(peer.wivrn_decoders) peer.encoder.codec=pocketxr::choose_codec(0,7,peer.wivrn_decoders);
        };
        cb.commit_video=[&](const auto &){++committed;};
        cb.connection=[&](bool value) {if(value) ++connected;};
        cb.tracking=[&](const auto &pose) {
            if(pose.source_timestamp_ns==123456789 || pose.source_timestamp_ns==234567890) {
                if(pose.head.pose.position.y!=1.5f || !pose.grip[0].flags || !pose.grip[1].flags) valid=false;
                tracking=pose.source_timestamp_ns;
            }
        };
        cb.inputs=[&](auto inputs) {
            using enum PocketXRInputId;
            auto down=[&](PocketXRInputId id) {
                return std::any_of(inputs.begin(),inputs.end(),[id](auto &v){ return v.id==id && v.value==1.f; });
            };
            if(down(A)) {
                if(!down(ATouch) || !down(LeftStickTouch) || !down(LeftRestTouch) || !down(RightTriggerTouch) ||
                   down(LeftStickClick) || down(RightStickTouch) || down(LeftTriggerTouch)) valid=false;
                ++button;
            }
        };
        cb.microphone=[&](auto bytes,int64_t time) {
            if(time<=0 || bytes.size()!=960 || !std::all_of(bytes.begin(),bytes.end(),[](auto b){return b==0x55;})) valid=false;
            ++mics;
        };
        cb.recenter=[&](int64_t id) {
            if(id<=0 || !tracking.load()) return false;
            ++centers;return true;
        };
        auto server=pocketxr_create_backend(PocketXRProtocol::Auto,config,std::move(cb));
        auto speaker=pcm(960);
        const std::vector<uint8_t> codec{0,0,0,1,64,1,8};
        std::vector<uint8_t> payload(39997);
        for(size_t i=0;i<payload.size();++i) payload[i]=i%251;
        auto check_drop=[&] {
            require(server->video_drops()==0,"Drops leaked across connections");
            // Submit an encoded picture without a corresponding pose. Never send it to the peer.
            server->encoded({0,9999,0,0,0,0,payload.data(),payload.size()});
            require(server->video_drops()==1 && server->take_keyframe_request()==1,"Wrong stream for dropped reference");
            PocketXRFrameViews dependent{};dependent.source_timestamp_ns=123456789;
            require(server->begin_frame(10000,dependent),"Dependent frame has no view");
            server->encoded({0,10000,0,0,0,0,payload.data(),payload.size()});
            require(server->video_drops()==2,"Dependent HEVC picture escaped before IDR");
        };
        for(int round=1;round<=2;++round) {
            const uint64_t stamp=round==1?123456789:234567890;
            until([&]{return server->connected() && connected==round;},"No protocol selection");
            require(server->name()==(round==1?"alvr":"alxr") && server->generation()==static_cast<uint64_t>(round),
                    "Wrong protocol or epoch after aborted handshake");
            require(server->video_layout()==PocketXRVideoLayout::SideBySide,"Stereo layout mismatch");
            require(server->microphone(true),"Microphone enable failed");
            until([&]{return tracking==stamp && button>=round && mics>=round && centers>=round;},"Missing incoming media or input");
            require(valid && server->take_keyframe_request()==1,"Invalid tracking, touch, microphone or packed IDR");
            check_drop();
            require(server->speaker(speaker,now_ns()) && server->haptic(0,10000000,80,.25f)
                    && server->haptic(1,20000000,100,.5f),"Outgoing media rejected");
            PocketXRFrameViews frame{};frame.source_timestamp_ns=stamp;
            require(server->begin_frame(round,frame),"Frame rejected");
            server->encoded({0,-1,0,0,0,2,codec.data(),codec.size()});
            server->encoded({0,round,0,0,0,1,payload.data(),payload.size()});
            until([&]{return !server->connected();},"Peer did not disconnect");
            tracking=0;
        }
        auto key=crypto::key::generate_x448_keypair();
        until([&]{return server->name()=="auto";},"Discovery did not resume");
        std::this_thread::sleep_for(150ms);
        Client client{key,server->pin(),false,false,true};
        client.synchronize(*server,wivrn::av1);
        require(server->video_encoder().codec==pocketxr::Codec::AV1,"Automatic protocol lost negotiated codec");
        require(server->name()=="wivrn" && server->generation()==3 && server->video_layout()==PocketXRVideoLayout::IndependentEyes,
                "WiVRn did not resume after ALXR");
        require(configured==4 && committed==3 && connected==3 && valid,"Candidate leaked or overlapped");
        check_drop();
        // Loss on the left must not suppress the intact right stream.
        server->encoded({1,10000,0,0,0,0,payload.data(),32});
        auto right=client.take<wivrn::to_headset::video_stream_data_shard>();
        require(right.stream_item_idx==1 && right.frame_idx==10000,"Intact eye suppressed");
        require(server->begin_frame(10001,{}),"Recovery frame has no view");
        server->encoded({0,10001,0,0,0,1,payload.data(),32});
        auto left=client.take<wivrn::to_headset::video_stream_data_shard>();
        require(left.stream_item_idx==0 && left.frame_idx==10001,"WiVRn did not recover on IDR");
        server->encoded({1,9999,0,0,0,0,payload.data(),32});
        require(server->take_keyframe_request()==2,"Auto selector lost right eye recovery");
        server->encoded({0,9999,0,0,0,0,payload.data(),32});
        server->encoded({1,9999,0,0,0,0,payload.data(),32});
        server->encoded({1,10001,0,0,0,1,payload.data(),32});
        right=client.take<wivrn::to_headset::video_stream_data_shard>();
        require(right.stream_item_idx==1 && right.frame_idx==10001 && server->take_keyframe_request()==1,
                "Queued IDR did not clear precisely its own request");
        require(server->haptic(1,20000000,100,.5f),"WiVRn haptic failed");
        require(client.take<wivrn::to_headset::haptics>().amplitude==.5f,"Wrong WiVRn haptic");
        // Observe a real connection attempt rather than using the selector's name as proof.
        int listener=::socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
        int reuse=1;
        sockaddr_in local{};
        local.sin_family=AF_INET;local.sin_port=htons(9943);local.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        require(listener>=0 && setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&reuse,sizeof(reuse))==0 &&
                ::bind(listener,reinterpret_cast<sockaddr *>(&local),sizeof(local))==0 && ::listen(listener,1)==0,
                "Cannot observe ALVR rediscovery");
        pollfd event{listener,POLLIN,0};
        require(::poll(&event,1,750)==0,"ALVR still probing while WiVRn owns the stream");
        client.close();
        until([&]{return !server->connected() && server->name()=="auto";},"Discovery did not resume after WiVRn");
        require(::poll(&event,1,2000)==1 && (event.revents&POLLIN),"ALVR did not resume after WiVRn");
        ::close(listener);
        // Reuse the key from WiVRn. PocketXR must still require its own PIN.
        Client receiver{key,server->pin(),false,false,true,pocketxr::receiver_version};
        receiver.synchronize(*server,wivrn::av1);
        require(server->name()=="pocketxr" && server->generation()==4 && connected==4 && committed==4,
                "PocketXR did not take ownership in compatibility mode");
        receiver.close();
        until([&]{return !server->connected();},"PocketXR did not disconnect");
        server->stop();
        std::cout<<"{\"success\":true,\"mode\":\"local_auto_loopback\",\"aborted_handshake_recovered\":true,"
            "\"exclusive_and_resumed_both_directions\":true,\"drop_counter_and_idr_checked\":true,"
            "\"dependent_images_suppressed\":true,\"independent_eye_recovery\":true,\"alvr_alxr_touch\":true,"
            "\"order\":[\"alvr\",\"alxr\",\"wivrn\",\"pocketxr\"],\"microphone_packets\":"<<mics<<",\"recenter_requests\":"<<centers
            <<",\"transport\":"<<server->statistics()<<"}\n";
        return 0;
    } catch(const std::exception &error) {
        std::cerr<<"Auto probe: "<<error.what()<<'\n';return 1;
    }
}
#else
int main(int argc, char **argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--scene-sizes") {
            std::string pin;
            require(bool(std::getline(std::cin,pin)) && pin.size()==6,"Expected the isolated Scene pairing PIN");
            auto key=crypto::key::generate_x448_keypair();
            Client client{key,pin,false,false,false,pocketxr::receiver_version,false,true};
            client.consume_scene();
            return 0;
        }
        require(argc == 2, "Usage: pocketxr_transport_probe output-directory");
        StateDirectory state{argv[1]};
        auto expected_microphone = pcm(480);
        auto expected_speaker = pcm(960);
        std::atomic<uint64_t> microphone_samples{0}, connects{0}, disconnects{0};
        std::atomic<bool> microphone_matches{true};
        std::atomic<uint64_t> recenter_attempts{0},recenter_requests{0};
        std::atomic<bool> accept_recenter{false};
        PocketXRRemoteCallbacks callbacks{};
        callbacks.speaker = true;
        callbacks.configure_video=[](auto &,auto &,auto &,const auto &,int decoders) {
            return pocketxr::choose_codec(0,3,decoders);
        };
        callbacks.connection = [&](bool connected) { if (connected) ++connects; else ++disconnects; };
        callbacks.recenter = [&](int64_t id) {
            require(id>0,"Invalid recenter request ID");
            ++recenter_attempts;
            if(!accept_recenter) return false;
            ++recenter_requests; return true;
        };
        callbacks.microphone = [&](const wivrn::audio_data &packet, int64_t) {
            if (packet.payload.size() != expected_microphone.size() ||
                !std::equal(packet.payload.begin(), packet.payload.end(), expected_microphone.begin()))
                microphone_matches = false;
            microphone_samples += packet.payload.size() / 2;
        };
        PocketXRStream server{state.path.string(), callbacks, "594061"};
        auto key = crypto::key::generate_x448_keypair();
        uint64_t speaker_frames = 0, haptics = 0;
        for (int round = 0; round < 2; ++round) {
            Client client{key, server.pin(), round != 0, round==1};
            client.synchronize(server,round ? wivrn::h264 : wivrn::h265);
            client.check_video(server);
            accept_recenter=false;
            const auto recenter_id=now_ns();
            client.recenter(recenter_id,false);
            client.request_barrier(); client.barrier();
            require(recenter_requests==static_cast<uint64_t>(round),"Recenter used invalid tracking");
            const auto attempts=recenter_attempts.load();
            client.tracking_update(); client.request_barrier(); client.barrier();
            require(recenter_attempts>attempts && recenter_requests==static_cast<uint64_t>(round),
                    "Pending recenter did not retry after valid tracking");
            accept_recenter=true;
            client.tracking_update(); client.request_barrier(); client.barrier();
            require(recenter_requests==static_cast<uint64_t>(round+1),"Deferred recenter did not reach the runtime");
            client.recenter(recenter_id); client.recenter(recenter_id-1);
            client.request_barrier(); client.barrier();
            require(recenter_requests==static_cast<uint64_t>(round+1),"Duplicate or reordered recenter was delivered twice");
            require(server.generation() == static_cast<uint64_t>(round + 1), "Reconnect generation did not advance");
            require(!server.speaker(std::span<const uint8_t>(expected_speaker).first(1), now_ns()),
                    "Malformed speaker PCM was accepted");
            require(server.speaker(expected_speaker, now_ns()), "Speaker PCM was rejected");
            auto speaker = client.take<wivrn::audio_data>();
            require(speaker.timestamp > 0 && speaker.payload.size() == expected_speaker.size() &&
                    std::equal(speaker.payload.begin(), speaker.payload.end(), expected_speaker.begin()),
                    "Encrypted speaker PCM did not survive the wire roundtrip");
            speaker_frames += speaker.payload.size() / 4;
            require(server.microphone(true), "Microphone could not be enabled");
            auto enabled = client.take<wivrn::to_headset::feature_control>();
            require(enabled.f == wivrn::to_headset::feature_control::microphone && enabled.state,
                    "Microphone enable was not delivered");
            // A single send holds many framed messages, exercising the TCP
            // receiver's buffered-message drain rather than one packet/read.
            client.microphone_burst(expected_microphone, 32);
            client.request_barrier(); client.barrier();
            require(microphone_samples == static_cast<uint64_t>((round + 1) * 32 * 480) && microphone_matches,
                    "Microphone PCM did not survive the encrypted roundtrip");
            client.microphone(std::span<uint8_t>(expected_microphone).first(1), now_ns());
            std::vector<uint8_t> oversized(9602);
            client.microphone(oversized, now_ns());
            client.microphone(expected_microphone, 0);
            client.request_barrier(); client.barrier();
            require(microphone_samples == static_cast<uint64_t>((round + 1) * 32 * 480),
                    "Malformed microphone PCM reached the enabled consumer");
            require(server.microphone(false), "Microphone could not be disabled");
            auto disabled = client.take<wivrn::to_headset::feature_control>();
            require(!disabled.state, "Microphone disable was not delivered");
            client.microphone(expected_microphone, now_ns());
            client.request_barrier(); client.barrier();
            require(microphone_samples == static_cast<uint64_t>((round + 1) * 32 * 480),
                    "Malformed or disabled microphone PCM reached the consumer");
            require(!server.haptic(2, 20'000'000, 100, 0.5f), "Invalid haptic hand was accepted");
            require(server.haptic(1, 20'000'000, 100, 0.5f), "Haptic command was rejected");
            auto haptic = client.take<wivrn::to_headset::haptics>();
            require(haptic.id == wivrn::device_id::RIGHT_CONTROLLER_HAPTIC && haptic.amplitude == 0.5f,
                    "Haptic command changed on the wire");
            ++haptics;
            client.close();
            until([&] { return !server.connected(); }, "Disconnected peer did not release the server");
        }
        server.stop();
        require(connects == 2 && disconnects >= 2, "Connection callbacks did not complete");
        const auto snapshot=state.path/"transport-disconnect-summary.json";
        require(!std::filesystem::exists(snapshot),"Unexpected disconnect summary without a capture");
        callbacks.journal_directory=state.path.string();
        callbacks.receivers=PocketXRRemoteCallbacks::Receivers::PocketXR;
        std::atomic<bool> hand_seen=false,touch_seen=false;
        callbacks.hand=[&](const auto &wire,int64_t offset) {
            auto hand=pocketxr::decode_hand(wire,offset);
            hand_seen=hand && hand->side==1 && hand->active && !hand->controller &&
                      hand->joints[25].pose.pose.position.y==1.3f && hand->joints[25].pose.flags==15;
        };
        callbacks.inputs=[&](const auto &wire,int64_t offset) {
            auto inputs=pocketxr::decode_inputs(wire,offset);
            touch_seen=inputs[size_t(PocketXRInputId::LeftStickTouch)].value==1 &&
                       inputs[size_t(PocketXRInputId::RightTriggerTouch)].value==1 &&
                       !inputs[size_t(PocketXRInputId::LeftStickClick)].value;
        };
        PocketXRStream exclusive{state.path.string(),callbacks,"583102"};
        for (auto version : {wivrn::protocol_version, uint64_t{0}}) {
            Client rejected{key,"",false,false,false,version,true};
            require(!exclusive.connected() && !exclusive.generation(),"Foreign receiver claimed session");
        }
        for (int round=0; round<2; ++round) {
            Client client{key,exclusive.pin(),round==1,round==1,false,pocketxr::receiver_version,false,false,round==1};
            client.synchronize(exclusive,round ? wivrn::h264 : wivrn::h265);
            require(!std::filesystem::exists(snapshot),"Stale disconnect summary during an active session");
            require(exclusive.pocketxr_receiver(),"Incorrect receiver identity");
            client.check_controls(exclusive,round==1);
            if(round==1) until([&]{return hand_seen && touch_seen;},"Missing hand joints or contact");
            client.check_video(exclusive);
            const auto reports=exclusive.metrics().feedback_packets;
            client.close();
            until([&]{return !exclusive.connected();},"PocketXR failed to disconnect");
            std::ifstream summary(snapshot);
            std::string record;
            require(std::getline(summary,record) && record.ends_with("\"}") &&
                    record.find("\"connection_generations\":"+std::to_string(round+1)+",")!=std::string::npos &&
                    record.find("\"feedback_packets\":"+std::to_string(reports)+",")!=std::string::npos,
                    "Missing or incorrect disconnect counters");
            constexpr std::string_view key_name="\"journal\":\"";
            const auto index=record.find(key_name);
            require(index!=std::string::npos,"Missing feedback journal name");
            const auto name=record.substr(index+key_name.size(),record.size()-index-key_name.size()-2);
            require(name.starts_with("feedback-") && name.ends_with(".jsonl") && name.find('/')==std::string::npos,
                    "Expected a feedback journal basename");
            std::ifstream feedback(state.path/name);
            uint64_t rows=0;
            while(std::getline(feedback,record)) ++rows;
            require(feedback.eof() && rows==reports,"Disconnect summary precedes feedback flush");
        }
        exclusive.stop();
        std::cout << "{\"success\":true,\"pocketxr_exclusive\":true,\"diagnostic_only\":true,\"mode\":\"phone_tcp_udp_loopback\","
            "\"notifications_legacy_and_card\":true,\"optical_hand_and_touch\":true,"
            "\"udp_batch_and_video_verified\":true,\"disconnect_summary_verified\":true,"
            "\"real_headset_verified\":false,\"encrypted_pairing\":true,\"paired_reconnect\":true,"
            "\"tcp_coalesced_audio_verified\":true,"
            "\"recenter_flag_and_retry_verified\":true,\"recenter_requests\":"<<recenter_requests<<","
            "\"speaker_frames\":" << speaker_frames << ",\"microphone_samples\":" << microphone_samples
            << ",\"microphone_disable_and_bounds_verified\":true,\"haptic_commands\":" << haptics
            << ",\"transport\":" << server.statistics() << "}\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "Transport probe: " << error.what() << '\n';
        return 1;
    }
}
#endif
