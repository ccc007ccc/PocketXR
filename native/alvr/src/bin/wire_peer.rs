//! Local-only peers for pocketxr_auto_probe. No XR runtime or head-mounted display required.
use std::{
    net::{IpAddr, Ipv4Addr, TcpListener, TcpStream},
    thread,
    time::Duration,
};
const LOCAL: IpAddr = IpAddr::V4(Ipv4Addr::LOCALHOST);
const WAIT: Duration = Duration::from_secs(3);
const CONFIG: &[u8] = &[0, 0, 0, 1, 64, 1, 8];
fn video() -> Vec<u8> {
    (0..39997).map(|i| (i % 251) as u8).collect()
}
fn audio() -> Vec<u8> {
    (0..960)
        .flat_map(|n| (((n * 31 + 5000) % 32768) as i16).to_le_bytes())
        .collect()
}
fn check_exclusive() {
    thread::sleep(Duration::from_millis(160));
    assert!(
        TcpStream::connect_timeout(&"[::1]:9757".parse().unwrap(), Duration::from_millis(250))
            .is_err(),
        "WiVRn still listening during ALVR-family streaming"
    );
}
fn accept(listener: &TcpListener) -> TcpStream {
    let (socket, remote) = listener.accept().unwrap();
    assert!(remote.ip().is_loopback());
    socket.set_read_timeout(Some(WAIT)).unwrap();
    socket.set_write_timeout(Some(WAIT)).unwrap();
    socket
}

