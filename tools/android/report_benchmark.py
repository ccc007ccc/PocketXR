#!/usr/bin/env python3
"""Summarize the full phone/WiVRn capture, with explicit duration and measurement scope."""
import argparse
import json
import math
from pathlib import Path


def rows(path):
    lines = path.read_text().splitlines()
    for number, line in enumerate(lines):
        try:
            yield json.loads(line)
        except json.JSONDecodeError:
            if number != len(lines) - 1:
                raise RuntimeError(f'Invalid record in {path.name}')


def percentiles(values):
    values = sorted(value for value in values if math.isfinite(value))
    if not values:
        return None
    return {f'p{percent}': round(values[(len(values)-1)*percent//100], 3) for percent in (50, 95, 99)}


def stage_timings(feedback):
    # Each dict has already been merged by connection, eye and picture.
    # Network spans cross clocks and include packetization and reassembly.
    stages = {
        'encode': ('encode_begin', 'encode_end'),
        'output_to_send': ('encode_end', 'send_begin'),
        'send_to_last_packet': ('send_begin', 'received_last_packet'),
        'decode': ('sent_to_decoder', 'received_from_decoder'),
        'decoded_to_first_blit': ('received_from_decoder', 'blitted'),
        'first_blit_to_predicted_display': ('blitted', 'predicted_display_time'),
    }
    results = {}
    for name, (start, end) in stages.items():
        samples = [(r[end]-r[start])/1e6 for r in feedback.values()
                   if 0 < r.get(start, 0) <= r.get(end, 0)]
        results[name] = {'samples': len(samples), 'ms': percentiles(samples)}
    return results


def stereo_feedback(slots, compositions, feedback=None):
    # Ignore monocular feedback and mismatched pairs. Count a source once
    # even when it was encoded multiple times or reprojected by the client.
    sources = {c['frame']: c.get('source_display_time_ns', 0) for c in compositions}
    first = {}
    incomplete = mismatched = repeats = regressions = 0
    last = None
    for timestamp, eyes in sorted(slots.items()):
        if 0 not in eyes or 1 not in eyes:
            incomplete += 1
        elif eyes[0] != eyes[1]:
            mismatched += 1
        else:
            frame = eyes[0]
            if last is not None:
                repeats += frame == last
                regressions += frame < last
            last = frame
            first.setdefault(frame, timestamp)
    active = {}
    for frame, timestamp in first.items():
        if sources.get(frame):
            active.setdefault(sources[frame], timestamp)
    times = sorted(active.values())
    span_ns = times[-1]-times[0] if len(times)>1 else 0
    span = span_ns/1e9
    intervals = [(b-a)/1e6 for a, b in zip(times, times[1:])]
    # Subtract source submission spacing from the spacing seen at the
    # headset. A pause in the game alone should not count as a stream stall.
    # Use only consecutive, first-use stereo pairs with both timestamps.
    excess = []
    pair_latency = []
    receive_gaps = []
    previous = None
    for frame, timestamp in first.items():
        if not sources.get(frame):
            previous = None
            continue
        starts = [(feedback or {}).get((eye, frame), {}).get('encode_begin', 0) for eye in (0, 1)]
        start = min(starts)
        if 0 < start <= timestamp:
            pair_latency.append((timestamp-start)/1e6)
        received = [(feedback or {}).get((eye, frame), {}).get('received_last_packet', 0) for eye in (0, 1)]
        ready = max(received) if min(received) > 0 else 0
        if previous and start > previous[1] and frame > previous[2]:
            excess.append(max(0, (timestamp-previous[0])-(start-previous[1]))/1e6)
            if excess[-1] > 50 and previous[3] and ready > previous[3]:
                # Same headset clock at both endpoints. This includes sender
                # stalls and reassembly, so cannot isolate radio latency.
                receive_gaps.append((ready-previous[3])/1e6)
        previous = (timestamp, start, frame, ready) if start else None
    return {
        'feedback_display_slots': len(slots),
        'incomplete_eye_slots': incomplete,
        'mismatched_eye_slots': mismatched,
        'repeated_stereo_slots': repeats,
        'regressed_stereo_slots': regressions,
        'stereo_encode_to_first_predicted_display_ms': percentiles(pair_latency),
        'last_packet_gaps_during_over_50ms_excess_ms': percentiles(receive_gaps),
        'unique_stereo_frames': len(first),
        'unique_displayed_sources': len(times),
        'source_display_span_ns': span_ns,
        'source_display_span_seconds': round(span, 3),
        'longest_source_gap_ms': round(max(intervals), 3) if intervals else None,
        'displayed_source_fps': round((len(times)-1)/span, 2) if span else None,
        'displayed_source_intervals_ms': percentiles(intervals),
        'stereo_interval_excess_ms': percentiles(excess),
        'stereo_intervals_compared': len(excess),
        'stereo_intervals_over_50ms_excess': sum(value > 50 for value in excess),
    }


def transport_summary(root, journals, packets, displayed):
    final = root / 'transport-summary.json'
    if final.is_file():
        return json.loads(final.read_text()), 'final'
    snapshot = root / 'transport-disconnect-summary.json'
    if not snapshot.is_file():
        return {}, 'missing'
    # Android may stop a game without destroying its OpenXR instance. Only
    # use a disconnect record tied to the complete, single feedback journal.
    data = json.loads(snapshot.read_text())
    if (not isinstance(data, dict) or len(journals) != 1 or data.get('journal') != journals[0].name or
            not packets or type(data.get('feedback_packets')) is not int or data['feedback_packets'] != packets or
            type(data.get('displayed_feedback')) is not int or data['displayed_feedback'] != displayed):
        return {}, 'unverified_disconnect'
    return data, 'disconnect'


def summarize(directory, required_seconds):
    root = directory / 'runtime' if (directory / 'runtime').is_dir() else directory
    run = json.loads((directory / 'run-summary.json').read_text())
    if run.get('image_check'):
        raise RuntimeError('Image-only capture holds sampled frames. Run without --images to measure performance.')
    duration = run.get('elapsed_seconds', run.get('observation_seconds', 0))
    offline = run.get('offline_test', run.get('mode') == 'offline_test')
    feedback = {}
    sessions = []
    compositions = list(rows(root / 'compositor-frames.jsonl'))
    journals = sorted(root.glob('feedback-*.jsonl'))
    packet_count = displayed_count = 0
    for file in journals:
        slots = {}
        eye_frames = {}
        for value in rows(file):
            key = (file.name, value['eye'], value['frame'])
            packet_count += 1
            if timestamp := value.get('predicted_display_time', 0):
                displayed_count += 1
                slots.setdefault(timestamp, {})[value['eye']] = value['frame']
            merged = feedback.setdefault(key, {})
            eye_frames[key[1:]] = merged
            # A repeated display must not inflate first-display latency.
            for field, timestamp in value.items():
                if field not in ('eye', 'frame') and timestamp > 0:
                    merged[field] = min(merged.get(field, timestamp), timestamp)
        if slots:
            sessions.append(dict(journal=file.name, **stereo_feedback(slots, compositions, eye_frames)))
    decoded, displayed = [], []
    for value in feedback.values():
        start = value.get('encode_begin', 0)
        if start > 0 and value.get('received_from_decoder', 0) >= start:
            decoded.append((value['received_from_decoder']-start)/1e6)
        if start > 0 and value.get('predicted_display_time', 0) >= start:
            displayed.append((value['predicted_display_time']-start)/1e6)
    times = [value['display_time_ns'] for value in compositions]
    application_times = sorted({value['source_display_time_ns'] for value in compositions
                                if value.get('source_display_time_ns', 0) > 0})
    intervals = [(b-a)/1e6 for a, b in zip(application_times, application_times[1:]) if b > a]
    transport, transport_source = transport_summary(root, journals, packet_count, displayed_count)
    generations = transport.get('connection_generations')
    metrics_path = directory / 'phone-metrics.jsonl'
    telemetry = list(rows(metrics_path)) if metrics_path.is_file() else []
    timing_path = root / 'vrapi-frame-timing.jsonl'
    timing = list(rows(timing_path)) if timing_path.is_file() else []
    cpu = [value for value in timing if value.get('kind') == 'render_thread']
    if cpu:
        stable_after = min(value['end_monotonic_ns'] for value in cpu) + 5_000_000_000
        cpu = [value for value in cpu if value['end_monotonic_ns'] >= stable_after]
    stable_frames = {(value['thread'], value['frame']) for value in cpu}
    gpu = [value for value in timing if value.get('kind') == 'gpu_interval'
           and value.get('gpu_interval_ns') is not None and not value.get('disjoint')
           and (value['thread'], value['frame']) in stable_frames]
    span = (times[-1]-times[0])/1e9 if len(times)>1 else 0
    # A long-running launcher or repeated display of a frozen frame is not
    # evidence that distinct stereo sources spanned the requested duration.
    source_span_met = (len(sessions) == 1 and
                       sessions[0]['source_display_span_ns'] >= required_seconds * 1_000_000_000)
    result = {
        'requested_minimum_seconds': required_seconds,
        'observed_seconds': duration,
        'single_session_source_span_met': source_span_met,
        'remote_duration_gate_passed': bool(not offline and duration >= required_seconds and source_span_met
                                          and type(generations) is int and generations == 1),
        'benchmark_complete': False,
        'compositor_frames': len(compositions),
        'compositor_time_span_seconds': round(span, 3),
        'unique_latched_application_frames': len(application_times),
        'latched_application_frame_intervals_ms': percentiles(intervals),
        'unique_feedback_frames': len(feedback),
        'wivrn_display_sessions': sessions,
        'wivrn_stages': stage_timings(feedback),
        'swap_ms': percentiles(v['swap_ns']/1e6 for v in compositions if 'swap_ns' in v),
        'input_queue_ms': percentiles(v['input_queue_ns']/1e6 for v in compositions if 'input_queue_ns' in v),
        'encode_submission_to_client_decoded_ms': percentiles(decoded),
        'encode_submission_to_predicted_display_ms': percentiles(displayed),
        'decoded_feedback_samples': len(decoded),
        'predicted_display_samples': len(displayed),
        'predicted_display_is_optical_latency': False,
        'transport': transport,
        'transport_source': transport_source,
        'phone_telemetry_samples': len(telemetry),
        'gpu_clock_hz': percentiles([value['gpu_clock_hz'] for value in telemetry
                                    if value.get('gpu_clock_hz') is not None]),
        'battery_statuses': sorted({value['battery_status'] for value in telemetry if value.get('battery_status')}),
        'battery_power_calibrated': False,
        'render_thread_cpu_samples': len(cpu),
        'render_thread_frame_wall_ms': percentiles([value['frame_wall_ns']/1e6 for value in cpu]),
        'render_thread_cpu_ms': percentiles([value['render_thread_cpu_ns']/1e6 for value in cpu]),
        'valid_gpu_interval_samples': len(gpu),
        'gpu_timestamp_interval_ms': percentiles([value['gpu_interval_ns']/1e6 for value in gpu]),
        'gpu_time_scope': 'GPU timestamp interval from SDK BeginFrame to SubmitFrame; not whole-process GPU busy time',
        'render_thread_cpu_and_gpu_intervals_measured': bool(cpu and gpu),
        'whole_application_cpu_gpu_execution_times_measured': False,
        'quest_local_comparison_provided': False,
    }
    (directory / 'benchmark-summary.json').write_text(json.dumps(result, indent=2) + '\n')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--minimum-seconds', type=int, default=1200)
    args = parser.parse_args()
    if not 1 <= args.minimum_seconds <= 1800:
        raise RuntimeError('Invalid duration gate')
    print(json.dumps(summarize(args.directory.resolve(), args.minimum_seconds)))


if __name__ == '__main__':
    main()
