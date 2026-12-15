#!/usr/bin/env python3
"""Compare tagged SurfaceView screenshots with the actual ALVR peer's HEVC frames in Ubuntu."""
import argparse
import hashlib
from itertools import groupby
import json
import math
from pathlib import Path
import re
import subprocess
import tempfile
from threading import Timer

import numpy as np
from PIL import Image

from preview_game_capture import DECODER_THREADS
from verify_runtime_capture import read_json, read_rows, require, verify

ROOT = Path(__file__).resolve().parents[2]
WIDTH, HEIGHT = 508, 544
MIN_PSNR = 30
SHOTS_PER_MODE = 12


def check_run(directory):
    log = (directory / 'checks.txt').read_text().splitlines()
    require('INSTRUMENTATION_CODE: -1' in log and
            'INSTRUMENTATION_RESULT: stream=PocketXR offscreen checks passed' in log,
            'Scene instrumentation did not pass')
    before, after = (directory / 'profile-hashes.txt').read_text().splitlines()
    require(before and before == after, 'Saved profiles changed')
    expected = {f'android/{module}/build/outputs/apk/{variant}/{module}-debug{suffix}.apk'
                for module in ('app', 'scene') for variant, suffix in (('debug', ''), ('androidTest/debug', '-androidTest'))}
    expected.add('.cache/build/alvr-rust/aarch64-linux-android/release/wire_peer')
    hashes = {}
    for line in (directory / 'apks.sha256').read_text().splitlines():
        digest, name = line.split(maxsplit=1)
        require(name in expected, 'Unexpected or repeated test binary')
        expected.remove(name)
        with (ROOT / name).open('rb') as source:
            require(hashlib.file_digest(source, 'sha256').hexdigest() == digest, f'Test build changed: {name}')
        hashes[name] = digest
    require(not expected, 'Incomplete test binary manifest')
    return hashes


def match_packets(rows, encoded, received):
    # No B frames. Each packet is one access unit except for the initial VPS/SPS/PPS.
    # The sender may suppress inter pictures after a queue overflow. Never match by
    # visual similarity or assume equal frame numbers after a gap.
    offset = position = 0
    sent, dropped, recovery = [], [], []
    need_idr = True
    for index, row in enumerate(rows):
        frame = row['frame']
        size = row['bytes']
        require(frame == index - 1 and bool(row['flags'] & 2) == (index == 0) and
                row['offset'] == offset and size > 0 and offset + size <= len(encoded),
                f'Invalid encoder packet {index}')
        packet = encoded[offset:offset + size]
        offset += size
        if not received.startswith(packet, position):
            require(index > 0, 'Missing or altered HEVC configuration')
            dropped.append(frame)
            need_idr = True
            continue
        position += size
        if index == 0:
            continue
        if need_idr:
            types = [(m[1][0] >> 1) & 63 for m in re.finditer(b'\x00\x00\x01(.)', packet, re.S)]
            require(row['flags'] & 1 and any(t in (19, 20) for t in types),
                    f'Video resumed without HEVC IDR at frame {frame}')
            if dropped:
                recovery.append(frame)
            need_idr = False
        sent.append(row)
    require(sent and not need_idr and offset == len(encoded) and position == len(received),
            'Unmatched, reordered, corrupted or truncated HEVC stream')
    return sent, dropped, recovery


def read_tag(eye_image, eye):
    # Sample only cell centres, away from YUV subsampling and scaled edges.
    x = ((np.arange(16) + 1.5) * WIDTH / 40).astype(int)
    rgb = eye_image[int(1.5 * HEIGHT / 40), x]
    white = (rgb > 200).all(axis=1)
    require((white | (rgb < 55).all(axis=1)).all(), 'Unreadable frame tag or flipped image')
    tag = sum(1 << i for i, value in enumerate(white) if value)
    require((tag & 7) == (1 | (eye << 2)) and tag.bit_count() % 2 == 0, 'Wrong eye or damaged frame tag')
    return (tag >> 3) & 4095


def index_shots(directory):
    shots = read_json(directory / 'shots.json')
    require([(s['mode'], s['index']) for s in shots] ==
            [(mode, i) for mode in (1, 2) for i in range(SHOTS_PER_MODE)], 'Incomplete preview sequence')
    indexed = {}
    last_frame = last_time = -1
    for shot in shots:
        mode = shot['mode']
        name = f"preview-{mode}-{shot['index']}.png"
        with Image.open(directory / name) as image:
            require(image.size == (WIDTH * mode, HEIGHT), f'Wrong dimensions: {name}')
            rgb = np.asarray(image.convert('RGB'))
        frame = read_tag(rgb[:, -WIDTH:], 1)
        if mode == 2:
            require(read_tag(rgb[:, :WIDTH], 0) == frame, f'Stereo views out of sync: {name}')
        require(frame > last_frame and last_time < shot['start_ns'] <= shot['end_ns'],
                f'Frozen or reordered phone preview: {name}')
        indexed[frame] = dict(shot, file=name)
        last_frame, last_time = frame, shot['end_ns']
    return indexed


