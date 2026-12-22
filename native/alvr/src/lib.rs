//! PocketXR adapters for the pinned ALVR and ALXR wire implementations.
mod discovery;
mod fec;
mod metrics;
mod protocol18;
mod protocol20;

use bin1::Options;
use serde::Deserialize;
use std::{
    collections::{BTreeMap, VecDeque},
    ffi::{CStr, c_char, c_void},
    io::Read,
    net::{IpAddr, SocketAddr, TcpStream},
    ptr,
    sync::{
        Arc, Condvar, Mutex,
        atomic::{AtomicBool, AtomicI64, AtomicU32, AtomicU64, Ordering},
    },
    thread,
    time::Duration,
};

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Pose {
    pub orientation: [f32; 4],
    pub position: [f32; 3],
    pub linear_velocity: [f32; 3],
    pub angular_velocity: [f32; 3],
    pub flags: u32,
}
impl Default for Pose {
    fn default() -> Self {
        Self {
            orientation: [0., 0., 0., 1.],
            position: [0.; 3],
            linear_velocity: [0.; 3],
            angular_velocity: [0.; 3],
            flags: 0,
        }
    }
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Fov {
    pub left: f32,
    pub right: f32,
    pub up: f32,
    pub down: f32,
}
impl Default for Fov {
    fn default() -> Self {
        Self {
            left: -0.85,
            right: 0.85,
            up: 0.85,
            down: -0.85,
        }
    }
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Tracking {
    pub timestamp_ns: i64,
    pub source_timestamp_ns: u64,
    pub head: Pose,
    pub grip: [Pose; 2],
    pub aim: [Pose; 2],
    pub eyes: [Pose; 2],
    pub fov: [Fov; 2],
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Input {
    pub id: u32,
    pub value: f32,
    pub timestamp_ns: i64,
}
#[repr(C)]
pub struct Peer {
    pub model: [c_char; 128],
    pub protocol: u32,
    pub eye_width: u32,
    pub eye_height: u32,
    pub microphone_rate: u32,
    pub refresh_count: u32,
    pub refresh_rates: [f32; 16],
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Callbacks {
    user: *mut c_void,
    configure: Option<
        unsafe extern "C" fn(*mut c_void, *const Peer, *mut u32, *mut u32, *mut f32) -> bool,
    >,
    tracking: Option<unsafe extern "C" fn(*mut c_void, *const Tracking)>,
    inputs: Option<unsafe extern "C" fn(*mut c_void, *const Input, usize)>,
    connection: Option<unsafe extern "C" fn(*mut c_void, bool)>,
    microphone: Option<unsafe extern "C" fn(*mut c_void, *const u8, usize, i64)>,
    recenter: Option<unsafe extern "C" fn(*mut c_void, i64) -> bool>,
}
// The C++ owner remains alive until destroy has joined the worker and its receivers.
unsafe impl Send for Callbacks {}
unsafe impl Sync for Callbacks {}

#[derive(Clone, Deserialize)]
#[serde(default)]
pub struct Config {
    protocol: String,
    headset_address: String,
    headset_model: String,
    eye_width: u32,
    eye_height: u32,
    refresh_hz: f32,
    total_bitrate_mbps: u32,
    video_queue: usize,
    game_audio: bool,
    headset_mic: bool,
    transport: String,
    stream_port: u16,
}
impl Default for Config {
    fn default() -> Self {
        Self {
            protocol: "auto".into(),
            headset_address: String::new(),
            headset_model: "Meta Quest 3".into(),
            eye_width: 1548,
            eye_height: 1656,
            refresh_hz: 72.,
            total_bitrate_mbps: 30,
            video_queue: 2,
            game_audio: true,
            headset_mic: true,
            transport: "udp".into(),
            stream_port: 9944,
        }
    }
}
pub struct Video {
    frame: i32,
    queued: i64,
    timestamp: u64,
    flags: u32,
    bytes: Vec<u8>,
}
pub struct Haptic {
    hand: usize,
    duration: Duration,
    frequency: f32,
    amplitude: f32,
}
#[derive(Default)]
struct Queues {
    video: VecDeque<Video>,
    waiting_for_idr: bool,
    audio: VecDeque<Vec<u8>>,
    haptics: VecDeque<Haptic>,
}
impl Queues {
    // A missing HEVC reference invalidates later inter pictures. Preserve the
    // decodable prefix and resume on the next independently decodable picture.
    fn enqueue_video(&mut self, limit: usize, packet: Video) -> (usize, bool) {
        let mut dropped = 0;
        if packet.flags & 1 != 0 {
            self.waiting_for_idr = false;
            if self.video.len() >= limit {
                dropped = self.video.len();
                self.video.clear();
            }
        } else if self.waiting_for_idr || self.video.len() >= limit {
            let request = !self.waiting_for_idr;
            self.waiting_for_idr = true;
            return (1, request);
        }
        self.video.push_back(packet);
        (dropped, false)
    }
    // Leave queued pictures visible to the limiter while one is in flight.
    fn take_pending(&mut self) -> (Option<Video>, VecDeque<Vec<u8>>, VecDeque<Haptic>) {
        (self.video.pop_front(), std::mem::take(&mut self.audio), std::mem::take(&mut self.haptics))
    }
}
pub struct Context {
    config: Config,
    video_queue: AtomicU32,
    callbacks: Callbacks,
    stop: AtomicBool,
    enabled: AtomicBool,
    connected: AtomicBool,
    protocol: AtomicU32,
    generation: AtomicU64,
    keyframe: AtomicBool,
    microphone: AtomicBool,
    source_timestamp: AtomicU64,
    codec: Mutex<Vec<u8>>,
    codec_revision: AtomicU64,
    pending_recenter: AtomicI64,
    peer_model: Mutex<String>,
    peer_address: Mutex<String>,
    frames: Mutex<BTreeMap<i32, u64>>,
    queues: Mutex<Queues>,
    wake: Condvar,
    notify: tokio::sync::Notify,
    views: Mutex<([Pose; 2], [Fov; 2])>,
    last_error: Mutex<String>,
    video_sent: AtomicU64,
    speaker_sent: AtomicU64,
    microphone_received: AtomicU64,
    tracking_received: AtomicU64,
    input_received: AtomicU64,
    queue_drops: AtomicU64,
    drops_at_connect: AtomicU64,
    timings: Mutex<metrics::Timings>,
    feedback: AtomicU64,
    decoded: AtomicU64,
    idr_requests: AtomicU64,
    haptics_sent: AtomicU64,
}
impl Context {
    fn running(&self) -> bool {
        !self.stop.load(Ordering::Acquire) && self.enabled.load(Ordering::Acquire)
    }
    fn signal(&self) {
        self.wake.notify_all();
        self.notify.notify_one();
    }
    fn error(&self, value: impl ToString) {
        let value = value.to_string();
        let mut old = self.last_error.lock().unwrap();
        if *old != value {
            eprintln!("PocketXR ALVR-family: {value}");
            *old = value;
        }
    }
    fn configure(
        &self,
        protocol: u32,
        width: u32,
        height: u32,
        rates: &[f32],
        mic: u32,
    ) -> Result<(u32, u32, f32), String> {
        self.protocol.store(protocol, Ordering::Release);
        let mut peer = Peer {
            model: [0; 128],
            protocol,
            eye_width: width,
            eye_height: height,
            microphone_rate: mic,
            refresh_count: rates.len().min(16) as u32,
            refresh_rates: [0.; 16],
        };
        let discovered = self.peer_model.lock().unwrap().clone();
        let model = if discovered.is_empty() {
            &self.config.headset_model
        } else {
            &discovered
        };
        for (dst, src) in peer.model.iter_mut().take(127).zip(model.bytes()) {
            *dst = src as c_char;
        }
        peer.refresh_rates[..peer.refresh_count as usize]
            .copy_from_slice(&rates[..peer.refresh_count as usize]);
        let (mut w, mut h, mut hz) = (
            self.config.eye_width,
            self.config.eye_height,
            self.config.refresh_hz,
        );
        if let Some(callback) = self.callbacks.configure {
            if !unsafe { callback(self.callbacks.user, &peer, &mut w, &mut h, &mut hz) } {
                return Err("Candidate not selected".into());
            }
        }
        if !(640..=4096).contains(&w)
            || !(640..=4096).contains(&h)
            || w % 2 != 0
            || h % 2 != 0
            || !rates.iter().any(|rate| (*rate - hz).abs() < 0.1)
        {
            return Err("Unsupported stream geometry/refresh rate".into());
        }
        Ok((w, h, hz))
    }
    fn connection(&self, value: bool) {
        if value {
            *self.timings.lock().unwrap() = metrics::Timings::default();
            self.drops_at_connect.store(self.queue_drops.load(Ordering::Relaxed), Ordering::Relaxed);
            self.generation.fetch_add(1, Ordering::Relaxed);
            self.keyframe.store(true, Ordering::Release);
            self.last_error.lock().unwrap().clear();
        }
        self.connected.store(value, Ordering::Release);
        if let Some(callback) = self.callbacks.connection {
            unsafe { callback(self.callbacks.user, value) }
        }
    }
    fn clear(&self) {
        *self.queues.lock().unwrap() = Queues::default();
        self.frames.lock().unwrap().clear();
        self.source_timestamp.store(0, Ordering::Release);
        self.pending_recenter.store(0, Ordering::Release);
        self.codec.lock().unwrap().clear();
        self.microphone.store(false, Ordering::Release);
        let mut eyes = [Pose::default(); 2];
        eyes[0].position[0] = -0.0315;
        eyes[1].position[0] = 0.0315;
        *self.views.lock().unwrap() = (eyes, [Fov::default(); 2]);
    }
    fn update_tracking(&self, timestamp: u64, head: Pose, grip: [Pose; 2]) {
        if timestamp == 0 || head.flags & 1 == 0 {
            return;
        }
        self.source_timestamp.store(timestamp, Ordering::Release);
        self.tracking_received.fetch_add(1, Ordering::Relaxed);
        let (eyes, fov) = *self.views.lock().unwrap();
        let timestamp_ns = now_ns();
        if self.protocol.load(Ordering::Relaxed) == 20 {
            self.timings.lock().unwrap().track(timestamp, timestamp_ns);
        }
        let sample = Tracking {
            timestamp_ns,
            source_timestamp_ns: timestamp,
            head,
            grip,
            aim: grip,
            eyes,
            fov,
        };
        if let Some(callback) = self.callbacks.tracking {
            unsafe { callback(self.callbacks.user, &sample) }
        }
        self.retry_recenter();
    }
    fn input(&self, inputs: &[Input]) {
        if inputs.is_empty() {
            return;
        }
        self.input_received
            .fetch_add(inputs.len() as u64, Ordering::Relaxed);
        if let Some(callback) = self.callbacks.inputs {
            unsafe { callback(self.callbacks.user, inputs.as_ptr(), inputs.len()) }
        }
    }
    fn microphone(&self, bytes: &[u8]) {
        if !self.microphone.load(Ordering::Acquire)
            || bytes.is_empty()
            || bytes.len() % 2 != 0
            || bytes.len() > 9600
        {
            return;
        }
        self.microphone_received
            .fetch_add((bytes.len() / 2) as u64, Ordering::Relaxed);
        if let Some(callback) = self.callbacks.microphone {
            unsafe { callback(self.callbacks.user, bytes.as_ptr(), bytes.len(), now_ns()) }
        }
    }
    fn recenter(&self) {
        self.pending_recenter.store(now_ns(), Ordering::Release);
        self.retry_recenter();
    }
    fn retry_recenter(&self) {
        let id = self.pending_recenter.load(Ordering::Acquire);
        if id == 0 {
            return;
        }
        if let Some(callback) = self.callbacks.recenter {
            if unsafe { callback(self.callbacks.user, id) } {
                let _ = self.pending_recenter.compare_exchange(
                    id,
                    0,
                    Ordering::AcqRel,
                    Ordering::Acquire,
                );
            }
        }
    }
    fn sent(&self, packet: &Video, begin: i64) {
        let end = now_ns();
        self.timings.lock().unwrap().video(packet.timestamp, packet.queued, begin, end);
        self.video_sent.fetch_add(1, Ordering::Relaxed);
    }
    fn metrics(&self) -> metrics::Metrics {
        let mut m = self.timings.lock().unwrap().metrics;
        m.queue_drops = self.queue_drops.load(Ordering::Relaxed)
            .saturating_sub(self.drops_at_connect.load(Ordering::Relaxed));
        m.queue_depth = self.queues.lock().unwrap().video.len() as u64;
        m
    }
    fn request_idr(&self) {
        let mut timings = self.timings.lock().unwrap();
        if timings.metrics.video_sent > 0 {
            timings.metrics.loss_events += 1;
        }
        drop(timings);
        self.idr_requests.fetch_add(1, Ordering::Relaxed);
        self.keyframe.store(true, Ordering::Release);
        self.signal();
    }
    fn feedback(&self, decoded: bool) {
        self.feedback.fetch_add(1, Ordering::Relaxed);
        if decoded {
            self.decoded.fetch_add(1, Ordering::Relaxed);
        }
    }
    fn statistics(&self) -> String {
        serde_json::json!({"protocol":self.protocol.load(Ordering::Acquire),
        "connected":self.connected.load(Ordering::Acquire),"enabled":self.enabled.load(Ordering::Acquire),
        "connection_generations":self.generation.load(Ordering::Relaxed),"video_frames_sent":self.video_sent.load(Ordering::Relaxed),
        "speaker_frames":self.speaker_sent.load(Ordering::Relaxed),"microphone_samples":self.microphone_received.load(Ordering::Relaxed),
        "tracking_packets":self.tracking_received.load(Ordering::Relaxed),"input_values":self.input_received.load(Ordering::Relaxed),
        "queue_drops":self.queue_drops.load(Ordering::Relaxed),"pending_recenter":self.pending_recenter.load(Ordering::Acquire),
        "feedback_packets":self.feedback.load(Ordering::Relaxed),"decode_reports":self.decoded.load(Ordering::Relaxed),
        "timings":self.metrics(),
        "idr_requests":self.idr_requests.load(Ordering::Relaxed),"haptics_sent":self.haptics_sent.load(Ordering::Relaxed),
        "headset_address":self.peer_address.lock().unwrap().clone(),"last_error":self.last_error.lock().unwrap().clone()}).to_string()
    }
}
pub fn now_ns() -> i64 {
    unsafe {
        let mut ts = std::mem::zeroed::<libc::timespec>();
        libc::clock_gettime(libc::CLOCK_MONOTONIC, &mut ts);
        ts.tv_sec * 1_000_000_000 + ts.tv_nsec
    }
}
pub fn valid_pose(mut pose: Pose) -> Pose {
    let norm = pose.orientation.iter().map(|v| v * v).sum::<f32>();
    if !pose
        .orientation
        .iter()
        .chain(pose.position.iter())
        .all(|v| v.is_finite())
        || !(0.5..=1.5).contains(&norm)
    {
        return Pose::default();
    }
    let scale = norm.sqrt();
    for v in &mut pose.orientation {
        *v /= scale;
    }
    pose.flags |= 15;
    pose
}
pub fn set_choice(value: &mut serde_json::Value, choice: serde_json::Value) {
    let variant = choice
        .as_str()
        .or_else(|| choice.get("type").and_then(|v| v.as_str()))
        .unwrap();
    if value.is_object() {
        value["variant"] = variant.into();
    } else {
        *value = choice;
    }
}
pub fn make_switch(value: &mut serde_json::Value, enabled: bool) {
    value["enabled"] = enabled.into();
}

enum Hello {
    V20(packets20::ClientConnectionResult),
    V18(sockets18::HeadsetInfoPacket, IpAddr),
}
fn hello(ctx: &Context, socket: &mut TcpStream) -> Result<Hello, String> {
    let mut prefix = [0u8; 4];
    socket.read_exact(&mut prefix).map_err(|e| e.to_string())?;
    let size = u32::from_be_bytes(prefix) as usize;
    if size == 0 || size > 128 * 1024 {
        return Err("Invalid control packet size".into());
    }
    let mut bytes = vec![0; size];
    socket.read_exact(&mut bytes).map_err(|e| e.to_string())?;
    if let Ok(packet) = bin1::DefaultOptions::new()
        .with_fixint_encoding()
        .with_limit(128 * 1024)
        .reject_trailing_bytes()
        .deserialize::<packets20::ClientConnectionResult>(&bytes)
    {
        if ctx.config.protocol == "alxr" {
            return Err("Expected ALXR, received ALVR 20".into());
        }
        match &packet {
            packets20::ClientConnectionResult::ConnectionAccepted {
                client_protocol_id, ..
            } if *client_protocol_id == common20::protocol_id_u64() => {
                return Ok(Hello::V20(packet));
            }
            packets20::ClientConnectionResult::ClientStandby => {
                return Err("ALVR client is in standby".into());
            }
            _ => return Err("Incompatible ALVR protocol".into()),
        }
    }
    let ((info, ip), used) = bin2::serde::decode_from_slice::<
        (sockets18::HeadsetInfoPacket, IpAddr),
        _,
    >(&bytes, sockets18::BINCODE_CONFIG)
    .map_err(|e| e.to_string())?;
    if ctx.config.protocol == "alvr" {
        return Err("Expected ALVR 20, received ALXR".into());
    }
    if used != bytes.len()
        || info.recommended_eye_width < 640
        || info.recommended_eye_height < 640
        || info.available_refresh_rates.is_empty()
        || info.available_refresh_rates.len() > 16
        || !common18::semver::Version::parse(&info.reserved)
            .is_ok_and(|v| common18::is_version_compatible(&v))
    {
        return Err("Incompatible ALXR handshake".into());
    }
    Ok(Hello::V18(info, ip))
}
fn run(ctx: Arc<Context>) {
    let mut discovery = discovery::Discovery::new();
    while !ctx.stop.load(Ordering::Acquire) {
        if !ctx.enabled.load(Ordering::Acquire) {
            discovery.pause();
            let guard = ctx.queues.lock().unwrap();
            drop(
                ctx.wake
                    .wait_while(guard, |_| {
                        !ctx.stop.load(Ordering::Acquire) && !ctx.enabled.load(Ordering::Acquire)
                    })
                    .unwrap(),
            );
            continue;
        }
        let candidate = match discovery.next(&ctx.config) {
            Ok(value) => value,
            Err(e) => {
                ctx.error(e);
                None
            }
        };
        let Some((ip, model)) = candidate else {
            let guard = ctx.queues.lock().unwrap();
            let _ = ctx.wake.wait_timeout(guard, Duration::from_millis(100));
            continue;
        };
        let result = (|| {
            let mut socket =
                TcpStream::connect_timeout(&SocketAddr::new(ip, 9943), Duration::from_millis(750))
                    .map_err(|e| e.to_string())?;
            socket
                .set_read_timeout(Some(Duration::from_secs(2)))
                .map_err(|e| e.to_string())?;
            socket
                .set_write_timeout(Some(Duration::from_millis(500)))
                .map_err(|e| e.to_string())?;
            socket.set_nodelay(true).map_err(|e| e.to_string())?;
            let packet = hello(&ctx, &mut socket)?;
            if !ctx.running() {
                return Ok(());
            }
            discovery.pause();
            *ctx.peer_model.lock().unwrap() = model;
            *ctx.peer_address.lock().unwrap() = ip.to_string();
            match packet {
                Hello::V20(packet) => protocol20::session(&ctx, socket, ip, packet),
                Hello::V18(info, server_ip) => tokio::runtime::Builder::new_current_thread()
                    .enable_all()
                    .build()
                    .map_err(|e| e.to_string())?
                    .block_on(protocol18::session(&ctx, socket, ip, server_ip, info)),
            }
        })();
        if let Err(error) = result {
            if ctx.running() {
                ctx.error(error);
            }
        }
        ctx.connection(false);
        ctx.clear();
        let guard = ctx.queues.lock().unwrap();
        let _ = ctx
            .wake
            .wait_timeout_while(guard, Duration::from_millis(500), |_| ctx.running());
    }
}
pub struct Handle {
    context: Arc<Context>,
    worker: Mutex<Option<thread::JoinHandle<()>>>,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_create(
    configuration: *const c_char,
    callbacks: *const Callbacks,
) -> *mut Handle {
    if configuration.is_null() || callbacks.is_null() {
        return ptr::null_mut();
    }
    let Ok(config) = serde_json::from_str::<Config>(
        unsafe { CStr::from_ptr(configuration) }
            .to_str()
            .unwrap_or(""),
    ) else {
        return ptr::null_mut();
    };
    if (!config.headset_address.is_empty() && config.headset_address.parse::<IpAddr>().is_err())
        || !matches!(config.protocol.as_str(), "alvr" | "alxr" | "auto")
    {
        return ptr::null_mut();
    }
    let mut eyes = [Pose::default(); 2];
    eyes[0].position[0] = -0.0315;
    eyes[1].position[0] = 0.0315;
    let context = Arc::new(Context {
        video_queue: AtomicU32::new(config.video_queue.clamp(1, 4) as u32),
        config,
        callbacks: unsafe { *callbacks },
        stop: AtomicBool::new(false),
        enabled: AtomicBool::new(true),
        connected: AtomicBool::new(false),
        protocol: AtomicU32::new(0),
        generation: AtomicU64::new(0),
        keyframe: AtomicBool::new(true),
        microphone: AtomicBool::new(false),
        source_timestamp: AtomicU64::new(0),
        codec: Mutex::new(vec![]),
        codec_revision: AtomicU64::new(0),
        pending_recenter: AtomicI64::new(0),
        peer_model: Mutex::new(String::new()),
        peer_address: Mutex::new(String::new()),
        frames: Mutex::new(BTreeMap::new()),
        queues: Mutex::new(Queues::default()),
        wake: Condvar::new(),
        notify: tokio::sync::Notify::new(),
        views: Mutex::new((eyes, [Fov::default(); 2])),
        last_error: Mutex::new(String::new()),
        video_sent: AtomicU64::new(0),
        speaker_sent: AtomicU64::new(0),
        microphone_received: AtomicU64::new(0),
        tracking_received: AtomicU64::new(0),
        input_received: AtomicU64::new(0),
        queue_drops: AtomicU64::new(0),
        drops_at_connect: AtomicU64::new(0),
        timings: Mutex::new(metrics::Timings::default()),
        feedback: AtomicU64::new(0),
        decoded: AtomicU64::new(0),
        idr_requests: AtomicU64::new(0),
        haptics_sent: AtomicU64::new(0),
    });
    let thread_context = Arc::clone(&context);
    let worker = thread::spawn(move || run(thread_context));
    Box::into_raw(Box::new(Handle {
        context,
        worker: Mutex::new(Some(worker)),
    }))
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_stop(handle: *mut Handle) {
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return;
    };
    {
        let _guard = handle.context.queues.lock().unwrap();
        handle.context.stop.store(true, Ordering::Release);
    }
    handle.context.signal();
    if let Some(worker) = handle.worker.lock().unwrap().take() {
        let _ = worker.join();
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_destroy(handle: *mut Handle) {
    if handle.is_null() {
        return;
    }
    unsafe {
        pxr_alvr_stop(handle);
        drop(Box::from_raw(handle));
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_connected(handle: *const Handle) -> bool {
    !handle.is_null()
        && unsafe { &*handle }
            .context
            .connected
            .load(Ordering::Acquire)
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_generation(handle: *const Handle) -> u64 {
    if handle.is_null() {
        0
    } else {
        unsafe { &*handle }
            .context
            .generation
            .load(Ordering::Acquire)
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_video_drops(handle: *const Handle) -> u64 {
    unsafe { handle.as_ref() }.map_or(0, |h| {
        let ctx = &h.context;
        ctx.queue_drops.load(Ordering::Relaxed)
            .saturating_sub(ctx.drops_at_connect.load(Ordering::Relaxed))
    })
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_metrics(handle: *const Handle, out: *mut metrics::Metrics) {
    if let (Some(h), Some(out)) = unsafe { (handle.as_ref(), out.as_mut()) } {
        *out = h.context.metrics();
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_protocol(handle: *const Handle) -> u32 {
    if handle.is_null() {
        0
    } else {
        unsafe { &*handle }.context.protocol.load(Ordering::Acquire)
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_set_video_queue(handle: *mut Handle, limit: u32) {
    if let Some(handle) = unsafe { handle.as_ref() } {
        handle.context.video_queue.store(limit.clamp(1, 4), Ordering::Relaxed);
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_set_enabled(handle: *mut Handle, value: bool) {
    if let Some(handle) = unsafe { handle.as_ref() } {
        let _guard = handle.context.queues.lock().unwrap();
        if handle.context.enabled.swap(value, Ordering::AcqRel) != value {
            handle.context.signal();
        }
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_begin_frame(
    handle: *mut Handle,
    frame: i32,
    timestamp: u64,
) -> bool {
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return false;
    };
    let ctx = &handle.context;
    if !ctx.connected.load(Ordering::Acquire) {
        return false;
    }
    let timestamp = if timestamp > 0 {
        timestamp
    } else {
        ctx.source_timestamp.load(Ordering::Acquire)
    };
    if timestamp == 0 {
        return false;
    }
    let mut frames = ctx.frames.lock().unwrap();
    frames.insert(frame, timestamp);
    while frames.len() > 512 {
        frames.pop_first();
    }
    true
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_encoded(
    handle: *mut Handle,
    frame: i32,
    flags: u32,
    data: *const u8,
    length: usize,
) {
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return;
    };
    if data.is_null() || length == 0 || length > 32 * 1024 * 1024 {
        return;
    }
    let ctx = &handle.context;
    let bytes = unsafe { std::slice::from_raw_parts(data, length) };
    if flags & 2 != 0 {
        *ctx.codec.lock().unwrap() = bytes.to_vec();
        ctx.codec_revision.fetch_add(1, Ordering::Release);
        ctx.signal();
        return;
    }
    if !ctx.connected.load(Ordering::Acquire) {
        return;
    }
    let timestamp = ctx.frames.lock().unwrap().remove(&frame);
    let Some(timestamp) = timestamp else {
        // A missing tracking stamp also discards a potential HEVC reference.
        ctx.queues.lock().unwrap().waiting_for_idr = true;
        ctx.queue_drops.fetch_add(1, Ordering::Relaxed);
        ctx.keyframe.store(true, Ordering::Release);
        return;
    };
    let bytes = bytes.to_vec();
    let mut queues = ctx.queues.lock().unwrap();
    let (dropped, request) = queues.enqueue_video(ctx.video_queue.load(Ordering::Relaxed) as usize, Video {
        frame,
        queued: now_ns(),
        timestamp,
        flags,
        bytes,
    });
    if dropped != 0 {
        ctx.queue_drops.fetch_add(dropped as u64, Ordering::Relaxed);
        if request { ctx.keyframe.store(true, Ordering::Release); }
        if flags & 1 == 0 { return; }
    }
    drop(queues);
    ctx.signal();
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_speaker(
    handle: *mut Handle,
    data: *const u8,
    length: usize,
) -> bool {
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return false;
    };
    let ctx = &handle.context;
    if !ctx.config.game_audio
        || !ctx.connected.load(Ordering::Acquire)
        || data.is_null()
        || length == 0
        || length % 4 != 0
        || length > 3840
    {
        return false;
    }
    let mut queues = ctx.queues.lock().unwrap();
    if queues.audio.len() >= 20 {
        queues.audio.pop_front();
    }
    queues
        .audio
        .push_back(unsafe { std::slice::from_raw_parts(data, length) }.to_vec());
    drop(queues);
    ctx.signal();
    true
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_microphone(handle: *mut Handle, value: bool) -> bool {
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return false;
    };
    if !handle.context.config.headset_mic {
        return false;
    }
    handle.context.microphone.store(value, Ordering::Release);
    handle.context.connected.load(Ordering::Acquire)
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_haptic(
    handle: *mut Handle,
    hand: i32,
    duration: i64,
    frequency: f32,
    amplitude: f32,
) -> bool {
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return false;
    };
    let ctx = &handle.context;
    if !ctx.connected.load(Ordering::Acquire)
        || !(0..=1).contains(&hand)
        || !frequency.is_finite()
        || !amplitude.is_finite()
    {
        return false;
    }
    let mut queues = ctx.queues.lock().unwrap();
    if queues.haptics.len() >= 32 {
        queues.haptics.pop_front();
    }
    queues.haptics.push_back(Haptic {
        hand: hand as usize,
        duration: Duration::from_nanos(duration.clamp(0, 10_000_000_000) as u64),
        frequency: frequency.max(0.),
        amplitude: amplitude.clamp(0., 1.),
    });
    drop(queues);
    ctx.signal();
    true
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_take_keyframe_request(handle: *mut Handle) -> bool {
    unsafe { handle.as_ref() }.is_some_and(|h| h.context.keyframe.swap(false, Ordering::AcqRel))
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pxr_alvr_statistics(
    handle: *const Handle,
    buffer: *mut c_char,
    capacity: usize,
) -> usize {
    let text = unsafe { handle.as_ref() }
        .map(|h| h.context.statistics())
        .unwrap_or("{}".into());
    if !buffer.is_null() && capacity > 0 {
        let count = text.len().min(capacity - 1);
        unsafe {
            ptr::copy_nonoverlapping(text.as_ptr(), buffer.cast(), count);
            *buffer.add(count) = 0;
        }
    }
    text.len() + 1
}

#[cfg(test)]
mod video_tests {
    use super::*;
    fn packet(frame: i32, key: bool) -> Video {
        Video { frame, queued: 0, timestamp: frame as u64, flags: u32::from(key), bytes: vec![] }
    }
    #[test]
    fn drop_preserves_prefix_and_waits_across_drains() {
        let mut q = Queues::default();
        assert_eq!(q.enqueue_video(2, packet(1, true)), (0, false));
        assert_eq!(q.enqueue_video(2, packet(2, false)), (0, false));
        assert_eq!(q.enqueue_video(2, packet(3, false)), (1, true));
        assert_eq!(q.take_pending().0.unwrap().frame, 1);
        assert_eq!(q.video.len(), 1);
        assert_eq!(q.take_pending().0.unwrap().frame, 2);
        assert_eq!(q.enqueue_video(2, packet(4, false)), (1, false));
        assert!(q.take_pending().0.is_none());
        assert_eq!(q.enqueue_video(2, packet(5, true)), (0, false));
        assert_eq!(q.enqueue_video(2, packet(6, false)), (0, false));
        assert_eq!(q.enqueue_video(2, packet(7, true)), (2, false));
        assert_eq!(q.video.len(), 1);
        assert_eq!(q.video[0].frame, 7);
    }
}
