#!/usr/bin/env python3
"""Check a paired six-block VRChat comparison from test_live_preview.sh."""
import argparse
import hashlib
import json
from pathlib import Path
from statistics import median

from collect_quest_metrics import parse
from verify_preview_cost import MODES, ROOT, summarize
from verify_runtime_capture import read_rows, require

ORDER = (0, 1, 2, 2, 1, 0)


def analyze(rows):
    require([s['index'] for s in rows] == list(range(63)), 'Incomplete preview trial')
    first = rows[0]
    profile = {k: first[k] for k in ('backend', 'width', 'height', 'hz', 'encoder_target', 'saved')}
    require(profile['backend'] in ('pocketxr', 'wivrn', 'alvr', 'alxr') and profile['saved'] in range(3) and
            min(profile[k] for k in ('width', 'height', 'hz', 'encoder_target')) > 0, 'Invalid session')
    for i, row in enumerate(rows):
        require(all(row[k] == v for k, v in profile.items()) and row['rejected_target'] == 0 and
                row['next'] == (ORDER[i // 10] if i < 60 else first['saved']), 'Trial settings changed')
        require(min(row[k] for k in ('app_fps', 'fresh_fps', 'reuse_fps', 'fps', 'kbps', 'encode_us',
                                     'preview_fps', 'preview_limit', 'video_drops', 'thermal_status')) >= 0,
                'Missing counters')
        if i:
            require(0 < row['time_ms'] - rows[i - 1]['time_ms'] <= 2500 and
                    row['video_drops'] >= rows[i - 1]['video_drops'], 'Broken session timeline')
    require(rows[-1]['preview_mode'] == first['saved'] and
            bool(rows[-1]['preview_fps']) == bool(first['saved']), 'Preview was not restored')
    duration = rows[60]['time_ms'] - first['time_ms']
    require(58_000 <= duration <= 62_000, 'Incomplete timing window')
    totals = {name: [] for name in MODES}
    blocks = []
    for i, mode in enumerate(ORDER):
        start = i * 10
        # Each reply affects the following interval. Do not attribute the
        # baseline, two transition samples or the restore check to the block.
        measured = []
        for index in range(start + 3, start + 11):
            s = rows[index]
            require(s['preview_mode'] == mode and s['fps'] > 0 and s['app_fps'] > 0 and
                    (mode == 0 and s['preview_fps'] == s['preview_limit'] == 0 or
                     mode != 0 and s['preview_limit'] in (6, 12, 24) and 0 < s['preview_fps'] <= 25),
                    f'Unexpected live mode or stalled application at {index}')
            measured.append(dict(s, drops=s['video_drops'] - rows[index-1]['video_drops']))
        totals[MODES[mode]].extend(measured)
        blocks.append(dict(mode=MODES[mode], first_index=start+3, last_index=start+10, **summarize(measured)))
    temps = [r['battery_deci_c'] / 10 for r in rows if 'battery_deci_c' in r]
    return dict(profile=profile, seconds=duration / 1000, preview_restored=True,
                battery_range_c=[min(temps), max(temps)] if temps else None,
                plugged=sorted({r['plugged'] for r in rows if 'plugged' in r}),
                thermal_statuses=sorted({r['thermal_status'] for r in rows}),
                irregular_intervals_ms={i: b['time_ms'] - a['time_ms'] for i, (a,b) in enumerate(zip(rows, rows[1:]), 1)
                                         if not 800 <= b['time_ms'] - a['time_ms'] <= 1200},
                drops_all_intervals=rows[60]['video_drops'] - first['video_drops'],
                modes={mode: summarize(values) for mode, values in totals.items()}, blocks=blocks,
                per_mode_thermal_effect_established=False, causal_performance_comparison=False)


def verify(directory):
    target = directory / 'verification.json'
    target.unlink(missing_ok=True)
    before, after = (directory / 'profile-hashes.txt').read_text().splitlines()
    require(before and before == after, 'Game profiles changed')
    version = (directory / 'game-version.txt').read_text().strip().split()[0]
    require(version == 'versionCode=1016070', 'Unexpected game version')
    apk = (directory / 'apk.sha256').read_text().strip()
    with (ROOT / 'android/app/build/outputs/apk/debug/app-debug.apk').open('rb') as binary:
        require(hashlib.file_digest(binary, 'sha256').hexdigest() == apk, 'Runtime package changed')
    report = analyze(read_rows(directory / 'samples.jsonl'))
    report.update(success=True, apk_sha256=apk, game='com.vrchat.oculus.quest', version_code=1016070,
                  profiles_unchanged=True, source='live_game', diagnostic_video=False)
    log = directory / 'quest-fps.log'
    if log.exists():
        client = [sample for line in log.read_text().splitlines() if (sample := parse(line))]
        require(len(client) >= 60 and all(c['refresh_hz'] == report['profile']['hz'] for c in client)
                and all(a['epoch_seconds'] < b['epoch_seconds'] for a, b in zip(client, client[1:])),
                'Incomplete or inconsistent Quest client log')
        report['quest_client'] = dict(samples=len(client), median_reported_fps=median(s['fps'] for s in client),
                                      over_refresh_samples=sum(s['fps'] > s['refresh_hz'] for s in client),
                                      synchronized_per_mode=False)
    target.write_text(json.dumps(report, indent=2) + '\n')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.directory), indent=2))