def compare_shot(directory, shot, decoded):
    with Image.open(directory / shot['file']) as image:
        phone = np.asarray(image.convert('RGB'))
    scores = {}
    for eye in range(2 - shot['mode'], 2):
        offset = eye * WIDTH if shot['mode'] == 2 else 0
        difference = phone[:, offset:offset + WIDTH].astype(np.float32) - decoded[:, eye*WIDTH:(eye+1)*WIDTH]
        mse = float(np.mean(difference ** 2))
        psnr = 10 * math.log10(255 ** 2 / max(mse, 1e-12))
        require(psnr >= MIN_PSNR, f"{shot['file']}, eye {eye}: RGB PSNR {psnr:.2f} dB")
        scores['right' if eye else 'left'] = round(psnr, 3)
    return scores


def decode_and_compare(directory, sent, compositions, applications):
    references = {r['display_time_ns']: r['frame'] for r in applications if r['should_render']}
    shots = index_shots(directory)
    checks, tagged = [], 0
    # Read exactly one downscaled stereo image at a time. No raw-video file, no
    # per-screenshot seek or frame interpolation. Decode the received bytes only.
    video = directory / 'received/stereo.hevc'
    args = ['ffmpeg', '-nostdin', '-v', 'error', '-xerror', '-threads', str(DECODER_THREADS), '-i', str(video),
            '-vf', f'scale={WIDTH*2}:{HEIGHT}:flags=bilinear', '-fps_mode', 'passthrough',
            '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-']
    raw = np.empty((HEIGHT, 2 * WIDTH, 3), np.uint8)
    with tempfile.TemporaryFile() as errors, subprocess.Popen(args, stdout=subprocess.PIPE, stderr=errors) as proc:
        timer = Timer(180, proc.kill)
        timer.start()
        try:
            for n, packet in enumerate(sent):
                require(proc.stdout.readinto(raw) == raw.nbytes, f'Missing decoded frame {n}')
                row = compositions[packet['frame']]
                if not row['source_display_time_ns']:
                    require(row['layer_count'] == 0 and int(raw.max()) < 30, 'Expected a clear frame')
                    continue
                frame = references[row['source_display_time_ns']]
                require(read_tag(raw[:, :WIDTH], 0) == frame == read_tag(raw[:, WIDTH:], 1),
                        f'Received frame {n} differs from submitted application frame {frame}')
                tagged += 1
                shot = shots.get(frame)
                if not shot or row['preview_mode'] != shot['mode']:
                    continue
                time_ns = packet['pts_us'] * 1000
                if time_ns > shot['end_ns'] or time_ns < shot['start_ns'] - 250_000_000:
                    continue
                checks.append({'file': shot['file'], 'application_frame': frame, 'encoded_frame': packet['frame'],
                               'received_frame': n, 'rgb_psnr_db': compare_shot(directory, shot, raw)})
                del shots[frame]
            require(not proc.stdout.read(1), 'Unexpected extra decoded images')
            status = proc.wait()
            errors.seek(0)
            error = errors.read(2000).decode(errors='replace')
            require(status == 0 and not error, f'Decoder failed: {error}')
        finally:
            timer.cancel()
            if proc.poll() is None:
                proc.kill()
    require(not shots, f'No corresponding preview frame at receiver: {list(shots)}')
    return tagged, checks


def check_telemetry(samples, compositions):
    targets = [value for value, _ in groupby(s['encoder_target'] for s in samples if s['encoder_target'])]
    require(targets == [20, 40, 20, 30] and all(s['rejected_target'] == 0 for s in samples),
            'Encoder did not follow the live target changes')
    modes = [value for value, _ in groupby(s['mode'] for s in samples)]
    require(modes == [1, 2, 0] and samples[-1]['preview_mode'] == samples[-1]['preview_fps'] == 0,
            'Preview mode sequence or shutdown failed')
    require(all(s['requested'] == (30, 40, 20)[s['mode']] for s in samples) and
            all(any(s['mode'] == mode and s['encoder_target'] == s['requested'] for s in samples)
                for mode in modes), 'Requested and applied bitrate disagree')
    require([value for value, _ in groupby(r['preview_mode'] for r in compositions if r['preview_mode'])] == [1, 2],
            'Compositor did not switch modes')
    rates = {}
    for mode in (1, 2):
        active = [s for s in samples if s['preview_mode'] == mode]
        require(active and all(s['preview_limit'] in (6, 12, 24) and 0 < s['preview_fps'] <= 25 for s in active),
                f'Invalid display statistics for mode {mode}')
        rates[str(mode)] = [s['preview_fps'] for s in active]
    return targets, rates