fn peer20(socket: TcpStream, abort: bool, scene: Option<&std::path::Path>) {
    use packets20::*;
    use session20::{SocketBufferSize::Default as Buffer, SocketProtocol};
    let mut control = sockets20::ProtoControlSocket::from_stream(socket).unwrap();
    let caps = VideoStreamingCapabilities {
        default_view_resolution: common20::glam::UVec2::new(2064, 2208),
        supported_refresh_rates: vec![72., 90.],
        microphone_sample_rate: 48000,
        supports_foveated_encoding: true,
        encoder_high_profile: true,
        encoder_10_bits: true,
        encoder_av1: false,
        multimodal_protocol: true,
        prefer_10bit: false,
        prefer_full_range: false,
        preferred_encoding_gamma: 1.,
        prefer_hdr: false,
    };
    control
        .send(&ClientConnectionResult::ConnectionAccepted {
            client_protocol_id: common20::protocol_id_u64(),
            display_name: "Quest 3".into(),
            server_ip: LOCAL,
            streaming_capabilities: Some(encode_video_streaming_capabilities(&caps).unwrap()),
        })
        .unwrap();
    let config = decode_stream_config(
        &control
            .recv::<StreamConfigPacket>(WAIT)
            .unwrap_or_else(|e| panic!("{e}")),
    )
    .unwrap();
    assert_eq!(
        config.negotiated_config.view_resolution.to_array(),
        [1548, 1656]
    );
    assert_eq!(config.negotiated_config.game_audio_sample_rate, 48000);
    assert!(
        !config.negotiated_config.use_full_range
            && !config.negotiated_config.enable_foveated_encoding
    );
    let (mut tx, mut rx) = control
        .split::<ClientControlPacket, ServerControlPacket>(WAIT)
        .unwrap();
    assert!(matches!(
        rx.recv(WAIT).unwrap_or_else(|e| panic!("{e}")),
        ServerControlPacket::StartStream
    ));
    if abort {
        thread::sleep(Duration::from_millis(160));
        let idle =
            TcpStream::connect_timeout(&"[::1]:9757".parse().unwrap(), Duration::from_millis(250))
                .expect("WiVRn was disabled before ALVR StreamReady");
        drop(idle);
        return;
    }
    let port = config.settings.connection.stream_port;
    assert!(matches!(
        config.settings.connection.stream_protocol,
        SocketProtocol::Tcp
    ));
    let listener = sockets20::StreamSocketBuilder::listen_for_server(
        WAIT,
        port,
        SocketProtocol::Tcp,
        None,
        Buffer,
        Buffer,
    )
    .unwrap();
    tx.send(&ClientControlPacket::PlayspaceSync(None)).unwrap();
    tx.send(&ClientControlPacket::StreamReady).unwrap();
    let mut stream = listener
        .accept_from_server(LOCAL, port, 1400, WAIT)
        .unwrap_or_else(|e| panic!("{e}"));
    let mut track = stream.request_stream::<Tracking>(TRACKING);
    let mut mic = stream.request_stream::<()>(AUDIO);
    let mut stats = stream.request_stream::<ClientStatistics>(STATISTICS);
    let mut sound = stream.subscribe_to_stream::<()>(AUDIO, 4);
    let mut vibration = stream.subscribe_to_stream::<Haptics>(HAPTICS, 4);
    let mut frames = stream.subscribe_to_stream::<VideoPacketHeader>(VIDEO, 4);
    if let Some(dir) = scene {
        receive_scene(dir, stream, frames, tx, rx);
        return;
    }
    check_exclusive();
    let timestamp = Duration::from_nanos(123456789);
    let mut head = common20::DeviceMotion::default();
    head.pose.position.y = 1.5;
    track
        .send_header(&Tracking {
            target_timestamp: timestamp,
            device_motions: vec![
                (*common20::HEAD_ID, head),
                (*common20::HAND_LEFT_ID, head),
                (*common20::HAND_RIGHT_ID, head),
            ],
            ..Default::default()
        })
        .unwrap();
    tx.send(&ClientControlPacket::Buttons(
        [
            "/user/hand/right/input/a/click",
            "/user/hand/right/input/a/touch",
            "/user/hand/left/input/thumbstick/touch",
            "/user/hand/left/input/thumbrest/touch",
            "/user/hand/right/input/trigger/touch",
        ]
        .into_iter()
        .map(|path| ButtonEntry {
            path_id: common20::hash_string(path),
            value: ButtonValue::Binary(true),
        })
        .collect(),
    ))
    .unwrap();
    tx.send(&ClientControlPacket::RequestIdr).unwrap();
    let mut data = mic.get_buffer(&()).unwrap();
    data.get_range_mut(0, 960).fill(0x55);
    mic.send(data).unwrap();
    let mut config_seen = false;
    for _ in 0..8 {
        if let ServerControlPacket::DecoderConfig(c) =
            rx.recv(WAIT).unwrap_or_else(|e| panic!("{e}"))
        {
            assert_eq!(c.config_buffer, CONFIG);
            config_seen = true;
            break;
        }
    }
    assert!(config_seen);
    let (mut a, mut h, mut v) = (false, 0, false);
    for _ in 0..70 {
        stream.recv().unwrap_or_else(|e| panic!("{e}"));
        if let Ok(p) = sound.recv(Duration::ZERO) {
            assert_eq!(p.get().unwrap().1, audio());
            a = true;
        }
        if let Ok(p) = vibration.recv(Duration::ZERO) {
            let cmd = p.get_header().unwrap();
            assert_eq!(
                cmd.device_id,
                [*common20::HAND_LEFT_ID, *common20::HAND_RIGHT_ID][h]
            );
            assert_eq!(cmd.amplitude, [0.25, 0.5][h]);
            assert_eq!(cmd.duration, Duration::from_millis([10, 20][h]));
            h += 1;
        }
        if let Ok(p) = frames.recv(Duration::ZERO) {
            let (header, bytes) = p.get().unwrap();
            assert!(header.is_idr);
            assert_eq!(header.timestamp, timestamp);
            assert_eq!(bytes, video());
            v = true;
        }
        if a && h == 2 && v {
            break;
        }
    }
    assert!(a && h == 2 && v);
    stats
        .send_header(&ClientStatistics {
            target_timestamp: timestamp,
            video_decode: Duration::from_millis(5),
            ..Default::default()
        })
        .unwrap();
    thread::sleep(Duration::from_millis(80));
    eprintln!(
        "ALVR: config, tracking timestamp, buttons, PCM, haptics, IDR and fragmented video passed"
    );
}
// Receive the real Android Scene encoder output. This peer has no display or decoder.
// Keep the codec header separate as the control and media sockets are independent.
fn receive_scene(
    dir: &std::path::Path,
    mut stream: sockets20::StreamSocket,
    mut video: sockets20::StreamReceiver<packets20::VideoPacketHeader>,
    mut tx: sockets20::ControlSocketSender<packets20::ClientControlPacket>,
    mut rx: sockets20::ControlSocketReceiver<packets20::ServerControlPacket>,
) {
    use packets20::*;
    use std::{
        io::Write,
        sync::atomic::{AtomicBool, Ordering},
        time::Instant,
    };
    let mut track = stream.request_stream::<Tracking>(TRACKING);
    let mut stats = stream.request_stream::<ClientStatistics>(STATISTICS);
    let mut file = std::io::BufWriter::new(std::fs::File::create(dir.join("video.bin")).unwrap());
    let live = AtomicBool::new(true);
    let start = Instant::now();
    let mut count = 0;
    let mut keyframes = 0;
    thread::scope(|scope| {
        scope.spawn(|| {
            let mut head = common20::DeviceMotion::default();
            head.pose.position.y = 1.6;
            let mut keepalive = Instant::now();
            while live.load(Ordering::Acquire) {
                let sample = Tracking {
                    target_timestamp: start.elapsed(),
                    device_motions: vec![
                        (*common20::HEAD_ID, head),
                        (*common20::HAND_LEFT_ID, head),
                        (*common20::HAND_RIGHT_ID, head),
                    ],
                    ..Default::default()
                };
                if track.send_header(&sample).is_err() {
                    break;
                }
                if keepalive.elapsed() >= Duration::from_millis(400) {
                    if tx.send(&ClientControlPacket::KeepAlive).is_err() {
                        break;
                    }
                    keepalive = Instant::now();
                }
                thread::sleep(Duration::from_millis(10));
            }
        });
        scope.spawn(|| {
            while live.load(Ordering::Acquire) {
                match rx.recv(Duration::from_millis(250)) {
                    Ok(ServerControlPacket::DecoderConfig(c)) => {
                        assert!(!c.config_buffer.is_empty());
                        std::fs::write(dir.join("config.bin"), c.config_buffer).unwrap();
                    }
                    Ok(_) | Err(common20::ConnectionError::TryAgain(_)) => (),
                    Err(_) => break,
                }
            }
        });
        while start.elapsed() < Duration::from_secs(25) {
            match stream.recv() {
                Ok(()) => (),
                Err(common20::ConnectionError::TryAgain(_)) => continue,
                Err(_) => break,
            }
            if let Ok(data) = video.recv(Duration::ZERO) {
                let (header, bytes) = data.get().unwrap();
                assert!(
                    !data.had_packet_loss() && !header.timestamp.is_zero() && !bytes.is_empty()
                );
                file.write_all(bytes).unwrap();
                count += 1;
                if header.is_idr {
                    keyframes += 1;
                }
                // Acknowledge reception only. The captured stream is decoded in Ubuntu.
                let _ = stats.send_header(&ClientStatistics {
                    target_timestamp: header.timestamp,
                    ..Default::default()
                });
            }
        }
        live.store(false, Ordering::Release);
    });
    file.flush().unwrap();
    assert!(count > 0 && keyframes > 0 && dir.join("config.bin").is_file());
    println!(
        "{}",
        serde_json::json!({"frames": count, "keyframes": keyframes})
    );
}

