#!/usr/bin/env python3
"""Verify an OpenXR scene's lifecycle, stereo streams and actual image content in Ubuntu."""
import argparse
import ipaddress
import json
import math
from pathlib import Path
import re
import subprocess
import tempfile
from preview_game_capture import DECODER_THREADS, decode_frame, capture_location, video_path


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def read_json(path):
    return json.loads(path.read_text())


def read_rows(path):
    return [json.loads(line) for line in path.read_text().splitlines() if line.strip()]


def command(arguments, timeout=180):
    result = subprocess.run(arguments, capture_output=True, text=True, timeout=timeout)
    require(result.returncode == 0, f'{arguments[0]} failed: {result.stderr[-3000:]}')
    return result


def frame_counts(summary):
    total = summary['compositor_frames']
    projected = summary['projection_frames']
    fresh = summary['fresh_frames']
    tail = summary['trailing_repeats']
    require(not summary['source_regressed'] and 0 < fresh <= projected <= total and
            0 <= tail <= projected - fresh, 'Invalid projection timestamps or frame counts')
    return {'fresh': fresh, 'reused': projected - fresh, 'trailing_repeats': tail,
            'other_repeats': projected - fresh - tail, 'no_projection': total - projected}


def check_projections(compositions, summary):
    sources = [c['source_display_time_ns'] for c in compositions if c['source_display_time_ns']]
    require(len(compositions) == summary['compositor_frames'] and
            len(sources) == summary['projection_frames'] and sources and
            all(a <= b for a, b in zip(sources, sources[1:])), 'Missing or reordered projections')
    counts = frame_counts(summary)
    tail = len(sources) - 1 - sources.index(sources[-1])
    require(len(set(sources)) == counts['fresh'] and tail == counts['trailing_repeats'],
            'Projection counters differ from captured timestamps')
    return counts


def encoder_timing(packets, frames, hz):
    images = [row for row in packets if row['frame'] >= 0]
    require(hz > 0 and len(images) == frames and frames > hz and
            all(row['frame'] == i for i, row in enumerate(images)), 'Invalid encoder sequence')
    pts = [r['pts_us'] * 1000 for r in images]
    output = [r['received_ns'] for r in images]
    latency = [end - start for start, end in zip(pts, output)]
    require(min(latency) >= 0 and all(a < b for a, b in zip(pts, pts[1:])) and
            all(a <= b for a, b in zip(output, output[1:])), 'Invalid encode timestamps')
    # Burst size counts actual output timestamps in the first display period.
    # It makes no assumption about how the transport queue handled them.
    first = sum((t - output[0]) * hz < 1_000_000_000 for t in output)
    steady = sorted(latency[hz:])
    return {'first_output_ms': round(latency[0] / 1e6, 3),
            'first_period_outputs': first,
            'steady_p95_ms': round(steady[math.ceil(len(steady) * 0.95) - 1] / 1e6, 3)}


