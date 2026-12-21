use std::{collections::VecDeque, time::Duration};

// Keep in sync with native/stream_metrics.h.
#[repr(C)]
#[derive(Clone, Copy, Default, serde::Serialize)]
pub struct Metrics {
    pub queue_drops: u64,
    pub queue_depth: u64,
    pub video_sent: u64,
    pub feedback_packets: u64,
    pub loss_events: u64,
    pub queue_ns: u64,
    pub send_ns: u64,
    pub network_ns: u64,
    pub decode_ns: u64,
    pub decoder_queue_ns: u64,
    pub render_ns: u64,
    pub vsync_ns: u64,
    pub pipeline_ns: u64,
    pub frame_interval_ns: u64,
    pub rtt_ns: u64,
    pub stereo_displays: u64,
}

fn sample(avg: &mut u64, value: Duration) {
    if value > Duration::from_secs(1) {
        return;
    }
    let ns = value.as_nanos() as u64;
    *avg = if *avg == 0 { ns } else { (*avg * 7 + ns) / 8 };
}

#[derive(Default)]
pub struct Timings {
    pub metrics: Metrics,
    // Both endpoints measure intervals on their own clocks. The original
    // tracking timestamp only identifies the corresponding video picture.
    tracking: VecDeque<(u64, i64)>,
    sent: VecDeque<(u64, Duration)>,
}

impl Timings {
    pub fn track(&mut self, timestamp: u64, now: i64) {
        self.tracking.push_back((timestamp, now));
        if self.tracking.len() > 512 {
            self.tracking.pop_front();
        }
    }

    pub fn video(&mut self, timestamp: u64, queued: i64, begin: i64, end: i64) {
        self.metrics.video_sent += 1;
        sample(
            &mut self.metrics.queue_ns,
            Duration::from_nanos((begin - queued) as u64),
        );
        sample(
            &mut self.metrics.send_ns,
            Duration::from_nanos((end - begin) as u64),
        );
        if let Some((_, start)) = self.tracking.iter().rev().find(|(t, _)| *t == timestamp) {
            self.sent
                .push_back((timestamp, Duration::from_nanos((begin - start) as u64)));
            if self.sent.len() > 128 {
                self.sent.pop_front();
            }
        }
    }

    pub fn report20(&mut self, r: &packets20::ClientStatistics) {
        let m = &mut self.metrics;
        m.feedback_packets += 1;
        if r.video_decode.is_zero() && r.total_pipeline_latency.is_zero() {
            return; // Local capture peer only acknowledges receipt.
        }
        sample(&mut m.decode_ns, r.video_decode);
        sample(&mut m.decoder_queue_ns, r.video_decoder_queue);
        sample(&mut m.render_ns, r.rendering);
        sample(&mut m.vsync_ns, r.vsync_queue);
        sample(&mut m.pipeline_ns, r.total_pipeline_latency);
        sample(&mut m.frame_interval_ns, r.frame_interval);
        if let Some(i) = self
            .sent
            .iter()
            .position(|(t, _)| *t as u128 == r.target_timestamp.as_nanos())
        {
            // ALVR's residual includes the tracking uplink and the video downlink.
            let (_, local) = self.sent.remove(i).unwrap();
            let network = r
                .total_pipeline_latency
                .saturating_sub(local)
                .saturating_sub(r.video_decode)
                .saturating_sub(r.video_decoder_queue)
                .saturating_sub(r.rendering)
                .saturating_sub(r.vsync_queue);
            sample(&mut m.network_ns, network);
        }
    }

    pub fn report18(&mut self, r: &sockets18::TimeSyncPacket) {
        let m = &mut self.metrics;
        m.feedback_packets += 1;
        // Legacy reports are already one-second averages, in microseconds.
        m.decode_ns = r.average_decode_latency.min(1_000_000) * 1000;
        m.network_ns = u64::from(r.average_transport_latency.min(1_000_000)) * 1000;
        m.decoder_queue_ns = u64::from(r.idle_time.min(1_000_000)) * 1000;
        m.pipeline_ns = u64::from(r.server_total_latency.min(1_000_000)) * 1000;
        if (1.0..=240.0).contains(&r.fps) {
            m.frame_interval_ns = (1e9 / r.fps) as u64;
        }
        if r.packets_lost_in_second != 0 || r.fec_failure_in_second != 0 || r.fec_failure != 0 {
            m.loss_events += 1;
        }
    }
}