async fn peer18(socket: TcpStream) {
    use session18::{SocketBufferSize::Default as Buffer, SocketProtocol};
    use sockets18::*;
    let mut control = ProtoControlSocket::from_stream(socket).unwrap();
    let info = HeadsetInfoPacket {
        recommended_eye_width: 2064,
        recommended_eye_height: 2208,
        available_refresh_rates: vec![72., 90.],
        preferred_refresh_rate: 72.,
        microphone_sample_rate: 48000,
        reserved: common18::ALVR_VERSION.to_string(),
    };
    control.send(&(info, LOCAL)).await.unwrap();
    let config = control.recv::<ClientConfigPacket>().await.unwrap();
    assert_eq!(
        (
            config.eye_resolution_width,
            config.eye_resolution_height,
            config.game_audio_sample_rate
        ),
        (1548, 1656, 48000)
    );
    let session: serde_json::Value = serde_json::from_str(&config.session_desc).unwrap();
    let settings = &session["sessionSettings"];
    assert_eq!(settings["video"]["colorRange"]["variant"], "Limited");
    assert_eq!(
        settings["audio"]["microphone"]["content"]["sampleRate"],
        48000
    );
    assert_eq!(settings["connection"]["enableFec"], true);
    let port = settings["connection"]["streamPort"].as_u64().unwrap() as u16;
    let (mut tx, mut rx) = control.split::<ClientControlPacket, ServerControlPacket>();
    assert!(matches!(
        rx.recv().await.unwrap(),
        ServerControlPacket::StartStream
    ));
    let listener = StreamSocketBuilder::listen_for_server(
        client_stream_port(port, true),
        SocketProtocol::Udp,
        Buffer,
        Buffer,
    )
    .await
    .unwrap();
    tx.send(&ClientControlPacket::PlayspaceSync(Default::default()))
        .await
        .unwrap();
    tx.send(&ClientControlPacket::StreamReady).await.unwrap();
    let stream = listener.accept_from_server(LOCAL, port).await.unwrap();
    let mut track = stream.request_stream::<Input>(INPUT).await.unwrap();
    let mut mic = stream.request_stream::<()>(AUDIO).await.unwrap();
    let mut sound = stream.subscribe_to_stream::<()>(AUDIO).await.unwrap();
    let mut vibration = stream
        .subscribe_to_stream::<Haptics>(HAPTICS)
        .await
        .unwrap();
    let mut frames = stream
        .subscribe_to_stream::<VideoFrameHeaderPacket>(VIDEO)
        .await
        .unwrap();
    check_exclusive();
    let mut sample = Input {
        target_timestamp: Duration::from_nanos(234567890),
        ..Default::default()
    };
    for (entry, id) in sample.device_motions.iter_mut().zip([
        *common18::HEAD_ID,
        *common18::LEFT_HAND_ID,
        *common18::RIGHT_HAND_ID,
    ]) {
        entry.1 = id;
        entry.0.position.y = 1.5;
    }
    for hand in &mut sample.legacy.controllers {
        hand.enabled = true;
    }
    sample.legacy.controllers[0].buttons = (1 << 30) | (1 << 41);
    sample.legacy.controllers[1].buttons = (1 << 9) | (1 << 10) | (1 << 36);
    let mut input = SenderBuffer::new(INPUT, 1024).unwrap();
    input.encode(&sample).unwrap();
    track.send_buffer_ref(&mut input).await.unwrap();
    tx.send(&ClientControlPacket::RequestIdr).await.unwrap();
    let mut data = SenderBuffer::new(AUDIO, 960).unwrap();
    data.encode(&()).unwrap().extend_from_slice(&[0x55; 960]);
    mic.send_buffer_ref(&mut data).await.unwrap();
    let collect = async {
        assert_eq!(
            sound.recv().await.unwrap().buffer.as_ref(),
            audio().as_slice()
        );
        let left = vibration.recv().await.unwrap().header;
        assert_eq!(left.path, *common18::LEFT_CONTROLLER_HAPTIC_ID);
        assert_eq!(left.amplitude, 0.25);
        assert_eq!(left.duration, Duration::from_millis(10));
        let cmd = vibration.recv().await.unwrap().header;
        assert_eq!(
            cmd.path,
            common18::hash_string("/user/hand/right/output/haptic")
        );
        assert_eq!(cmd.amplitude, 0.5);
        assert_eq!(cmd.duration, Duration::from_millis(20));
        let mut received = vec![];
        let expected = [CONFIG, video().as_slice()].concat();
        for i in 0..32 {
            let p = frames.recv().await.unwrap();
            assert!(!p.had_packet_loss);
            assert_eq!(p.header.tracking_frame_index, 234567890);
            assert_eq!(p.header.frame_byte_size, expected.len() as u32);
            assert_eq!(p.header.fec_percentage, 5);
            assert_eq!(p.header.packet_counter, i);
            if received.len() < expected.len() {
                assert_eq!(p.header.fec_index, i);
                received.extend_from_slice(&p.buffer);
            } else {
                assert_eq!(p.header.fec_index, 30 + i - 29);
                assert_eq!(p.buffer.len(), 1400);
                if i == 30 {
                    break;
                }
            }
        }
        assert_eq!(received, expected);
        tx.send(&ClientControlPacket::TimeSync(TimeSyncPacket {
            client_time: 123456,
            average_decode_latency: 5000,
            ..Default::default()
        }))
        .await
        .unwrap();
        loop {
            if let ServerControlPacket::TimeSync(report) = rx.recv().await.unwrap() {
                assert_eq!(report.mode, 1);
                assert_eq!(report.client_time, 123456);
                assert!(report.server_time > 0);
                break;
            }
        }
    };
    tokio::select! {r=stream.receive_loop()=>panic!("ALXR media closed: {r:?}"),_=collect=>{}}
    eprintln!(
        "ALXR: config, tracking timestamp, buttons, PCM, haptics, IDR, FEC and time sync passed"
    );
}
fn main() {
    let listener = TcpListener::bind((LOCAL, 9943)).unwrap();
    eprintln!("Awaiting local control connection");
    if let Some(dir) = std::env::args_os().nth(1) {
        peer20(accept(&listener), false, Some(std::path::Path::new(&dir)));
        return;
    }
    peer20(accept(&listener), true, None);
    eprintln!("ALVR: deliberately aborted before StreamReady");
    peer20(accept(&listener), false, None);
    let socket = accept(&listener);
    drop(listener);
    let runtime = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .unwrap();
    runtime.block_on(async {
        tokio::time::timeout(Duration::from_secs(5), peer18(socket))
            .await
            .unwrap()
    });
}
