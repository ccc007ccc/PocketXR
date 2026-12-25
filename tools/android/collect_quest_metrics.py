#!/usr/bin/env python3
"""Collect one Quest app's VrApi statistics or summarize an existing capture offline."""
import argparse
from collections import Counter
import json
import math
import os
from pathlib import Path
import re
import select
from statistics import mean
import subprocess
import time


def current_pid(adb, package):
    value = subprocess.run(adb + ['shell', 'pidof', '-s', package], capture_output=True,
                           text=True, timeout=10)
    pid = value.stdout.strip()
    if value.returncode or not re.fullmatch(r'[0-9]+', pid):
        raise RuntimeError(f'{package} is not running')
    return pid


def parse(line):
    fps = re.search(r'\bFPS=([0-9]+(?:\.[0-9]+)?)/([0-9]+(?:\.[0-9]+)?)(?=,|\s|$)', line)
    timestamp = re.match(r'\s*([0-9]+\.[0-9]+)\s+', line)
    if not fps or not timestamp:
        return None
    actual, target, epoch = float(fps[1]), float(fps[2]), float(timestamp[1])
    if not math.isfinite(actual) or not all(math.isfinite(v) and v > 0 for v in (target, epoch)):
        return None
    # Commas can belong to a field (CPU/GPU clocks and LCnt's parentheses).
    # Only a comma followed by another key separates SDK fields.
    key = r'[A-Za-z0-9_&%/+.-]+'
    fields = dict(re.findall(r'(?:^|,)(' + key + r')=(.*?)(?=,' + key + r'=|$)',
                             line[fps.start():]))
    return {'epoch_seconds': epoch, 'fps': actual, 'refresh_hz': target, 'sdk_fields_raw': fields}


