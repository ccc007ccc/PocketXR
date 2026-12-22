#!/usr/bin/env python3
"""Decode a complete game frame from its preceding keyframe, including live runs."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


DECODER_THREADS = max(1, min(8, os.cpu_count() or 1))


def capture_location(directory):
    if not any((directory / name).is_file() for name in ('eye-0.hevc', 'eye-0.h264', 'eye-0.obu', 'stereo.hevc', 'active-backend.json')):
        directory /= 'runtime'
    metadata_path = directory / 'active-backend.json'
    metadata = json.loads(metadata_path.read_text()) if metadata_path.is_file() else {}
    segment = metadata.get('capture_segment', '.')
    if segment != '.':
        if not segment.startswith('segment-') or not segment[8:].isdigit():
            raise RuntimeError('Invalid capture segment')
        directory /= segment
    return directory, metadata


def video_path(directory, base, metadata):
    suffix = {1: '.hevc', 2: '.h264', 4: '.obu'}[metadata.get('active_codec', 1)]
    return directory / (base + suffix)


def decode_frame(directory, eye, output, frame=None):
    directory, metadata = capture_location(directory)
    stereo = (directory / 'stereo.hevc').is_file()
    base = 'stereo' if stereo else f'eye-{eye}'
    video = video_path(directory, base, metadata)
    size = video.stat().st_size
    rows = []
    lines = (directory / (base + '-packets.jsonl')).read_text().splitlines()
    for number, line in enumerate(lines):
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            if number != len(lines) - 1:
                raise RuntimeError('Invalid packet inside capture journal')
            break
        offset, count = row['offset'], row['bytes']
        if offset < 0 or count < 0:
            raise RuntimeError('Invalid packet bounds')
        if offset + count > size:
            break  # A live writer has not flushed this packet yet.
        rows.append(row)
    frames = [row for row in rows if row['frame'] >= 0 and row['bytes'] > 0]
    if not frames:
        raise RuntimeError('No complete game frame is available')
    target = frames[-1] if frame is None else next((row for row in frames if row['frame'] == frame), None)
    if target is None:
        raise RuntimeError('Requested frame is not complete')
    keys = [row for row in frames if row['flags'] & 1 and row['frame'] <= target['frame']]
    if not keys:
        raise RuntimeError('No preceding keyframe is available')
    key = keys[-1]
    selected = [row for row in frames if key['frame'] <= row['frame'] <= target['frame']]
    if [row['frame'] for row in selected] != list(range(key['frame'], target['frame'] + 1)):
        raise RuntimeError('Missing frames inside selected keyframe interval')
    configuration = [row for row in rows if row['flags'] & 2 and row['offset'] <= key['offset']]
    # msm_vidc joins parameter sets to every IDR instead of emitting a
    # separate MediaCodec configuration buffer. Check the selected IDR.
    if not configuration and metadata.get('encoder_backend') == 'v4l2':
        with video.open('rb') as source:
            source.seek(key['offset'])
            headers = re.findall(rb'\x00\x00\x01(.)', source.read(key['bytes']), re.DOTALL)
        hevc = video.suffix == '.hevc'
        types = {(b[0] >> 1) & 63 if hevc else b[0] & 31 for b in headers}
        if not ({32, 33, 34} if hevc else {7, 8}).issubset(types):
            raise RuntimeError('Missing in-band V4L2 parameter sets')
    elif not configuration and video.suffix != '.obu':
        raise RuntimeError('Missing codec configuration')
    output = output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='pocketxr-preview-') as temporary:
        segment = Path(temporary) / ('segment' + video.suffix)
        with video.open('rb') as source, segment.open('wb') as destination:
            for row in configuration:
                source.seek(row['offset'])
                data = source.read(row['bytes'])
                if len(data) != row['bytes']:
                    raise RuntimeError('Capture changed while reading codec configuration')
                destination.write(data)
            begin, end = key['offset'], target['offset'] + target['bytes']
            source.seek(begin)
            data = source.read(end - begin)
            if len(data) != end - begin:
                raise RuntimeError('Capture changed while reading frame interval')
            destination.write(data)
        filters = f'select=eq(n\\,{len(selected) - 1})'
        if stereo:
            filters += f',crop=iw/2:ih:{eye}*iw/2:0'
        result = subprocess.run(['ffmpeg', '-v', 'error', '-threads', str(DECODER_THREADS), '-i', str(segment), '-vf',
                                 filters, '-frames:v', '1',
                                 '-y', str(output)], capture_output=True, text=True, timeout=60)
        if result.returncode or result.stderr.strip() or not output.is_file():
            raise RuntimeError(f'Frame decode failed: {result.stderr[-2000:]}')
    return {'diagnostic_preview_only': True, 'eye': eye, 'frame': target['frame'],
            'layout': 'side_by_side' if stereo else 'independent_eyes',
            'keyframe': key['frame'], 'decoded_interval_frames': len(selected),
            'pts_us': target['pts_us'], 'received_ns': target['received_ns'], 'image': str(output)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--eye', type=int, choices=(0, 1), default=0)
    parser.add_argument('--frame', type=int)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    directory = args.directory
    result = decode_frame(directory, args.eye, args.output, args.frame)
    args.output.with_suffix('.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()
