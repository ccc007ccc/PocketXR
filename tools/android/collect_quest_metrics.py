#!/usr/bin/env python3
"""Collect a selected Quest app's existing VrApi statistics without changing settings."""
import argparse
import json
import math
import os
from pathlib import Path
import re
import select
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
    fps = re.search(r'\bFPS=([0-9.]+)/([0-9.]+)', line)
    timestamp = re.match(r'\s*([0-9]+\.[0-9]+)\s+', line)
    if not fps or not timestamp:
        return None
    actual, target, epoch = float(fps[1]), float(fps[2]), float(timestamp[1])
    if not all(math.isfinite(value) and value > 0 for value in (actual, target, epoch)):
        return None
    # Commas can belong to a field (CPU/GPU clocks and LCnt's parentheses).
    # Only a comma followed by another key separates SDK fields.
    key = r'[A-Za-z0-9_&%/+.-]+'
    fields = dict(re.findall(r'(?:^|,)(' + key + r')=(.*?)(?=,' + key + r'=|$)',
                             line[fps.start():]))
    return {'epoch_seconds': epoch, 'fps': actual, 'refresh_hz': target, 'sdk_fields_raw': fields}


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
    parser.add_argument('output', type=Path)
    parser.add_argument('--package', default='com.vrchat.oculus.quest')
    parser.add_argument('--serial', required=True, help='Quest serial from adb devices')
    parser.add_argument('--seconds', type=int, default=1200)
    args = parser.parse_args()
    if not re.fullmatch(r'[a-zA-Z0-9_.]+', args.package) or not 1 <= args.seconds <= 1800:
        raise ValueError('Invalid package or collection duration')
    print(json.dumps(collect(['adb', '-s', args.serial], args.package, args.output, args.seconds)))


if __name__ == '__main__':
    main()