def preview_timing(samples, compositions, packets):
    # Both timestamps are taken on the same phone's monotonic clock. This is the
    # first preview copy submitted to the encoder after settings were read, not
    # the time from the user pressing Save or an optical display measurement.
    timing = {}
    for mode in (1, 2):
        start = next(s['time_ns'] for s in samples if s['mode'] == mode)
        frames = [r for r in compositions if r['preview_mode'] == mode]
        pts = [packets[r['frame'] + 1]['pts_us'] * 1000 for r in frames]
        delay = (pts[0] - start) / 1e6
        require(delay >= 0 and all(a < b for a, b in zip(pts, pts[1:])), 'Invalid preview timestamps')
        require(len(pts) <= 2 + (pts[-1] - pts[0]) * 24 / 1e9, 'Preview rate exceeded the limit')
        timing[str(mode)] = {'first_copy_ms': round(delay, 2), 'submitted': len(frames)}
    return timing


def verify_loopback(directory, api, lossless=False):
    summary = directory / 'verification.json'
    summary.unlink(missing_ok=True)
    binaries = check_run(directory)
    scene = directory / 'scene'
    transport = read_json(scene / 'transport-summary.json')
    peer = read_json(directory / 'received/peer.json')
    require(transport['headset_address'] == '127.0.0.1' and transport['protocol'] == 20 and
            transport['tracking_packets'] > 0 and transport['feedback_packets'] > 0 and
            transport['connection_generations'] == 1 and not transport['last_error'], 'Expected one local ALVR peer')
    packets = read_rows(scene / 'stereo-packets.jsonl')
    sent, dropped, recovery = match_packets(packets, (scene / 'stereo.hevc').read_bytes(),
                                           (directory / 'received/stereo.hevc').read_bytes())
    require(peer['frames'] == transport['video_frames_sent'] == len(sent) and
            peer['keyframes'] == sum(bool(p['flags'] & 1) for p in sent) and
            transport['queue_drops'] == len(dropped), 'Peer, transport and encoder counters disagree')
    require(not lossless or not dropped, f'Frame drops: {dropped}')
    compositions = read_rows(scene / 'compositor-frames.jsonl')
    samples = read_json(directory / 'samples.json')
    targets, rates = check_telemetry(samples, compositions)
    timing = preview_timing(samples, compositions, packets)
    result = verify(scene, minimum_psnr=MIN_PSNR, minimum_samples=3, minimum_seconds=10)
    require(result['mode'] == 'remote' and result['api'] == api and result['array_swapchain'] == (api == 'openxr'),
            'Incorrect scene mode or API for loopback')
    tagged, checks = decode_and_compare(directory, sent, compositions, read_rows(scene / 'application-frames.jsonl'))
    scores = [score for item in checks for score in item['rgb_psnr_db'].values()]
    report = dict(success=True, api=api, backend='alvr', physical_headset=False, profiles_unchanged=True,
                  encoded_frames=len(compositions), received_frames=len(sent), decoded_frames=len(sent),
                  tagged_stereo_frames=tagged, dropped_frames=dropped, recovery_idrs=recovery,
                  byte_identical=not dropped, encoder_targets_mbps=targets, preview_fps=rates, preview_timing=timing,
                  screenshots=len(checks), eye_comparisons=len(scores), min_rgb_psnr_db=min(scores),
                  minimum_required_db=MIN_PSNR, sha256=binaries, checks=checks)
    if 'projections' in result:
        require(all(s['fresh_fps'] >= 0 and s['reuse_fps'] >= 0 for s in samples) and
                any(s['fresh_fps'] > 0 for s in samples), 'Missing live projection counters')
        report.update(projections=result['projections'], encoder_timing=result['encoder_timing'],
                      rendered=result['rendered_frames'],
                      fresh_fps=[s['fresh_fps'] for s in samples],
                      reuse_fps=[s['reuse_fps'] for s in samples])
    summary.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({k: v for k, v in report.items() if k not in ('checks', 'sha256')}), flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--api', choices=['openxr', 'vrapi', 'both'], default='both')
    parser.add_argument('--require-no-drops', action='store_true')
    options = parser.parse_args()
    for name in ('openxr', 'vrapi') if options.api == 'both' else (options.api,):
        folder = 'preview-loopback' if name == 'openxr' else 'preview-loopback-vrapi'
        verify_loopback(ROOT / 'artifacts' / folder, name, options.require_no_drops)