def summarize_samples(samples):
    times = [r['epoch_seconds'] for r in samples]
    fps = sorted(r['fps'] for r in samples)
    # These are equal-weight SDK reports, not individual frame intervals.
    quantiles = {f'p{p}': fps[(len(fps)-1)*p//100] for p in (1, 5, 50)}
    return dict(samples=len(samples), span_seconds=round(times[-1]-times[0], 6),
                max_gap_seconds=round(max(b-a for a, b in zip(times, times[1:])), 6) if len(times) > 1 else None,
                refresh_hz=dict(Counter(f"{r['refresh_hz']:g}" for r in samples)),
                over_refresh_samples=sum(r['fps'] > r['refresh_hz'] for r in samples),
                reported_fps=dict(mean=round(mean(fps), 3), **quantiles))


def report(path, skip_seconds=0):
    if not math.isfinite(skip_seconds) or skip_seconds < 0:
        raise ValueError('Invalid warm-up duration')
    samples, pids = [], set()
    invalid = unidentified = 0
    with path.open(encoding='utf-8', errors='replace') as stream:
        for line in stream:
            if path.suffix == '.jsonl':
                try:
                    row = json.loads(line)
                except json.JSONDecodeError:
                    row = None
            else:
                if not re.search(r'\bFPS=', line):
                    continue
                row = parse(line)
                # Standard logcat -v epoch includes PID and TID, optionally a UID.
                match = re.match(r'\s*\d+\.\d+\s+(?:\S+\s+)?(\d+)\s+\d+\s+\w\s+VrApi\s*:', line)
                if row and match:
                    row['pid'] = int(match[1])
            if (not isinstance(row, dict) or
                    any(type(row.get(k)) not in (int, float) or not math.isfinite(row[k])
                        for k in ('epoch_seconds', 'fps', 'refresh_hz')) or
                    row['epoch_seconds'] <= 0 or row['fps'] < 0 or row['refresh_hz'] <= 0 or
                    ('pid' in row and (type(row['pid']) is not int or row['pid'] <= 0))):
                invalid += 1
                continue
            if 'pid' in row:
                pids.add(row['pid'])
                if len(pids) > 1:
                    raise ValueError('Multiple Quest processes in one capture')
            else:
                unidentified += 1
            if samples and row['epoch_seconds'] <= samples[-1]['epoch_seconds']:
                raise ValueError('Duplicate or reversed Quest timestamps')
            samples.append(row)
    if not samples:
        raise ValueError('No valid VrApi samples')
    start = samples[0]['epoch_seconds'] + skip_seconds
    kept = [r for r in samples if r['epoch_seconds'] >= start]
    if len(kept) < 2:
        raise ValueError('Need at least two VrApi samples after warm-up')
    origin = kept[0]['epoch_seconds']
    half = (kept[-1]['epoch_seconds']-origin) / 2
    split = next(i for i, r in enumerate(kept) if r['epoch_seconds']-origin >= half)
    return dict(**summarize_samples(kept), skip_seconds=skip_seconds, skipped_samples=len(samples)-len(kept),
                invalid_records=invalid, single_pid_verified=not unidentified,
                first_half=summarize_samples(kept[:split]), second_half=summarize_samples(kept[split:]),
                fps_scope='Equally weighted Quest VrApi application FPS reports',
                same_world_verified=False, performance_gain_established=False, benchmark_complete=False)


def collect(adb, package, output, seconds):
    pid = current_pid(adb, package)
    output.mkdir(parents=True, exist_ok=True)
    samples = []
    started = time.monotonic()
    deadline = started + seconds
    next_pid_check = started + 10
    process_survived = True
    arguments = adb + ['logcat', '--pid=' + pid, '-v', 'epoch', '-T', '1', 'VrApi:I', '*:S']
    with (output / 'quest-vrapi.txt').open('w') as raw, (output / 'quest-metrics.jsonl').open('w') as journal:
        process = subprocess.Popen(arguments, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            pending = b''
            while time.monotonic() < deadline:
                now = time.monotonic()
                if now >= next_pid_check:
                    try:
                        process_survived = current_pid(adb, package) == pid
                    except RuntimeError:
                        process_survived = False
                    if not process_survived:
                        break
                    next_pid_check = now + 10
                ready, _, _ = select.select([process.stdout], [], [], min(0.5, max(0, deadline - now)))
                if not ready:
                    if process.poll() is not None:
                        raise RuntimeError('Quest logcat terminated during collection')
                    continue
                chunk = os.read(process.stdout.fileno(), 65536)
                if not chunk:
                    raise RuntimeError('Quest logcat closed during collection')
                pending += chunk
                lines = pending.split(b'\n')
                pending = lines.pop()
                for value in lines:
                    line = value.decode('utf-8', errors='replace')
                    raw.write(line + '\n')
                    sample = parse(line)
                    if sample is not None:
                        sample.update({'package': package, 'pid': int(pid),
                                       'received_monotonic_ns': time.monotonic_ns()})
                        journal.write(json.dumps(sample) + '\n')
                        samples.append(sample)
                raw.flush()
                journal.flush()
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)
    elapsed = time.monotonic() - started
    span = samples[-1]['epoch_seconds'] - samples[0]['epoch_seconds'] if len(samples) > 1 else 0
    result = {'package': package, 'pid': int(pid), 'requested_seconds': seconds,
              'elapsed_seconds': round(elapsed, 3), 'sdk_samples': len(samples),
              'sdk_time_span_seconds': round(span, 3), 'process_survived': process_survived,
              'source': 'original_app_VrApi_logcat', 'changes_device_settings': False,
              'fps_scope': 'application FPS reported by Quest VrApi',
              'other_sdk_fields': 'raw names and units; no whole-process CPU/GPU interpretation',
              'benchmark_complete': False}
    (output / 'quest-metrics-summary.json').write_text(json.dumps(result, indent=2) + '\n')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', nargs='?', type=Path, help='destination for a live collection')
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--serial', help='Quest serial from adb devices')
    mode.add_argument('--report', type=Path, help='single-process VrApi epoch log or quest-metrics.jsonl')
    parser.add_argument('--skip-seconds', type=float, help='exclude warm-up from the first valid sample in --report')
    parser.add_argument('--package', help='live package, default com.vrchat.oculus.quest')
    parser.add_argument('--seconds', type=int, help='live duration, default 1200')
    args = parser.parse_args()
    if args.report:
        if any(v is not None for v in (args.output, args.package, args.seconds)):
            parser.error('--report does not accept live collection options')
        print(json.dumps(report(args.report, args.skip_seconds or 0), indent=2))
        return
    if args.output is None or args.skip_seconds is not None:
        parser.error('--serial requires an output directory and does not accept --skip-seconds')
    if args.package is None:
        args.package = 'com.vrchat.oculus.quest'
    if args.seconds is None:
        args.seconds = 1200
    if not re.fullmatch(r'[a-zA-Z0-9_.]+', args.package) or not 1 <= args.seconds <= 1800:
        raise ValueError('Invalid package or collection duration')
    print(json.dumps(collect(['adb', '-s', args.serial], args.package, args.output, args.seconds)))


if __name__ == '__main__':
    main()
