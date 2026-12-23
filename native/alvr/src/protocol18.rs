//! ALXR's pinned 18.30 wire handling, using its original async socket components.
use super::*;
use session18::{SocketBufferSize, SocketProtocol};
use sockets18::{
    AUDIO, ClientConfigPacket, ClientControlPacket, HAPTICS, Haptics, HeadsetInfoPacket, INPUT,
    Input as WireInput, ServerControlPacket, VIDEO, VideoFrameHeaderPacket,
};

fn motion(value: &sockets18::MotionData) -> Pose {
    valid_pose(Pose {
        orientation: value.orientation.to_array(),
        position: value.position.to_array(),
        linear_velocity: value.linear_velocity.unwrap_or_default().to_array(),
        angular_velocity: value.angular_velocity.unwrap_or_default().to_array(),
        flags: 15
            | if value.linear_velocity.is_some() {
                16
            } else {
                0
            }
            | if value.angular_velocity.is_some() {
                32
            } else {
                0
            },
    })
}
fn tracking(ctx: &Context, packet: WireInput) {
    let mut head = Pose::default();
    let mut grip = [Pose::default(); 2];
    for (value, id) in &packet.device_motions {
        if *id == *common18::HEAD_ID {
            head = motion(value);
        } else if *id == *common18::LEFT_HAND_ID {
            grip[0] = motion(value);
        } else if *id == *common18::RIGHT_HAND_ID {
            grip[1] = motion(value);
        }
    }
    let mut inputs = Vec::with_capacity(25);
    let timestamp_ns = now_ns();
    for (hand, controller) in packet.legacy.controllers.iter().enumerate() {
        if !controller.enabled {
            grip[hand].flags = 0;
        }
        let values = [
            (hand as u32, controller.trigger_value),
            (2 + hand as u32, controller.grip_value),
            (4 + hand as u32 * 2, controller.joystick_position.x),
            (5 + hand as u32 * 2, controller.joystick_position.y),
            (
                8 + hand as u32,
                if controller.buttons & (1 << 27 | 1 << if hand == 0 { 21 } else { 24 }) != 0 {
                    1.
                } else {
                    0.
                },
            ),
        ];
        inputs.extend(values.into_iter().map(|(id, value)| Input {
            id,
            value: if controller.enabled { value } else { 0. },
            timestamp_ns,
        }));
        // ALVR_INPUT from the pinned ALXR packet_types.h. Unlike ALVR 20,
        // these are complete state snapshots, including disabled controllers.
        let bits: &[(u32, u32)] = if hand == 0 {
            &[(12, 13), (13, 15), (14, 1), (15, 36), (17, 30), (19, 41), (23, 14), (24, 16)]
        } else {
            &[(10, 9), (11, 11), (16, 36), (18, 30), (20, 41), (21, 10), (22, 12)]
        };
        for &(id, bit) in bits {
            inputs.push(Input {
                id,
                value: if controller.enabled && controller.buttons & (1 << bit) != 0 {
                    1.
                } else {
                    0.
                },
                timestamp_ns,
            });
        }
    }
    ctx.input(&inputs);
    ctx.update_tracking(packet.target_timestamp.as_nanos() as u64, head, grip);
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
                    up: views.fov[i].top,
                    down: views.fov[i].bottom,
                };
            }
        }
        ClientControlPacket::PlayspaceSync(_) => ctx.recenter(),
        ClientControlPacket::RequestIdr | ClientControlPacket::VideoErrorReport => {
            ctx.request_idr()
        }
        _ => {}
    }
}
pub async fn session(
    ctx: &Context,
    socket: TcpStream,
    ip: IpAddr,
    server_ip: IpAddr,
    info: HeadsetInfoPacket,
) -> Result<(), String> {
    let (w, h, hz) = ctx.configure(
        18,
        info.recommended_eye_width,
        info.recommended_eye_height,
        &info.available_refresh_rates,
        info.microphone_sample_rate,
    )?;
    let mut value =
        serde_json::to_value(session18::SessionDesc::default()).map_err(|e| e.to_string())?;
    let root = if value.get("session_settings").is_some() {
        "session_settings"
    } else {
        "sessionSettings"
    };
    let settings = &mut value[root];
    set_choice(
        &mut settings["video"]["codec"],
        serde_json::to_value(session18::CodecType::HEVC).unwrap(),
    );
    set_choice(
        &mut settings["video"]["colorRange"],
        serde_json::to_value(session18::ColorRange::Limited).unwrap(),
    );
    for name in ["foveatedRendering", "colorCorrection"] {
        make_switch(&mut settings["video"][name], false);
    }
    settings["video"]["use10bitEncoder"] = false.into();
    make_switch(&mut settings["audio"]["gameAudio"], ctx.config.game_audio);
    make_switch(&mut settings["audio"]["microphone"], ctx.config.headset_mic);
    settings["audio"]["microphone"]["content"]["sampleRate"] = 48000.into();
    let tcp = ctx.config.transport == "tcp";
    let protocol = if tcp {
        SocketProtocol::Tcp
    } else {
        SocketProtocol::Udp
    };
    set_choice(
        &mut settings["connection"]["streamProtocol"],
        serde_json::to_value(&protocol).unwrap(),
    );
    settings["connection"]["streamPort"] = ctx.config.stream_port.into();
    settings["connection"]["enableFec"] = (!tcp).into();
    let session: session18::SessionDesc =
        serde_json::from_value(value).map_err(|e| e.to_string())?;
    let mut control =
        sockets18::ProtoControlSocket::from_stream(socket).map_err(|e| e.to_string())?;
    let same_host = control.is_peer_on_same_host()?;
    control
        .send(&ClientConfigPacket {
            session_desc: serde_json::to_string(&session).map_err(|e| e.to_string())?,
            dashboard_url: format!("http://{server_ip}:8082/"),
            eye_resolution_width: w,
            eye_resolution_height: h,
            fps: hz,
            game_audio_sample_rate: 48000,
            reserved: String::new(),
            server_version: Some(common18::ALVR_VERSION.clone()),
        })
        .await?;
    let (mut sender, mut receiver) = control.split::<ServerControlPacket, ClientControlPacket>();
    sender.send(&ServerControlPacket::StartStream).await?;
    tokio::time::timeout(Duration::from_secs(5), async {
        loop {
            match receiver.recv().await? {
                ClientControlPacket::StreamReady => return Ok::<_, String>(()),
                packet => controls(ctx, packet),
            }
        }
    })
    .await
    .map_err(|e| e.to_string())??;
    if !ctx.running() {
        return Ok(());
    }
    let stream = tokio::time::timeout(
        Duration::from_secs(5),
        sockets18::StreamSocketBuilder::connect_to_client(
            ip,
            sockets18::client_stream_port(ctx.config.stream_port, same_host),
            ctx.config.stream_port,
            protocol,
            ctx.config.total_bitrate_mbps * 125_000,
            SocketBufferSize::Custom(2 * 1024 * 1024),
            SocketBufferSize::Custom(2 * 1024 * 1024),
        ),
    )
    .await
    .map_err(|e| e.to_string())??;
    let mut input = stream.subscribe_to_stream::<WireInput>(INPUT).await?;
    let mut microphone = stream.subscribe_to_stream::<()>(AUDIO).await?;
    let mut video = stream
        .request_stream::<VideoFrameHeaderPacket>(VIDEO)
        .await?;
    let mut audio = stream.request_stream::<()>(AUDIO).await?;
    let mut haptics = stream.request_stream::<Haptics>(HAPTICS).await?;
    ctx.connection(true);
    let mut video_buffer =
        sockets18::SenderBuffer::<VideoFrameHeaderPacket>::new(VIDEO, 64 * 1024)?;
    let mut audio_buffer = sockets18::SenderBuffer::<()>::new(AUDIO, 3840)?;
    let mut haptic_buffer = sockets18::SenderBuffer::<Haptics>::new(HAPTICS, 0)?;
    let mut control_buffer = sockets18::ControlBufferMut::<ServerControlPacket>::encoded(
        &ServerControlPacket::KeepAlive,
    )?;
    let (sync_tx, mut sync_rx) = tokio::sync::mpsc::channel(4);
    let control_loop = async {
        loop {
            let packet = tokio::time::timeout(Duration::from_secs(3), receiver.recv())
                .await
                .map_err(|e| e.to_string())??;
            if let ClientControlPacket::TimeSync(mut report) = packet {
                if report.mode == 0 {
                    ctx.feedback(report.average_decode_latency > 0);
                    report.mode = 1;
                    report.server_total_latency = report
                        .average_send_latency
                        .saturating_add(report.average_transport_latency)
                        .saturating_add(report.average_decode_latency.min(u32::MAX as u64) as u32)
                        .saturating_add(report.idle_time);
                    ctx.timings.lock().unwrap().report18(&report);
                    let _ = sync_tx.try_send(report);
                    ctx.notify.notify_one();
                }
            } else {
                controls(ctx, packet);
            }
        }
    };
    let input_loop = async {
        loop {
            tracking(ctx, input.recv().await?.header);
        }
    };
    let microphone_loop = async {
        loop {
            let packet = microphone.recv().await?;
            ctx.microphone(&packet.buffer);
        }
    };
    let cancel_loop = async {
        while ctx.running() {
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        Ok::<_, String>(())
    };
    let send_loop = async {
        let mut keepalive = std::time::Instant::now();
        let mut counter = 0u32;
        let mut parity = fec::Parity::default();
        let mut video_index = 0u64;
        loop {
            while let Ok(mut report) = sync_rx.try_recv() {
                report.server_time = now_ns() as u64 / 1000;
                sender.send(&ServerControlPacket::TimeSync(report)).await?;
            }
            if keepalive.elapsed() >= Duration::from_millis(500) {
                sender.send_buffer_mut(&mut control_buffer).await?;
                keepalive = std::time::Instant::now();
            }
            let (picture, sounds, vibrations) = ctx.queues.lock().unwrap().take_pending();
            for bytes in sounds {
                audio_buffer.encode(&())?.extend_from_slice(&bytes);
                audio.send_buffer_ref(&mut audio_buffer).await?;
                ctx.speaker_sent
                    .fetch_add((bytes.len() / 4) as u64, Ordering::Relaxed);
            }
            for packet in vibrations {
                let path = common18::hash_string(if packet.hand == 0 {
                    "/user/hand/left/output/haptic"
                } else {
                    "/user/hand/right/output/haptic"
                });
                haptic_buffer.encode(&Haptics {
                    duration: packet.duration,
                    path,
                    frequency: packet.frequency,
                    amplitude: packet.amplitude,
                })?;
                haptics.send_buffer_ref(&mut haptic_buffer).await?;
                ctx.haptics_sent.fetch_add(1, Ordering::Relaxed);
            }
            if let Some(mut packet) = picture {
                let begin = now_ns();
                if packet.flags & 1 != 0 {
                    normalize_idr(&mut packet.bytes);
                    let mut bytes = ctx.codec.lock().unwrap().clone();
                    bytes.extend_from_slice(&packet.bytes);
                    packet.bytes = bytes;
                }
                let total = packet.bytes.len();
                let chunk = if tcp { total } else { fec::PAYLOAD };
                if !tcp {
                    parity.encode(&mut packet.bytes)?;
                }
                let sent_time = now_ns() as u64 / 1000;
                video_index += 1;
                let checks = parity
                    .bytes
                    .chunks(fec::PAYLOAD)
                    .enumerate()
                    .map(|(i, b)| (parity.first_index + i, b));
                for (index, bytes) in packet.bytes.chunks(chunk).enumerate().chain(checks) {
                    let header = VideoFrameHeaderPacket {
                        tracking_frame_index: packet.timestamp,
                        video_frame_index: video_index,
                        sent_time,
                        packet_counter: counter,
                        frame_byte_size: total as u32,
                        fec_index: index as u32,
                        fec_percentage: if tcp { 0 } else { fec::PERCENT },
                    };
                    counter = counter.wrapping_add(1);
                    video_buffer.encode(&header)?.extend_from_slice(bytes);
                    video.send_buffer_ref(&mut video_buffer).await?;
                }
                ctx.sent(&packet, begin);
                // Notify coalesces permits. Never sleep while another picture
                // is queued, and yield to the tracking and control futures.
                tokio::task::yield_now().await;
                continue;
            }
            tokio::select! {_=ctx.notify.notified()=>{},_=tokio::time::sleep(Duration::from_millis(500).saturating_sub(keepalive.elapsed()))=>{}}
        }
    };
    tokio::select! {
        value=stream.receive_loop()=>value,
        value=control_loop=>value,
        value=input_loop=>value,
        value=microphone_loop=>value,
        value=cancel_loop=>value,
        value=send_loop=>value,
    }
}

// The ALXR Android parser recognizes HEVC IDR_W_RADL (19) but not IDR_N_LP (20).
// An IDR without leading pictures also satisfies the former. Both have the same
// slice syntax. Keep any layer-id bit and normalize every slice of that picture.
fn normalize_idr(frame: &mut [u8]) {
    let mut zeros = 0;
    for i in 0..frame.len().saturating_sub(1) {
        if frame[i] == 0 {
            zeros += 1;
            continue;
        }
        if zeros >= 2 && frame[i] == 1 && (frame[i + 1] >> 1) & 63 == 20 {
            frame[i + 1] = (frame[i + 1] & 0x81) | (19 << 1);
        }
        zeros = 0;
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn android_hevc_idr_types() {
        let mut data = [
            0, 0, 0, 1, 40, 1, 0, 0, 3, 1, 40, 0, 0, 1, 41, 1, 0, 0, 1, 2, 1,
        ];
        super::normalize_idr(&mut data);
        assert_eq!(
            data,
            [
                0, 0, 0, 1, 38, 1, 0, 0, 3, 1, 40, 0, 0, 1, 39, 1, 0, 0, 1, 2, 1
            ]
        );
    }
}
