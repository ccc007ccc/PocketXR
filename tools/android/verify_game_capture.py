#!/usr/bin/env python3
"""Persist a bounded VRChat startup/render diagnostic; playability needs separate evidence."""
import argparse
import json
from pathlib import Path
import re
import subprocess
from preview_game_capture import DECODER_THREADS, decode_frame, capture_location


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def command(arguments, timeout=300):
    result = subprocess.run(arguments, capture_output=True, text=True, timeout=timeout)
    require(result.returncode == 0 and not result.stderr.strip(),
            f'{arguments[0]} failed: {result.stderr[-2000:]}')
    return result.stdout


def journal(path):
    lines = path.read_text().splitlines()
    rows = []
    truncated = False
    for number, line in enumerate(lines):
        try:
            rows.append(json.loads(line))
        except json.JSONDecodeError:
            require(number == len(lines) - 1, 'Invalid record inside compositor journal')
            truncated = True
    return rows, truncated


def verify(directory, seconds, minimum_frames, require_quest_microphone=False):
    summary = json.loads((directory / 'run-summary.json').read_text())
    require(summary.get('diagnostic_only') is True and summary.get('process_survived') is True
            and summary.get('observation_seconds', 0) >= seconds, 'Game did not survive the required observation')
    require((directory / 'exit-code.txt').read_text().strip() == '0', 'Phone test or cleanup failed')
    restored = []
    for enabled, prefix in ((True, ''), (summary.get('unity_adapter'), 'unity-'),
                            (summary.get('platform_adapter'), 'platform-'),
                            (summary.get('direct_audio'), 'unity-engine-')):
        if enabled:
            original = (directory / f'{prefix}original-sha256.txt').read_text().strip()
            final = (directory / f'{prefix}restored-sha256.txt').read_text().strip()
            require(re.fullmatch(r'[0-9a-f]{64}', original) and original == final, 'Native library restore mismatch')
            restored.append(prefix.rstrip('-') or 'vrapi')
    runtime = directory / 'runtime'
    profile_path = runtime / 'stream-profile.json'
    profile = json.loads(profile_path.read_text()) if profile_path.is_file() else None
    expected_size = (profile['eye_width'], profile['eye_height']) if profile else (1280, 1280)
    require(all(isinstance(value, int) and 640 <= value <= 4096 and value % 2 == 0
                for value in expected_size), 'Invalid stream profile dimensions')
    audio = None
    if summary.get('direct_audio'):
        cleanup = json.loads((directory / 'audio-cleanup.json').read_text())
        require(cleanup.get('temporary_audio_library_removed') is True and cleanup.get('system_library_sha256') ==
                (directory / 'audio-system-sha256.txt').read_text().strip(), 'Direct audio library cleanup failed')
        audio = json.loads((runtime / 'audio-live.json').read_text())
        capture = audio.get('direct_capture') or {}
        require(audio.get('speaker_source') == 'game_aaudio' and audio.get('speaker_read_frames', 0) >= 48000
                and capture.get('sample_rate') == 48000 and capture.get('channels') == 2
                and capture.get('nonzero_samples', 0) > 0 and capture.get('unsupported_frames') == 0,
                'Actual game PCM did not reach the runtime through the direct audio API')
    quest_microphone = bool(audio and audio.get('microphone_received_samples', 0) > 0
                            and audio.get('microphone_read_samples', 0) > 0
                            and audio.get('microphone_nonzero_samples', 0) > 0
                            and (audio.get('direct_capture') or {}).get('microphone_source') == 'quest_stream'
                            and (audio.get('direct_capture') or {}).get('quest_microphone_frames', 0) > 0)
    if require_quest_microphone:
        require(quest_microphone, 'Nonzero Quest microphone PCM did not reach the game audio input')
    rows, truncated = journal(runtime / 'compositor-frames.jsonl')
    require(rows and [row['frame'] for row in rows] == list(range(len(rows))),
            'Compositor journal has missing or reordered frames')
    projections = sum(row.get('layer_count', 0) > 0 and row.get('source_display_time_ns', 0) > 0 for row in rows)
    require(projections >= minimum_frames, 'Too few application layers reached the compositor')
    eyes = []
    stream_directory, metadata = capture_location(runtime)
    stereo = (stream_directory / 'stereo.hevc').is_file()
    probes = {}
    for eye in (0, 1):
        base = 'stereo' if stereo else f'eye-{eye}'
        video = stream_directory / (base + '.hevc')
        if base not in probes:
            probes[base] = json.loads(command(['ffprobe', '-v', 'error', '-threads', str(DECODER_THREADS), '-count_frames', '-select_streams', 'v:0',
                                   '-show_entries', 'stream=codec_name,width,height,nb_read_frames,color_range,color_space,color_transfer,color_primaries',
                                   '-of', 'json', str(video)],
                                  timeout=max(300, len(rows) // 20 + 1)))
        probe = probes[base]
        streams = probe.get('streams', [])
        require(len(streams) == 1, 'Missing independently encoded eye')
        stream = streams[0]
        count = int(stream['nb_read_frames'])
        encoded_size = (expected_size[0] * (2 if stereo else 1), expected_size[1])
        require(stream['codec_name'] == 'hevc' and (stream['width'], stream['height']) == encoded_size
                and count >= minimum_frames, 'Wrong or incomplete stereo stream')
        packets, _ = journal(stream_directory / (base + '-packets.jsonl'))
        frames = [packet['frame'] for packet in packets if packet['frame'] >= 0]
        require(len(frames) >= count, 'Encoded frame journal is incomplete')
        selected = frames[min(len(frames) - 1, count * 2 // 3)]
        preview = runtime / f'preview-eye-{eye}.png'
        decode_frame(runtime, eye, preview, selected)
        require(preview.is_file() and preview.stat().st_size > 1024, 'Preview was not produced')
        eyes.append({'eye': eye, 'decoded_frames': count, 'preview_frame': selected,
                     'width': expected_size[0], 'height': expected_size[1],
                     'color': {key: stream.get(key) for key in
                               ('color_range', 'color_space', 'color_transfer', 'color_primaries')},
                     'preview': str(preview.relative_to(directory))})
    log = (directory / 'android-logcat.txt').read_text()
    errors = [int(value) for value in re.findall(r'xrEndFrame_errors=(\d+)', log)]
    require(errors and max(errors) == 0, 'No successful OpenXR submission statistics or frame errors occurred')
    result = {
        'diagnostic_success': True, 'playability_verified': False,
        'offline_test': summary.get('offline_test'), 'observation_seconds': summary['observation_seconds'],
        'restored_libraries': restored, 'compositor_journal_frames': len(rows),
        'application_projection_frames': projections, 'truncated_compositor_journal_tail': truncated,
        'eyes': eyes, 'phone_account_broker_reached': 'Phone account broker reachable' in log,
        'platform_entitlement_error_observed': 'Error during Entitlement check' in log,
        'normal_runtime_shutdown_verified': False,
        'direct_game_audio_verified': audio is not None,
        'stream_profile': profile,
        'active_backend': metadata,
        'video_layout': 'side_by_side' if stereo else 'independent_eyes',
        'quest_microphone_pcm_to_game_verified': quest_microphone,
        'headset_audio_verified': False,
    }
    if audio is not None:
        result['audio'] = audio
    (directory / 'game-verification.json').write_text(json.dumps(result, indent=2) + '\n')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--minimum-seconds', type=int, default=20)
    parser.add_argument('--minimum-frames', type=int, default=120)
    parser.add_argument('--require-quest-microphone', action='store_true')
    args = parser.parse_args()
    require(args.minimum_seconds >= 1 and args.minimum_frames >= 1, 'Invalid diagnostic thresholds')
    print(json.dumps(verify(args.directory.resolve(), args.minimum_seconds, args.minimum_frames,
                            args.require_quest_microphone)))


if __name__ == '__main__':
    main()
