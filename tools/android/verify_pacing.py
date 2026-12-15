#!/usr/bin/env python3
"""Compare app wake policies with and without capture in the same offline Android Scene."""
import argparse
import hashlib
import json
from pathlib import Path

from verify_runtime_capture import (check_projections, encoder_timing, frame_counts, read_json,
                                    read_rows, require)

ROOT = Path(__file__).resolve().parents[2]
ORDER = ['stock-quiet', 'adaptive-quiet', 'adaptive-capture', 'stock-capture']


def display_gaps(times, hz):
    # These are predicted display slots, not a measurement of wall time on the CPU.
    deltas = [b - a for a, b in zip(times, times[1:])]
    require(deltas and min(deltas) > 0, 'Missing or reordered display times')
    long_gaps = [i for i, delta in enumerate(deltas) if delta * hz > 1_500_000_000]
    return dict(max_ms=round(max(deltas) / 1e6, 3), after_frames=long_gaps)


def trial(folder, api, label):
    run = read_json(folder / 'run-summary.json')
    comp = read_json(folder / 'compositor-summary.json')
    wake = read_json(folder / 'wake-summary.json')
    require(run['success'] and run['api'] == api and run['mode'] == 'offline_test' and
            run['array_swapchain'] == (api == 'openxr') and run['session_stopped'] and run['runtime_destroyed']
            and run['elapsed_seconds'] >= run['requested_seconds'] == 6 and run['valid_pose_frames'] > 0,
            f'{folder}: wrong scene or incomplete run')
    require(len(comp['segments']) == 1 and comp['encoder_completed'], 'Incomplete encoding')
    segment = comp['segments'][0]
    settings = {key: segment[key] for key in ('eye_width', 'eye_height', 'refresh_hz', 'end_bitrate_mbps')}
    hz = settings['refresh_hz']
    n = comp['compositor_frames']
    require(segment['backend'] == 'offline' and segment['layout'] == 'independent_eyes' and
            segment['frames'] == n and len(segment['streams']) == 2 and
            all(s['eos'] and s['unmatched_pts'] == 0 and s['submitted'] == s['output'] == n
                for s in segment['streams']), 'Incomplete stereo output')
    require(wake['adaptive'] == label.startswith('adaptive-') and
            wake['predictions'] == run['frames'] and 0 <= wake['advanced'] <= wake['predictions'] and
            0 <= wake['peak_ns'] <= min(2_000_000, 1_000_000_000 // hz // 6) and
            wake['peak_ns'] <= wake['total_ns'] <= wake['peak_ns'] * wake['advanced'] and
            (wake['adaptive'] or wake['advanced'] == 0), 'Unexpected wake margin')
    counts = frame_counts(comp)
    require(counts['fresh'] <= run['rendered'], 'More different frames selected than submitted')
    result = dict(label=label, rendered=run['rendered'], elapsed_seconds=run['elapsed_seconds'],
                  unlatched=run['rendered'] - counts['fresh'], encoded_per_eye=n, wake=wake, **counts)
    if label.endswith('-quiet'):
        require(all(f.suffix == '.json' for f in folder.rglob('*') if f.is_file()),
                'Unexpected capture files with capture disabled')
    else:
        app = read_rows(folder / 'application-frames.jsonl')
        layers = read_rows(folder / 'compositor-frames.jsonl')
        check_projections(layers, comp)
        times = [r['display_time_ns'] for r in app if r['should_render']]
        sources = {r['source_display_time_ns'] for r in layers} - {0}
        require([r['frame'] for r in app] == list(range(run['frames'])) and
                [r['frame'] for r in layers] == list(range(n)) and
                len(times) == run['rendered'] and sources.issubset(times),
                'Inconsistent app and compositor journals')
        result['app_display_gaps'] = display_gaps([r['display_time_ns'] for r in app], hz)
        result['compositor_display_gaps'] = display_gaps([r['display_time_ns'] for r in layers], hz)
        result['max_app_display_gap_ms'] = result['app_display_gaps']['max_ms']
        result['first_display_time_ns'] = times[0]
        result['encoder_timing'] = []
        for eye in range(2):
            packets = read_rows(folder / f'eye-{eye}-packets.jsonl')
            require(sum(p['bytes'] for p in packets) == (folder / f'eye-{eye}.hevc').stat().st_size,
                    'Truncated encoder capture')
            result['encoder_timing'].append(encoder_timing(packets, n, hz))
    return settings, result


def compare(api, folder):
    log = (folder / 'checks.txt').read_text().splitlines()
    before, after = (folder / 'profile-hashes.txt').read_text().splitlines()
    require(before and before == after and 'INSTRUMENTATION_CODE: -1' in log and
            'INSTRUMENTATION_RESULT: stream=PocketXR offscreen checks passed' in log,
            'Test did not pass or profile changed')
    expected = {f'android/{m}/build/outputs/apk/{d}/{m}-debug{s}.apk' for m in ('app', 'scene')
                for d, s in (('debug', ''), ('androidTest/debug', '-androidTest'))}
    hashes = {}
    for line in (folder / 'apks.sha256').read_text().splitlines():
        digest, name = line.split(maxsplit=1)
        require(name in expected, 'Unexpected package')
        expected.remove(name)
        with (ROOT / name).open('rb') as apk:
            require(hashlib.file_digest(apk, 'sha256').hexdigest() == digest, f'Build changed: {name}')
        hashes[name] = digest
    require(not expected, 'Missing APK hash')
    trials = []
    settings = None
    for i, label in enumerate(ORDER + ORDER[::-1]):
        profile, row = trial(folder / f'{i}-{label}', api, label)
        require(settings is None or settings == profile, 'Different settings within comparison')
        settings = profile
        trials.append(row)
    return dict(settings=settings, groups=aggregate(trials), trials=trials, sha256=hashes, profiles_unchanged=True)


def aggregate(trials):
    groups = {}
    for label in ORDER:
        rows = [r for r in trials if r['label'] == label]
        counts = {k: sum(r[k] for r in rows) for k in
                  ('rendered', 'fresh', 'unlatched', 'reused', 'trailing_repeats', 'other_repeats')}
        groups[label] = dict(**counts, runs=len(rows), fresh_percent=round(100 * counts['fresh'] / counts['rendered'], 2),
                             fresh_per_second=round(counts['fresh'] / sum(r['elapsed_seconds'] for r in rows), 2))
    return groups


def combine(api, repeats):
    folders = [ROOT / 'artifacts' / f'pacing-{api}', *repeats]
    reports = [compare(api, f) for f in folders]
    trials = []
    batches = []
    for index, (folder, report) in enumerate(zip(folders, reports)):
        for key in ('settings', 'sha256'):
            require(report[key] == reports[0][key], f'{folder}: inconsistent {key}')
        trials.extend(dict(row, batch=index) for row in report['trials'])
        batches.append(dict(folder=folder.name, groups=report['groups']))
    starts = [r['first_display_time_ns'] for r in trials if 'first_display_time_ns' in r]
    require(len(starts) == len(set(starts)), 'Duplicate capture used in pacing comparison')
    return dict(reports[0], batches=batches, trials=trials, groups=aggregate(trials))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for api in ('openxr', 'vrapi'):
        parser.add_argument(f'--repeat-{api}', type=Path, action='append', default=[],
                            help='Additional eight-run folder for the same APKs and settings')
    parser.add_argument('--output', type=Path, default=ROOT / 'artifacts/pacing/verification.json')
    args = parser.parse_args()
    target = args.output
    target.parent.mkdir(parents=True, exist_ok=True)
    target.unlink(missing_ok=True)
    records = {api: combine(api, getattr(args, f'repeat_{api}')) for api in ('openxr', 'vrapi')}
    for key in ('settings', 'sha256'):
        require(records['openxr'][key] == records['vrapi'][key], f'Inconsistent {key}')
    target.write_text(json.dumps(dict(success=True, physical_headset=False, **records), indent=2) + '\n')
    for api, record in records.items():
        print(api, json.dumps(record['groups']))
