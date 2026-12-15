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


def summarize(directory, required_seconds):
    root = directory / 'runtime' if (directory / 'runtime').is_dir() else directory
    run = json.loads((directory / 'run-summary.json').read_text())
    duration = run.get('elapsed_seconds', run.get('observation_seconds', 0))
    offline = run.get('offline_test', run.get('mode') == 'offline_test')
    feedback = {}
    for file in sorted(root.glob('feedback-*.jsonl')):
        for value in rows(file):
            key = (file.name, value['eye'], value['frame'])
            merged = feedback.setdefault(key, {})
            # Late partial feedback must not clear a previous completed phase.
            for field, timestamp in value.items():
                if field not in ('eye', 'frame'):
                    merged[field] = max(merged.get(field, 0), timestamp)
    decoded, displayed = [], []
    for value in feedback.values():
        start = value.get('encode_begin', 0)
        if start > 0 and value.get('received_from_decoder', 0) >= start:
            decoded.append((value['received_from_decoder']-start)/1e6)
        if start > 0 and value.get('predicted_display_time', 0) >= start:
            displayed.append((value['predicted_display_time']-start)/1e6)
    compositions = list(rows(root / 'compositor-frames.jsonl'))
    times = [value['display_time_ns'] for value in compositions]
    application_times = sorted({value['source_display_time_ns'] for value in compositions
                                if value.get('source_display_time_ns', 0) > 0})
    intervals = [(b-a)/1e6 for a, b in zip(application_times, application_times[1:]) if b > a]
    transport_path = root / 'transport-summary.json'
    transport = json.loads(transport_path.read_text()) if transport_path.is_file() else {}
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
    result = {
        'requested_minimum_seconds': required_seconds,
        'observed_seconds': duration,
        'remote_duration_gate_passed': bool(not offline and duration >= required_seconds
                                          and transport.get('connection_generations') == 1),
        'benchmark_complete': False,
        'compositor_frames': len(compositions),
        'compositor_time_span_seconds': round(span, 3),
        'unique_latched_application_frames': len(application_times),
        'latched_application_frame_intervals_ms': percentiles(intervals),
        'unique_feedback_frames': len(feedback),
        'encode_submission_to_client_decoded_ms': percentiles(decoded),
        'encode_submission_to_predicted_display_ms': percentiles(displayed),
        'decoded_feedback_samples': len(decoded),
        'predicted_display_samples': len(displayed),
        'predicted_display_is_optical_latency': False,
        'transport': transport,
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
