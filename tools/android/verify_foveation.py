#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify fixed foveation in the Scene source and the corresponding decoded eye frames."""
import argparse
import json
from pathlib import Path
import tempfile

import numpy as np
from PIL import Image
from preview_game_capture import decode_frame
from verify_runtime_capture import read_json, read_rows, require


def regions(path):
    with Image.open(path) as image:
        a = np.asarray(image)[:, :, 0]
    h, w = a.shape
    # A 1-pixel pattern changes on both axes in a full-rate shading block.
    # Sample aligned pairs inside each block, away from its vertical boundary.
    x = a[::4, ::4] != a[::4, 1::4]
    y = a[::4, ::4] != a[1::4, ::4]
    edges = [a[i:i+96, j:j+96] for i in (32, h-128) for j in (32, w-128)]
    return {'center_contrast': round(float(a[h//2-48:h//2+48, w//2-48:w//2+48].std()), 2),
            'corner_contrast': round(float(np.mean([edge.std() for edge in edges])), 2),
            'fine_pattern_fraction': round(float((x & y).mean()), 4)}


def verify(root):
    scene = read_json(root / 'run-summary.json')
    require(scene.get('success') and scene.get('focus_chart'), 'Expected a successful FFR_CHART capture')
    summary = read_json(root / 'compositor-summary.json')
    require(summary['encoder_completed'] and len(summary['segments']) == 1, 'Interrupted encoder')
    segment = summary['segments'][0]
    require((scene['render_width'], scene['render_height']) == (segment['eye_width'], segment['eye_height']),
            'Use matching game and stream dimensions to verify foveation')
    sources = {r['display_time_ns']: r['frame'] for r in read_rows(root / 'application-frames.jsonl')
               if r['should_render']}
    latched = {}
    for row in read_rows(root / 'compositor-frames.jsonl'):
        if row['source_display_time_ns'] in sources:
            latched.setdefault(sources[row['source_display_time_ns']], row)
    require(latched, 'No projections submitted')
    live = len({r['game_foveation'] for r in latched.values()}) > 1
    results = []
    for eye in (0, 1):
        samples = []
        for file in root.glob(f'source-*-eye-{eye}.ppm'):
            frame = int(file.name.split('-')[1])
            if frame in latched:
                samples.append((frame, file, latched[frame]))
        samples.sort()
        require(samples, f'No captured source reached eye {eye}')
        if live:
            # First and last snapshots must be full rate. All four levels must
            # reduce actual shading on this device.
            selected = [samples[0]]
            for level in range(1, 5):
                options = [s for s in samples if s[2]['game_foveation'] == level]
                require(options, f'Eye {eye} has no image at level {level}')
                selected.append(options[-1])
            selected.append(samples[-1])
            require([s[2]['game_foveation'] for s in selected] == [0, 1, 2, 3, 4, 0], 'No off/on/off cycle')
        else:
            selected = [samples[len(samples)//2]]
        for frame, file, row in selected:
            game = row['game_foveation']
            source = regions(file)
            require(source['center_contrast'] > 65, f'Eye {eye} lost central detail at frame {frame}')
            fraction = source['fine_pattern_fraction']
            require(fraction < .95 if game else fraction > .99,
                    f'Eye {eye}, frame {frame}, game level {game} unexpected pattern {fraction}')
            result = dict(eye=eye, source_frame=frame, encoded_frame=row['frame'], game=game,
                          source=source)
            # Use steady-state video after startup rate control settles.
            # Check full detail after turning game shading back off. An end-of-stream
            # black frame must never stand in for the captured application frame.
            if not game and (not live or frame == samples[-1][0]):
                with tempfile.TemporaryDirectory() as tmp:
                    path = Path(tmp) / 'decoded.ppm'
                    decode_frame(root, eye, path, row['frame'])
                    decoded = regions(path)
                require(decoded['center_contrast'] > 40, f'Eye {eye} lost central detail in video')
                ratio = decoded['corner_contrast'] / decoded['center_contrast']
                require(ratio > .8, f'Eye {eye} unexpected edge contrast {ratio}')
                result['decoded'] = decoded
            results.append(result)
    return dict(success=True, backend=segment['encoder_backend'], live=live, samples=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    print(json.dumps(verify(parser.parse_args().directory), indent=2))
