#!/usr/bin/env python3
"""Decode captured Android encoder output in Ubuntu and check stereo/frame content."""
import argparse
import json
from pathlib import Path
import subprocess


def checked(command):
    result = subprocess.run(command, capture_output=True, timeout=120)
    if result.returncode or result.stderr.strip():
        raise RuntimeError(f"{command[0]} failed: {result.stderr.decode(errors='replace')[:3000]}")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    if int((args.directory / 'exit-code.txt').read_text()) != 0:
        parser.error('encoder did not exit successfully')
    rows = [json.loads(line) for line in (args.directory / 'output.jsonl').read_text().splitlines()]
    verified = []
    for row in rows:
        eye, width, height = row['eye'], row['width'], row['height']
        if eye not in (0, 1) or not (128 <= width <= 4096 and 128 <= height <= 4096):
            parser.error('invalid capture dimensions or eye')
        if row['submitted'] != row['output'] or not row['eos'] or row['unmatched_pts']:
            parser.error('incomplete encoder output')
        suffix = '.hevc' if row['mime'] == 'video/hevc' else '.h264'
        video = args.directory / f'eye-{eye}{suffix}'
        info = json.loads(checked(['ffprobe', '-v', 'error', '-count_frames', '-select_streams', 'v:0',
            '-show_entries', 'stream=codec_name,width,height,nb_read_frames', '-of', 'json', str(video)]))
        stream = info['streams'][0]
        assert stream['width'] == width and stream['height'] == height
        assert int(stream['nb_read_frames']) == row['submitted']
        packets = [json.loads(line) for line in (args.directory / f'eye-{eye}-packets.jsonl').read_text().splitlines()]
        frames = [packet['frame'] for packet in packets if packet['frame'] >= 0]
        assert frames == list(range(row['submitted'])), 'capture is reordered or missing frames'
        samples = sorted({0, min(10, row['submitted'] - 1), min(50, row['submitted'] - 1),
                          row['submitted'] // 2, row['submitted'] - 1})
        selection = '+'.join(f'eq(n\\,{frame})' for frame in samples)
        rgb = checked(['ffmpeg', '-v', 'error', '-i', str(video), '-vf', f'select={selection}',
                       '-fps_mode', 'passthrough', '-pix_fmt', 'rgb24', '-f', 'rawvideo', 'pipe:1'])
        stride = width * height * 3
        assert len(rgb) == stride * len(samples), 'wrong number of decoded sample frames'
        for position, frame in enumerate(samples):
            background = rgb[position * stride:position * stride + 3]
            if eye == 0: assert background[0] - background[2] > 15, 'left eye background incorrect'
            else: assert background[2] - background[0] > 15, 'right eye background incorrect'
            cell = max(1, width // 8)
            x = (frame * 17) % (width - cell + 1) + cell // 2
            offset = position * stride + (height // 2 * width + x) * 3
            marker = rgb[offset:offset + 3]
            expected = (204, round((frame % 72) / 72 * 255), 76)
            assert all(abs(actual - want) <= 24 for actual, want in zip(marker, expected)), (eye, frame, list(marker), expected)
        verified.append({'eye': eye, 'decoded_frames': int(stream['nb_read_frames']),
                         'codec': stream['codec_name'], 'content_samples': samples})
    (args.directory / 'decode-verification.json').write_text(json.dumps(verified, indent=2) + '\n')
    print(json.dumps(verified))


if __name__ == '__main__':
    main()