def verify(directory, minimum_psnr, minimum_samples, minimum_seconds=0, require_remote=False,
           require_interaction=False, video_only=False):
    require(not (video_only and require_interaction), 'Video-only checks cannot verify interaction')
    scene = read_json(directory / 'run-summary.json')
    compositor = read_json(directory / 'compositor-summary.json')
    require(scene.get('success') is True, 'OpenXR scene did not complete')
    api = scene.get('api', 'openxr')
    require(api in ('openxr', 'vrapi'), 'Unknown scene API')
    if require_remote or require_interaction:
        require(scene.get('mode') == 'remote', 'This gate requires a remote headset')
        profile_path = directory / 'stream-profile.json'
        address = read_json(profile_path).get('headset_address') if profile_path.is_file() else None
        require(not address or not ipaddress.ip_address(address).is_loopback,
                'A local loopback peer cannot verify a remote headset')
    if 'requested_seconds' in scene or minimum_seconds:
        requested = scene.get('requested_seconds', 0)
        elapsed = scene.get('elapsed_seconds', 0)
        require(math.isfinite(elapsed) and elapsed >= requested >= max(1, minimum_seconds),
                'Scene did not run for the required duration')
        require(scene.get('session_stopped') is True and scene.get('runtime_destroyed') is True,
                'Scene did not finish its session and runtime lifecycle')
    require(scene.get('rendered', 0) > 0 and scene.get('valid_pose_frames', 0) > 0,
            'Scene has no actual rendered frames or valid poses')
    require(compositor.get('encoder_completed') is True and compositor.get('projection_frames', 0) > 0,
            'Compositor or stereo encoder did not complete')
    applications = read_rows(directory / 'application-frames.jsonl')
    compositions = read_rows(directory / 'compositor-frames.jsonl')
    require([row['frame'] for row in applications] == list(range(scene['frames'])),
            'Application frame journal is incomplete or reordered')
    require(sum(bool(row['should_render']) for row in applications) == scene['rendered'],
            'Rendered frame count does not match the application journal')
    if 'valid_controller_frames' in scene:
        controllers = [0, 0]
        for row in applications:
            require(len(row.get('controls', [])) == 2, 'Application did not query both controllers')
            for hand, control in enumerate(row['controls']):
                controllers[hand] += bool(control['pose_valid'])
                require(math.isfinite(control['trigger']) and 0 <= control['trigger'] <= 1,
                        'Invalid controller trigger value')
                require(len(control['stick']) == 2 and all(math.isfinite(v) and -1 <= v <= 1 for v in control['stick']),
                        'Invalid controller stick value')
                pose = control['pose']
                require(len(pose) == 7 and all(math.isfinite(v) for v in pose), 'Invalid controller pose')
                if control['pose_valid']:
                    require(abs(sum(v * v for v in pose[3:]) - 1) < 0.01, 'Controller orientation is not normalized')
        require(controllers == scene['valid_controller_frames'], 'Controller counts do not match')
        if not video_only:
            require(min(controllers) > 0, 'Both controller poses were not verified')
        require(sum(row['input_changes'] for row in applications) == scene['input_changes']
                and sum(row['haptic_requests'] for row in applications) == scene['haptic_requests'],
                'Input or haptic statistics do not match the application journal')
        flags = 'view_state_flags' if api == 'openxr' else 'tracking_status'
        require(sum((row[flags] & 3) == 3 for row in applications) == scene['valid_pose_frames'],
                'Valid pose statistics do not match the application journal')
    if require_interaction:
        require(scene.get('input_changes', 0) > 0 and scene.get('haptic_requests', 0) > 0,
                'No real controller interaction or haptic request was recorded')
    if require_remote or require_interaction:
        transport = read_json(directory / 'transport-summary.json')
        backend = capture_location(directory)[1].get('backend', 'wivrn')
        stats = transport.get('wivrn' if backend in ("pocketxr", "wivrn") else 'alvr_family', transport)
        required = ['tracking_packets', 'video_frames_sent', 'feedback_packets']
        if require_interaction or (backend in ("pocketxr", "wivrn") and not video_only):
            required.append('input_values')
        require(all(stats.get(key, 0) > 0 for key in required),
                'Missing transport evidence: ' + ', '.join(k for k in required if not stats.get(k)))
        address = stats.get('headset_address')
        require(not address or not ipaddress.ip_address(address).is_loopback,
                'A local loopback peer cannot verify a remote headset')
    require([row['frame'] for row in compositions] == list(range(compositor['compositor_frames'])),
            'Compositor frame journal is incomplete or reordered')
    times = [row['display_time_ns'] for row in applications]
    require(all(t > 0 for t in times) and all(a < b for a, b in zip(times, times[1:])),
            'Application display times are invalid or do not increase')
    source_frames = {row['display_time_ns']: row['frame'] for row in applications if row['should_render']}
    latched = {}
    for row in compositions:
        timestamp = row['source_display_time_ns']
        if timestamp:
            require(timestamp in source_frames, 'Compositor submitted an unknown application frame')
            latched.setdefault(source_frames[timestamp], row['frame'])
    require(len(latched) > 0, 'No application image reached the compositor')
    counts = check_projections(compositions, compositor) if 'fresh_frames' in compositor else None
    stream_directory, metadata = capture_location(directory)
    stereo = (stream_directory / 'stereo.hevc').is_file()
    segments = compositor.get('segments')
    if segments is not None:
        require(len(segments) == 1, 'Scene image comparison expects one uninterrupted capture segment')
        statistics_list = segments[0]['streams']
    else:
        statistics_list = compositor.get('eyes', [])
    require(len(statistics_list) == (1 if stereo else 2), 'Wrong number of encoded stereo streams')
    expected_size = (metadata.get('eye_width', 1280), metadata.get('eye_height', 1280))
    # Both scene entry points request GL_RGBA8. With the current compositor the
    # linear readback must be converted to sRGB before comparing it with SDR video.
    # Captures predating active-backend.json used a direct comparison.
    transform = ''
    if metadata:
        transfer = 'if(lte(val/255,0.0031308),12.92*val,255*(1.055*pow(val/255,1/2.4)-0.055))'
        transform = "lutrgb=" + ':'.join(f"{c}='{transfer}'" for c in 'rgb') + ','
    eyes = []
    timing = []
    with tempfile.TemporaryDirectory(prefix='pocketxr-decode-') as temporary:
        temporary = Path(temporary)
        for eye in (0, 1):
            statistics = statistics_list[0 if stereo else eye]
            count = compositor['compositor_frames']
            require(statistics['submitted'] == count == statistics['output'] and statistics['eos']
                    and statistics['unmatched_pts'] == 0, f'Eye {eye}: incomplete encoded stream')
            base = 'stereo' if stereo else f'eye-{eye}'
            video = video_path(stream_directory, base, metadata)
            decode_timeout = max(180, math.ceil(count / 20))
            probe = command(['ffprobe', '-v', 'error', '-threads', str(DECODER_THREADS), '-count_frames', '-select_streams', 'v:0',
                             '-show_entries', 'stream=codec_name,width,height,nb_read_frames',
                             '-of', 'json', str(video)], timeout=decode_timeout)
            require(not probe.stderr.strip(), f'Eye {eye}: decoder reported an error')
            streams = json.loads(probe.stdout)['streams']
            require(len(streams) == 1 and int(streams[0]['nb_read_frames']) == count,
                    f'Eye {eye}: decoded frame count does not match submissions')
            expected_codec = {'.hevc': 'hevc', '.h264': 'h264', '.obu': 'av1'}[video.suffix]
            require(streams[0]['codec_name'] == expected_codec, f'Eye {eye}: wrong video codec')
            require((streams[0]['width'], streams[0]['height']) == (expected_size[0] * (2 if stereo else 1), expected_size[1]),
                    f'Eye {eye}: unexpected image dimensions')
            packets = read_rows(stream_directory / (base + '-packets.jsonl'))
            if counts and (not stereo or eye == 0) and count > metadata['refresh_hz']:
                timing.append(encoder_timing(packets, count, metadata['refresh_hz']))
            require([row['frame'] for row in packets if row['frame'] >= 0] == list(range(count)),
                    f'Eye {eye}: encoded frame identifiers are missing or reordered')
            samples = []
            unlatched = []
            for source in sorted(directory.glob(f'source-*-eye-{eye}.ppm')):
                match = re.fullmatch(r'source-(\d+)-eye-[01]\.ppm', source.name)
                require(match is not None, 'Invalid source image name')
                frame = int(match[1])
                if frame in latched:
                    samples.append((frame, latched[frame], source))
                else:
                    unlatched.append(frame)
            samples.sort()
            require(len(samples) >= minimum_samples, f'Eye {eye}: too few source images reached the compositor')
            checks = []
            for number, (frame, index, reference) in enumerate(samples, 1):
                image = temporary / f'eye-{eye}-{number:03d}.ppm'
                decode_frame(directory, eye, image, index)
                comparison = command(['ffmpeg', '-v', 'info', '-i', str(image), '-i', str(reference),
                                      '-filter_complex', '[0:v]format=gbrp[a];[1:v]scale='
                                      f'{expected_size[0]}:{expected_size[1]}:flags=bilinear,{transform}format=gbrp[b];[a][b]psnr',
                                      '-frames:v', '1', '-f', 'null', '-'])
                match = re.search(r'PSNR .* average:([0-9.]+|inf)', comparison.stderr)
                require(match is not None, f'Eye {eye}: PSNR comparison produced no measurement')
                psnr = float(match[1])
                require(psnr >= minimum_psnr, f'Eye {eye}, source {frame}: image differs from application '
                        f'({psnr:.2f} dB, required {minimum_psnr:.2f} dB)')
                checks.append({'application_frame': frame, 'encoded_frame': index,
                               'rgb_psnr_db': round(psnr, 3) if math.isfinite(psnr) else 'infinite'})
                if number == 1:
                    command(['ffmpeg', '-v', 'error', '-i', str(image), '-frames:v', '1', '-y',
                             str(directory / f'verified-eye-{eye}.png')])
            span = (applications[samples[-1][0]]['display_time_ns'] - applications[samples[0][0]]['display_time_ns']) / 1e9
            if minimum_seconds > 6:
                require(span >= minimum_seconds * 0.75, f'Eye {eye}: image samples do not cover the long run')
            eyes.append({'eye': eye, 'decoded_frames': count, 'content_checks': checks, 'sample_span_seconds': span,
                         'unlatched_source_samples': unlatched})
    result = {'success': True, 'api': api, 'mode': scene['mode'], 'array_swapchain': scene['array_swapchain'],
              'video_only': video_only,
              'application_frames': scene['frames'], 'rendered_frames': scene['rendered'],
              'unique_latched_application_frames': len(latched),
              'reference_transfer': 'linear_to_srgb' if transform else 'legacy_direct',
              'minimum_rgb_psnr_db': minimum_psnr, 'minimum_samples_per_eye': minimum_samples, 'eyes': eyes}
    if counts:
        result.update(projections=counts, encoder_timing=timing)
    if 'requested_seconds' in scene:
        result.update({key: scene[key] for key in ('requested_seconds', 'elapsed_seconds', 'valid_controller_frames',
                                                 'input_changes', 'haptic_requests')})
    if scene.get('reentry_success') is not None:
        require(scene['reentry_success'] is True, 'Scene did not successfully reenter the runtime')
        result['reentry'] = verify(directory / 'reentry', minimum_psnr, minimum_samples, minimum_seconds,
                                   require_remote, require_interaction, video_only)
    (directory / 'runtime-verification.json').write_text(json.dumps(result, indent=2) + '\n')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--minimum-psnr', type=float, default=30)
    parser.add_argument('--minimum-samples', type=int, default=3)
    parser.add_argument('--minimum-seconds', type=int, default=0)
    parser.add_argument('--require-remote', action='store_true')
    parser.add_argument('--require-interaction', action='store_true')
    parser.add_argument('--video-only', action='store_true', help='Allow inactive controllers. Keep all image, pose and codec checks.')
    arguments = parser.parse_args()
    require(math.isfinite(arguments.minimum_psnr) and arguments.minimum_psnr > 0
            and arguments.minimum_samples >= 1 and arguments.minimum_seconds >= 0, 'Invalid verification thresholds')
    result = verify(arguments.directory.resolve(), arguments.minimum_psnr, arguments.minimum_samples,
                    arguments.minimum_seconds, arguments.require_remote, arguments.require_interaction, arguments.video_only)
    print(json.dumps(result))


if __name__ == '__main__':
    main()
