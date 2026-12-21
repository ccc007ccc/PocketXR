#!/usr/bin/env python3
"""Verify the Android offscreen results, signed APKs and both stereo captures in Ubuntu."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
from zipfile import ZipFile

from verify_runtime_capture import read_json, require, verify

ROOT = Path(__file__).resolve().parents[2]
UI = ROOT / "artifacts/control-ui"
SCENE = ROOT / "artifacts/control-scene-ui"


def build_id(library):
    tool = Path(os.environ['NDK_LLVM_HOME']) / 'bin/llvm-readelf'
    notes = subprocess.check_output([tool, '-n', library], text=True, timeout=20)
    return re.search(r'Build ID: ([0-9a-f]+)', notes)[1]


def packages():
    records = dict()
    for line in (UI / 'apks.sha256').read_text().splitlines():
        digest, name = line.split(maxsplit=1)
        records[name] = digest
    ids = {}
    for module, directory, library in (('app', 'runtime-android', 'libpocketxr_openxr.so'),
                                       ('scene', 'compat-android', 'libvrapi.so')):
        base = f'android/{module}/build/outputs/apk'
        main = f'{base}/debug/{module}-debug.apk'
        for name in [main, f'{base}/androidTest/debug/{module}-debug-androidTest.apk']:
            with (ROOT / name).open('rb') as apk:
                require(hashlib.file_digest(apk, 'sha256').hexdigest() == records[name],
                        f'{name} differs from the tested APK')
            subprocess.run(['apksigner', 'verify', ROOT / name], check=True, timeout=30)
        with ZipFile(ROOT / main) as archive, tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / library
            path.write_bytes(archive.read('lib/arm64-v8a/' + library))
            ids[library] = build_id(path)
            require(ids[library] == build_id(ROOT / '.cache/build' / directory / library),
                    f'{library} differs from the native build')
    return {'sha256': records, 'native_build_ids': ids}


def codec_checks():
    panel = (UI / 'phone-panel.txt').read_text().splitlines()
    require([line[:6] for line in panel[:-1]] == ['mode=1','mode=2','mode=1'] and
            all('pixel_copy=ok' in line for line in panel[:-1]) and panel[-1] == 'detached',
            'Phone window lifecycle check failed')
    result = {'phone_panel': panel}
    for name in ('preview', 'bitrate'):
        data = [json.loads(line) for line in (UI / f'{name}.jsonl').read_text().splitlines()]
        require([item['layout'] for item in data] == ['independent_eyes', 'side_by_side'], name)
        for i, row in enumerate(data):
            if name == 'bitrate':
                require(row['frames_per_stream'] == 360 and row['target_mbps'] == [12, 40, 12] and
                        len(row['measured_mbps']) == 2 - i and
                        all(up > 1.4 * max(start, end) and min(start, end) > 0
                            for start, up, end in row['measured_mbps']), 'Live bitrate check failed')
            else:
                n = row['frames_per_stream']
                require(row['complete'] and row['wrong_images'] == 0 and n == 648 and
                        row['output'] == [n, 0 if i else n] and row['unmatched'] == [0, 0] and
                        [m['mode'] for m in row['modes']] == [0, 1, 2], 'Preview encoder output failed')
                for mode in row['modes']:
                    require(mode['encoded'] == [216, 0 if i else 216] and mode['samples'] > 0 and
                            (mode['verified_images'] >= 30 if mode['mode'] else mode['submitted'] == 0),
                            'Preview image or mode counts failed')
        result[name] = data
    return result


def main():
    summary = SCENE / 'verification.json'
    summary.unlink(missing_ok=True)
    for folder in (UI, SCENE):
        log = (folder / 'checks.txt').read_text().splitlines()
        require('INSTRUMENTATION_CODE: -1' in log and
                'INSTRUMENTATION_RESULT: stream=PocketXR offscreen checks passed' in log,
                f'Instrumentation failed in {folder}')
    before, after = (UI / 'profile-hashes.txt').read_text().splitlines()
    require(before == after and before, 'Saved profiles changed during the test')
    quiet = SCENE / 'no-capture'
    run = read_json(quiet / 'run-summary.json')
    require(run['success'] and run['runtime_destroyed'] and run['session_stopped'] and
            run['mode'] == 'offline_test' and run['rendered'] > 0 and
            not any(p.suffix in {'.jsonl', '.hevc', '.h264', '.obu', '.ppm'} for p in quiet.rglob('*')),
            'Unexpected output from the default scene')
    result = {'packages': packages(), 'profiles_unchanged': True,
              'default_capture_disabled': True, 'codec_checks': codec_checks(), 'scenes': {}}
    for api in ('openxr', 'vrapi'):
        folder = SCENE / api
        verified = verify(folder, minimum_psnr=30, minimum_samples=3, minimum_seconds=6)
        require(verified['api'] == api and verified['mode'] == 'offline_test' and
                verified['array_swapchain'] == (api == 'openxr'), f'Wrong scene for {api}')
        eyes = verified['eyes']
        checks = [check['rgb_psnr_db'] for eye in eyes for check in eye['content_checks']]
        result['scenes'][api] = {
            'rendered': verified['rendered_frames'],
            'unique_latched': verified['unique_latched_application_frames'],
            'decoded_per_eye': [eye['decoded_frames'] for eye in eyes],
            'samples_per_eye': [len(eye['content_checks']) for eye in eyes],
            'min_rgb_psnr_db': min((v for v in checks if v != 'infinite'), default='infinite')
        }
    result['success'] = True
    summary.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result['scenes'], indent=2))


if __name__ == '__main__':
    main()
