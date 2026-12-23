#!/usr/bin/env python3
"""Validate WiVRn live settings against both encoded streams and paired Quest feedback."""
import argparse
from pathlib import Path
import json
import statistics
import subprocess
from verify_runtime_capture import read_json, read_rows, require
from preview_game_capture import DECODER_THREADS
from report_benchmark import stage_timings, stereo_feedback, percentiles


def verify(root, phone_only=False):
    run = read_json(root / 'run-summary.json')
    compositor = read_json(root / 'compositor-summary.json')
    transport = read_json(root / 'transport-summary.json')
    require(run['success'] and compositor['encoder_completed'], 'Incomplete capture')
    require(transport['connection_generations'] == 1, 'Unexpected reconnect')
    require(bool(run.get('phone_loopback')) == phone_only, 'Use --phone-only only for a phone loopback run')
    if phone_only:
        require(transport['feedback_packets']==0 and transport['displayed_feedback']==0 and
                transport['video_frames_sent']>0, 'Invalid phone loopback')
    samples = read_json(root / 'samples.json')
    source = (run['render_width'], run['render_height'])
    require(samples and all((s['render_width'],s['render_height']) == source and
                s['video_rejected'] == 0 for s in samples), 'Render target changed or update failed')
    profile = read_json(root / 'stream-profile.json')
    if source == (3096, 3312):
        backend = {1: 'mediacodec', 2: 'v4l2'}[profile['encoder_backend']]
        hz = profile['refresh_hz']
        require(hz in (72, 90), 'Unexpected size-test refresh rate')
        expected = [(backend, w, h, hz, 'hevc', cap, 1) for w,h,cap in
                    [(2064,2208,100),(2478,2650,120),(3096,3312,250),(2064,2208,100)]]
        require(all(s['encoder_target'] in (0, profile['total_bitrate_mbps']) for s in samples),
                'Bitrate changed during resolution comparison')
    elif source == (1548,1656):
        expected = [('mediacodec',1548,1656,72,'hevc',100,1)]
    else:
        require(source == (2064, 2208), 'Wrong render target for live settings')
        expected = [('mediacodec', 1548, 1656, 72, 'hevc',75,1), ('v4l2', 2064, 2208, 90, 'h264',100,2),
                    ('v4l2', 1548, 1656, 72, 'hevc',75,2), ('mediacodec', 1548, 1656, 72, 'hevc',75,2),
                    ('mediacodec', 1548, 1656, 72, 'hevc',75,1)]
    slots = {}
    feedback = {}
    for file in root.glob('feedback-*.jsonl'):
        for row in read_rows(file):
            if when := row.get('predicted_display_time'):
                slots.setdefault(when, {})[row['eye']] = row['frame']
            merged = feedback.setdefault((row['eye'],row['frame']), {})
            for key, value in row.items():
                if key not in ('eye','frame') and value > 0:
                    merged[key] = min(value, merged.get(key,value))
    paired = {eyes[0] for eyes in slots.values() if 0 in eyes and eyes[0] == eyes.get(1)}
    frames = read_rows(root / 'compositor-frames.jsonl')
    require(all((v['source_width'],v['source_height']) == source for v in frames if v['source_display_time_ns']),
            'Unexpected game viewport change')
    results = []
    start = 0
    last_display = None
    last_output = None
    for seg, (name, w, h, hz, codec, cap, interval) in zip(compositor['segments'], expected, strict=True):
        directory = root / seg['capture_segment']
        count = seg['frames']
        require(seg['first_frame'] == start and count > 30, 'Missing frames at video change')
        require((seg['encoder_backend'], seg['eye_width'], seg['eye_height'], seg['refresh_hz']) ==
                (name, w, h, hz), 'Unexpected video configuration')
        require((seg['stream_limit_percent'],seg['keyframe_seconds'],seg['active_codec']) ==
                (cap,interval,1 if codec=='hevc' else 2), 'Unexpected encoder settings')
        timelines = []
        for eye in (0, 1):
            stream = seg['streams'][eye]
            require(stream['output'] == stream['submitted'] == count and stream['eos'] and not stream['unmatched_pts'],
                    'Encoder did not drain cleanly')
            video = directory / f'eye-{eye}.{codec}'
            probe = subprocess.run(['ffprobe', '-v', 'error', '-threads', str(DECODER_THREADS), '-count_frames',
                                    '-show_entries', 'stream=codec_name,width,height,nb_read_frames', '-of', 'json',
                                    str(video)], capture_output=True, text=True, check=True, timeout=180)
            require(not probe.stderr, probe.stderr)
            info, = json.loads(probe.stdout)['streams']
            require((info['codec_name'], info['width'], info['height'], int(info['nb_read_frames'])) ==
                    (codec, w, h, count), f'Unexpected bitstream in {video}')
            images = [p for p in read_rows(directory / f'eye-{eye}-packets.jsonl') if p['frame'] >= 0]
            require(images[0]['flags'] & 1 and [p['frame'] for p in images] == list(range(start, start+count)),
                    'Invalid sync frame or timestamp sequence')
            timelines.append(images)
        ticks = [v['display_time_ns'] for v in frames[start:start+count]]
        period = statistics.median(b-a for a, b in zip(ticks, ticks[1:]))
        require(abs(period - 1e9/hz) < 100000, 'Compositor refresh period did not change')
        output = [max(a['received_ns'],b['received_ns']) for a,b in zip(*timelines)]
        require(all(a<=b for a,b in zip(output,output[1:])) and output[-1]>output[0], 'Invalid encoder output timing')
        sender = dict(encoder_fps=round((count-1)*1e9/(output[-1]-output[0]),2),
                      transition_output_gap_ms=round((output[0]-last_output)/1e6,2) if last_output else None,
                      submission_to_encoded_ms=percentiles((p['received_ns']-p['pts_us']*1000)/1e6
                                                         for eye in timelines for p in eye))
        last_output = output[-1]
        if phone_only:
            results.append(dict(phone_loopback=True, backend=name,width=w,height=h,hz=hz,frames=count,**sender))
            start += count
            continue
        matched = len(paired.intersection(range(start, start+count)))
        require(matched > 10, 'No sustained stereo display after video change')
        region = range(start, start+count)
        pairs = {t:e for t,e in slots.items() if e.get(0) in region and e[0]==e.get(1)}
        gap = round((min(pairs)-last_display)/1e6,1) if last_display else None
        last_display = max(pairs)
        records = {k:v for k,v in feedback.items() if k[1] in region}
        stereo = stereo_feedback(pairs,frames[start:start+count],records)
        decoded = percentiles((v['received_from_decoder']-v['encode_begin'])/1e6 for v in records.values()
                              if 0 < v.get('encode_begin',0) <= v.get('received_from_decoder',0))
        results.append(dict(backend=name, width=w, height=h, hz=hz, codec=codec, frames=count,
                            stereo=matched, transition_pair_gap_ms=gap, source_fps=stereo['displayed_source_fps'],
                            stages=stage_timings(records), submission_to_decoded_ms=decoded, **sender))
        start += count
    require(start == len(frames) == compositor['compositor_frames'], 'Wrong compositor frame total')
    return results


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--phone-only', action='store_true', help='Only for the sender-only --phone-sizes test')
    args = parser.parse_args()
    print(json.dumps(verify(args.directory, args.phone_only), indent=2))
