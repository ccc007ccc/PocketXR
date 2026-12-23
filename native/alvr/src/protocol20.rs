//! ALVR v20 wire handling, using its public packets, sockets and session schema.
use super::*;
use common20::{ConnectionError, DeviceMotion};
use packets20::{
    AUDIO, ClientConnectionResult, ClientControlPacket, DecoderInitializationConfig, HAPTICS,
    Haptics, NegotiatedStreamingConfig, STATISTICS, ServerControlPacket, TRACKING,
    Tracking as WireTracking, VIDEO, VideoPacketHeader,
};
use session20::{CodecType, SocketBufferSize, SocketProtocol};
use std::time::Instant;

fn device(motion: &DeviceMotion) -> Pose {
    valid_pose(Pose {
        orientation: motion.pose.orientation.to_array(),
        position: motion.pose.position.to_array(),
        linear_velocity: motion.linear_velocity.to_array(),
        angular_velocity: motion.angular_velocity.to_array(),
        flags: 63,
    })
}
fn controls(ctx: &Context, packet: ClientControlPacket) {
    match packet {
        ClientControlPacket::ViewsConfig(views) => {
            let mut state = ctx.views.lock().unwrap();
            state.0[0].position[0] = -views.ipd_m / 2.;
            state.0[1].position[0] = views.ipd_m / 2.;
            for i in 0..2 {
                state.1[i] = Fov {
                    left: views.fov[i].left,
                    right: views.fov[i].right,
                    up: views.fov[i].up,
                    down: views.fov[i].down,
                };
            }
        }
        ClientControlPacket::PlayspaceSync(_) => ctx.recenter(),
        ClientControlPacket::RequestIdr | ClientControlPacket::VideoErrorReport => {
            ctx.request_idr()
        }
        ClientControlPacket::Buttons(entries) => {
            const PATHS: [&str; 25] = [
                "/user/hand/left/input/trigger/value",
                "/user/hand/right/input/trigger/value",
                "/user/hand/left/input/squeeze/value",
                "/user/hand/right/input/squeeze/value",
                "/user/hand/left/input/thumbstick/x",
                "/user/hand/left/input/thumbstick/y",
                "/user/hand/right/input/thumbstick/x",
                "/user/hand/right/input/thumbstick/y",
                "/user/hand/left/input/thumbstick/click",
                "/user/hand/right/input/thumbstick/click",
                "/user/hand/right/input/a/click",
                "/user/hand/right/input/b/click",
                "/user/hand/left/input/x/click",
                "/user/hand/left/input/y/click",
                "/user/hand/left/input/menu/click",
                "/user/hand/left/input/trigger/touch",
                "/user/hand/right/input/trigger/touch",
                "/user/hand/left/input/thumbstick/touch",
                "/user/hand/right/input/thumbstick/touch",
                "/user/hand/left/input/thumbrest/touch",
                "/user/hand/right/input/thumbrest/touch",
                "/user/hand/right/input/a/touch",
                "/user/hand/right/input/b/touch",
                "/user/hand/left/input/x/touch",
                "/user/hand/left/input/y/touch",
            ];
            let inputs: Vec<_> = entries
                .into_iter()
                .filter_map(|entry| {
                    let id = PATHS
                        .iter()
                        .position(|p| common20::hash_string(p) == entry.path_id)?
                        as u32;
                    let value = match entry.value {
                        packets20::ButtonValue::Binary(v) => {
                            if v {
                                1.
                            } else {
                                0.
                            }
                        }
                        packets20::ButtonValue::Scalar(v) => v,
                    };
                    value.is_finite().then_some(Input {
                        id,
                        value,
                        timestamp_ns: now_ns(),
                    })
                })
                .collect();
            ctx.input(&inputs);
        }
        _ => {}
    }
}
pub fn session(
    ctx: &Context,
    socket: TcpStream,
    ip: IpAddr,
    hello: ClientConnectionResult,
) -> Result<(), String> {
    let ClientConnectionResult::ConnectionAccepted {
        streaming_capabilities: Some(legacy),
        display_name,
        ..
    } = hello
    else {
        return Err("No active ALVR streaming capabilities".into());
    };
    if !display_name.is_empty() {
        *ctx.peer_model.lock().unwrap() = display_name;
    }
    let caps =
        packets20::decode_video_streaming_capabilities(&legacy).map_err(|e| e.to_string())?;
    let (w, h, hz) = ctx.configure(
        20,
        caps.default_view_resolution.x,
        caps.default_view_resolution.y,
        &caps.supported_refresh_rates,
        caps.microphone_sample_rate,
    )?;
    let mut value =
        serde_json::to_value(session20::SessionConfig::default()).map_err(|e| e.to_string())?;
    let settings = &mut value["session_settings"];
    set_choice(
        &mut settings["video"]["preferred_codec"],
        serde_json::to_value(CodecType::Hevc).unwrap(),
    );
    for name in [
        "foveated_encoding",
        "color_correction",
        "upscaling",
        "passthrough",
    ] {
        make_switch(&mut settings["video"][name], false);
    }
    settings["video"]["max_buffering_frames"] = 1.0.into();
    make_switch(&mut settings["audio"]["game_audio"], ctx.config.game_audio);
    make_switch(&mut settings["audio"]["microphone"], ctx.config.headset_mic);
    make_switch(&mut settings["headset"]["controllers"], true);
    // The v20 UDP endpoints both bind 9944; local peers must use TCP.
    let protocol = if ctx.config.transport == "tcp" || ip.is_loopback() {
        SocketProtocol::Tcp
    } else {
        SocketProtocol::Udp
    };
    set_choice(
        &mut settings["connection"]["stream_protocol"],
        serde_json::to_value(protocol).unwrap(),
    );
    settings["connection"]["stream_port"] = ctx.config.stream_port.into();
    let mut session: session20::SessionConfig =
        serde_json::from_value(value).map_err(|e| e.to_string())?;
    session.openvr_config.eye_resolution_width = w;
    session.openvr_config.eye_resolution_height = h;
    session.openvr_config.target_eye_resolution_width = w;
    session.openvr_config.target_eye_resolution_height = h;
    session.openvr_config.controllers_enabled = true;
    let negotiated = NegotiatedStreamingConfig {
        view_resolution: common20::glam::UVec2::new(w, h),
        refresh_rate_hint: hz,
        game_audio_sample_rate: 48000,
        enable_foveated_encoding: false,
        use_multimodal_protocol: false,
        use_full_range: false,
        encoding_gamma: 1.0,
        enable_hdr: false,
        wired: false,
    };
    let mut control =
        sockets20::ProtoControlSocket::from_stream(socket).map_err(|e| e.to_string())?;
    control
        .send(&packets20::encode_stream_config(&session, &negotiated).map_err(|e| e.to_string())?)
        .map_err(|e| e.to_string())?;
    let (mut sender, mut receiver) = control
        .split::<ServerControlPacket, ClientControlPacket>(Duration::from_millis(50))
        .map_err(|e| e.to_string())?;
    sender
        .send(&ServerControlPacket::StartStream)
        .map_err(|e| e.to_string())?;
    let deadline = Instant::now() + Duration::from_secs(5);
    while ctx.running() {
        if Instant::now() >= deadline {
            return Err("ALVR StreamReady timed out".into());
        }
        match receiver.recv(Duration::from_millis(100)) {
            Ok(ClientControlPacket::StreamReady) => break,
            Ok(packet) => controls(ctx, packet),
            Err(ConnectionError::TryAgain(_)) if Instant::now() < deadline => continue,
            Err(e) => return Err(e.to_string()),
        }
    }
    if !ctx.running() {
        return Ok(());
    }
    let mut stream = sockets20::StreamSocketBuilder::connect_to_client(
        Duration::from_secs(3),
        ip,
        ctx.config.stream_port,
        protocol,
        None,
        SocketBufferSize::Custom(2 * 1024 * 1024),
        SocketBufferSize::Custom(2 * 1024 * 1024),
        1400,
    )
    .map_err(|e| e.to_string())?;
    let mut video = stream.request_stream::<VideoPacketHeader>(VIDEO);
    let mut audio = stream.request_stream::<()>(AUDIO);
    let mut haptics = stream.request_stream::<Haptics>(HAPTICS);
    let mut tracking = stream.subscribe_to_stream::<WireTracking>(TRACKING, 16);
    let mut microphone = stream.subscribe_to_stream::<()>(AUDIO, 16);
    let mut statistics = stream.subscribe_to_stream::<packets20::ClientStatistics>(STATISTICS, 16);
    ctx.connection(true);
    let live = AtomicBool::new(true);
    thread::scope(|scope| {
        scope.spawn(|| {
            while ctx.running() && live.load(Ordering::Acquire) {
                match stream.recv() {
                    Ok(_) | Err(ConnectionError::TryAgain(_)) => {}
                    Err(e) => {
                        ctx.error(e);
                        live.store(false, Ordering::Release);
                    }
                }
            }
        });
        scope.spawn(|| {
            let mut last = Instant::now();
            while ctx.running() && live.load(Ordering::Acquire) {
                match receiver.recv(Duration::from_millis(50)) {
                    Ok(packet) => {
                        last = Instant::now();
                        controls(ctx, packet);
                    }
                    Err(ConnectionError::TryAgain(_))
                        if last.elapsed() < Duration::from_secs(3) => {}
                    Err(e) => {
                        ctx.error(e);
                        live.store(false, Ordering::Release);
                    }
                }
            }
        });
        scope.spawn(|| {
            while ctx.running() && live.load(Ordering::Acquire) {
                match tracking.recv(Duration::from_millis(50)) {
                    Ok(data) => {
                        if let Ok((packet, _)) = data.get() {
                            let mut head = Pose::default();
                            let mut grip = [Pose::default(); 2];
                            for (id, motion) in packet.device_motions {
                                if id == *common20::HEAD_ID {
                                    head = device(&motion);
                                } else if id == *common20::HAND_LEFT_ID {
                                    grip[0] = device(&motion);
                                } else if id == *common20::HAND_RIGHT_ID {
                                    grip[1] = device(&motion);
                                }
                            }
                            ctx.update_tracking(
                                packet.target_timestamp.as_nanos() as u64,
                                head,
                                grip,
                            );
                        }
                    }
                    Err(ConnectionError::TryAgain(_)) => {}
                    Err(e) => {
                        ctx.error(e);
                        live.store(false, Ordering::Release);
                    }
                }
            }
        });
        scope.spawn(|| {
            while ctx.running() && live.load(Ordering::Acquire) {
                match microphone.recv(Duration::from_millis(50)) {
                    Ok(data) => {
                        if let Ok((_, bytes)) = data.get() {
                            ctx.microphone(bytes)
                        }
                    }
                    Err(ConnectionError::TryAgain(_)) => {}
                    Err(e) => {
                        ctx.error(e);
                        live.store(false, Ordering::Release);
                    }
                }
            }
        });
        scope.spawn(|| {
            while ctx.running() && live.load(Ordering::Acquire) {
                match statistics.recv(Duration::from_millis(50)) {
                    Ok(data) => {
                        if let Ok(report) = data.get_header() {
                            ctx.timings.lock().unwrap().report20(&report);
                            ctx.feedback(!report.video_decode.is_zero());
                        }
                    }
                    Err(ConnectionError::TryAgain(_)) => {}
                    Err(e) => {
                        ctx.error(e);
                        live.store(false, Ordering::Release);
                    }
                }
            }
        });
        let result = (|| {
            let mut keepalive = Instant::now();
            let mut revision = 0;
            while ctx.running() && live.load(Ordering::Acquire) {
                if keepalive.elapsed() >= Duration::from_millis(500) {
                    sender
                        .send(&ServerControlPacket::KeepAlive)
                        .map_err(|e| e.to_string())?;
                    keepalive = Instant::now();
                }
                let current = ctx.codec_revision.load(Ordering::Acquire);
                if current != revision {
                    let codec = ctx.codec.lock().unwrap().clone();
                    if !codec.is_empty() {
                        sender
                            .send(&ServerControlPacket::DecoderConfig(
                                DecoderInitializationConfig {
                                    codec: CodecType::Hevc,
                                    config_buffer: codec,
                                },
                            ))
                            .map_err(|e| e.to_string())?;
                        revision = current;
                    }
                }
                let (picture, sounds, vibrations) = ctx.queues.lock().unwrap().take_pending();
                for packet in sounds {
                    let mut buffer = audio.get_buffer(&()).map_err(|e| e.to_string())?;
                    buffer
                        .get_range_mut(0, packet.len())
                        .copy_from_slice(&packet);
                    audio.send(buffer).map_err(|e| e.to_string())?;
                    ctx.speaker_sent
                        .fetch_add((packet.len() / 4) as u64, Ordering::Relaxed);
                }
                for packet in vibrations {
                    let id = if packet.hand == 0 {
                        *common20::HAND_LEFT_ID
                    } else {
                        *common20::HAND_RIGHT_ID
                    };
                    haptics
                        .send_header(&Haptics {
                            device_id: id,
                            duration: packet.duration,
                            frequency: packet.frequency,
                            amplitude: packet.amplitude,
                        })
                        .map_err(|e| e.to_string())?;
                    ctx.haptics_sent.fetch_add(1, Ordering::Relaxed);
                }
                if let Some(packet) = picture {
                    let begin = now_ns();
                    let _ = packet.frame;
                    let mut buffer = video
                        .get_buffer(&VideoPacketHeader {
                            timestamp: Duration::from_nanos(packet.timestamp),
                            is_idr: packet.flags & 1 != 0,
                        })
                        .map_err(|e| e.to_string())?;
                    buffer
                        .get_range_mut(0, packet.bytes.len())
                        .copy_from_slice(&packet.bytes);
                    video.send(buffer).map_err(|e| e.to_string())?;
                    ctx.sent(&packet, begin);
                }
                let guard = ctx.queues.lock().unwrap();
                // Match the wake predicate under the queue lock so arriving frames cannot miss a wakeup.
                let _ = ctx
                    .wake
                    .wait_timeout_while(guard, Duration::from_millis(50), |q| {
                        q.video.is_empty()
                            && q.audio.is_empty()
                            && q.haptics.is_empty()
                            && current == ctx.codec_revision.load(Ordering::Acquire)
                            && ctx.running()
                            && live.load(Ordering::Acquire)
                    });
            }
            Ok::<_, String>(())
        })();
        live.store(false, Ordering::Release);
        result
    })
}
