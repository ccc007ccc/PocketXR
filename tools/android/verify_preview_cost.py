#!/usr/bin/env python3
"""Verify fixed-bitrate, no-capture preview comparisons against a local ALVR peer."""
import json
from statistics import mean

from preview_game_capture import DECODER_THREADS
from verify_preview_loopback import ROOT, check_run
from verify_runtime_capture import command, read_json, require

MODES = ('off', 'right', 'stereo')


def windows(samples, rotation):
    # Reply i sets the mode for interval i+1. Discard two transition intervals
    # in each block. In particular, interval 6 still belongs to the first mode.
    require(20 <= len(samples) <= 22, 'Incomplete 21-second sample sequence')
    require(all(800_000_000 <= b['time_ns'] - a['time_ns'] <= 1_200_000_000 and
                a['video_drops'] <= b['video_drops'] for a, b in zip(samples, samples[1:])),
            'Interrupted session or discontinuous counters')
    for index, s in enumerate(samples):
        mode = (rotation + index // 6) % 3 if index < 18 else 0
        require(s['mode'] == mode and s['requested'] == s['encoder_target'] == 30 and
                s['rejected_target'] == 0 and (s['width'], s['height'], s['hz']) == (1548, 1656, 72),
                'Changes in test order, geometry or bitrate')
        require(min(s[k] for k in ('video_drops', 'fps', 'app_fps', 'fresh_fps', 'reuse_fps', 'encode_us', 'kbps')) >= 0
                and 0 <= s['thermal_status'] <= 6, 'Invalid telemetry')
    require(samples[-1]['preview_mode'] == samples[-1]['preview_fps'] == 0, 'Preview failed to stop')
    selected = {}
    for block in range(3):
        mode = (rotation + block) % 3
        measured = []
        for index in range(block * 6 + 3, block * 6 + 7):
            s = samples[index]
            require(s['preview_mode'] == mode and 0 < s['fps'] and s['encode_us'] > 0 and
                    (mode == 0 and s['preview_fps'] == s['preview_limit'] == 0 or
                     mode != 0 and s['preview_limit'] in (6, 12, 24) and 0 < s['preview_fps'] <= 25),
                    f'Incorrect active preview or stalled encoder at sample {index}')
            measured.append(dict(s, drops=s['video_drops'] - samples[index - 1]['video_drops']))
        selected[MODES[mode]] = measured
    return selected


def summarize(rows):
    def avg(key):
        return round(mean(r[key] for r in rows), 2)
    return dict(samples=len(rows), app_fps=avg('app_fps'), fresh_fps=avg('fresh_fps'), reuse_fps=avg('reuse_fps'),
                encoder_fps=avg('fps'), preview_fps=avg('preview_fps'),
                mean_encode_ms=round(avg('encode_us') / 1000, 3),
                video_drops=sum(r['drops'] for r in rows),
                reduced_samples=sum(0 < r['preview_limit'] < 24 for r in rows))


def decode(folder):
    peer = read_json(folder / 'peer.json')
    probe = command(['ffprobe', '-v', 'error', '-threads', str(DECODER_THREADS), '-count_frames',
                     '-select_streams', 'v:0', '-show_entries', 'stream=codec_name,width,height,nb_read_frames',
                     '-of', 'json', str(folder / 'stereo.hevc')])
    stream, = json.loads(probe.stdout)['streams']
    require(not probe.stderr.strip() and stream['codec_name'] == 'hevc' and
            (stream['width'], stream['height']) == (3096, 1656) and
            int(stream['nb_read_frames']) == peer['frames'] >= peer['keyframes'] > 0,
            f'{folder}: incomplete or invalid stereo video')
    return peer['frames']


def compare(api):
    totals = {m: [] for m in MODES}
    rounds = []
    hashes = None
    for rotation in range(3):
        folder = ROOT / 'artifacts' / f'preview-cost-{api}' / f'round-{rotation}'
        current = check_run(folder)
        require(hashes is None or current == hashes, 'Test binaries changed')
        hashes = current
        scene = folder / 'scene'
        run = read_json(scene / 'run-summary.json')
        require(run['api'] == api and run['array_swapchain'] == (api == 'openxr') and
                run['mode'] == 'remote' and run['success'] and run['runtime_destroyed'] and
                run['session_stopped'] and run['elapsed_seconds'] >= run['requested_seconds'] == 21 and
                run['rendered'] > 0 and run['valid_pose_frames'] > 0, 'Wrong scene or incomplete session')
        require(list(scene.iterdir()) == [scene / 'run-summary.json'] and not (folder / 'shots.json').exists(),
                'Unexpected diagnostic capture in preview performance run')
        samples = read_json(folder / 'samples.json')
        selected = windows(samples, rotation)
        for mode, rows in selected.items():
            totals[mode].extend(rows)
        temps = [s['battery_deci_c'] / 10 for s in samples if 'battery_deci_c' in s]
        rounds.append(dict(order=list(selected), rendered=run['rendered'], seconds=run['elapsed_seconds'],
                           received_and_decoded=decode(folder / 'received'),
                           last_reported_drops=samples[-1]['video_drops'],
                           battery_range_c=[min(temps), max(temps)] if temps else None,
                           thermal_statuses=sorted({s['thermal_status'] for s in samples}),
                           modes={m: summarize(rows) for m, rows in selected.items()}))
    modes = {m: summarize(rows) for m, rows in totals.items()}
    for mode in MODES[1:]:
        modes[mode]['fresh_fps_delta_vs_off'] = round(mean(
            b['fresh_fps'] - a['fresh_fps'] for a, b in zip(totals['off'], totals[mode])), 2)
    return dict(modes=modes, rounds=rounds, sha256=hashes)


if __name__ == '__main__':
    target = ROOT / 'artifacts/preview-cost/verification.json'
    target.parent.mkdir(parents=True, exist_ok=True)
    target.unlink(missing_ok=True)
    result = dict(success=True, physical_headset=False, game_tested=False, profiles_unchanged=True,
                  backend='alvr', eye_width=1548, eye_height=1656, refresh_hz=72, target_mbps=30,
                  capture_enabled=False, interval_seconds=1, discarded_per_block=2)
    for api in ('openxr', 'vrapi'):
        result[api] = compare(api)
        print(api, json.dumps(result[api]['modes']), flush=True)
    require(result['openxr']['sha256'] == result['vrapi']['sha256'], 'APIs used different binaries')
    target.write_text(json.dumps(result, indent=2) + '\n')
