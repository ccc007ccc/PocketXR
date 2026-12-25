#!/usr/bin/env python3
"""Join a single stereo segment to opt-in receiver traces and V4L2 timings."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
from statistics import mean

from report_benchmark import rows, percentiles

XR = ('prediction period frame policy burst repeat reuse wait_start wait_end begin_start begin_end '
      'select_start select_end acquire wait_image image_ready submit submitted end_start end_done').split()
GPU = 'prediction fence_start fence_end gpu'.split()


def describe(samples):
    values = [v / 1e6 for v in samples]
    return dict(count=len(values), mean=round(mean(values), 4), **percentiles(values)) if values else None


def trace_rows(path):
    slots, intervals = {}, {}
    for line in path.read_text().splitlines():
        words = line.split()
        if not words or words[0] not in ('xr', 'gpu'):
            continue
        fields, target = (XR, slots) if words[0] == 'xr' else (GPU, intervals)
        item = dict(zip(fields, map(int, words[1:]), strict=True))
        key = item['prediction']
        # A runtime can return the same prediction on a subsequent reuse.
        # Keep the first blit and its GPU interval, just as for feedback.
        if key in target and fields is XR and target[key]['frame'] != item['frame']:
            raise ValueError('Multiple video frames for one prediction')
        target.setdefault(key, item)
    for key, item in slots.items():
        if key in intervals and not item['reuse']:
            item.update(intervals[key])
    return slots


def receiver_timing(slots):
    active = list(slots.values())
    if not active:
        raise ValueError('No PocketXRFrame rows matched this run')
    drawn = [x for x in active if not x['reuse']]
    gpu = [x for x in drawn if 'gpu' in x]
    stages = {}
    for group, name, start, end in (
            (active, 'xrWaitFrame', 'wait_start', 'wait_end'),
            (active, 'xrBeginFrame', 'begin_start', 'begin_end'),
            (active, 'selection', 'select_start', 'select_end'),
            (active, 'xrEndFrame', 'end_start', 'end_done'),
            (active, 'after_end_to_prediction', 'end_done', 'prediction'),
            (drawn, 'acquire', 'acquire', 'wait_image'),
            (drawn, 'swapchain_wait', 'wait_image', 'image_ready'),
            (drawn, 'submit', 'submit', 'submitted'),
            (gpu, 'next_fence_wait', 'fence_start', 'fence_end')):
        stages[name] = describe(x[end] - x[start] for x in group)
    stages['gpu'] = describe(x['gpu'] for x in gpu)
    return dict(slots=len(active), bursts=sum(x['burst'] for x in active), repeats=sum(x['repeat'] for x in active),
                reuses=len(active)-len(drawn), policies=dict(Counter(x['policy'] for x in active)),
                hz=dict(Counter(round(1e9 / x['period']) for x in active if x['period'] > 0)),
                end_after_prediction=sum(x['end_done'] > x['prediction'] for x in active), ms=stages)


def v4l2_timing(packets, keep):
    pairs = [(packets[0][i], packets[1][i]) for i in sorted(keep)]
    if not pairs or 'qbuf_ns' not in pairs[0][0]:
        return None
    result = {}
    for eye in range(2):
        items = [p[eye] for p in pairs]
        stages = {}
        for name, start, end in (
                ('cpu_draw_dispatch', 'draw_ns', 'dispatch_ns'),
                ('sync_wait', 'wait_ns', 'ready_ns'),
                ('draw_to_ready', 'draw_ns', 'ready_ns'),
                ('ready_to_qbuf', 'ready_ns', 'qbuf_ns'),
                ('qbuf_to_dqbuf', 'qbuf_ns', 'dqbuf_ns'),
                ('return', 'dqbuf_ns', 'received_ns'),
                ('total', 'draw_ns', 'received_ns')):
            intervals = [x[end] - x[start] for x in items]
            if min(intervals) < 0:
                raise ValueError('Out-of-order encoder timestamps')
            stages[name] = describe(intervals)
        result[str(eye)] = dict(ms=stages, depth=dict(Counter(x['depth'] for x in items)),
                                limits=dict(Counter(x['limit'] for x in items)),
                                direct=sum(x['direct'] for x in items), fenced=sum(x['fenced'] for x in items))
    result['pair_ms'] = describe(max(x['received_ns'] for x in p)-min(x['draw_ns'] for x in p) for p in pairs)
    return result


def summarize(root, trace=None, skip=0, fenced=None, direct=None):
    if list(root.glob('segment-*')):
        raise ValueError('A single capture segment is required')
    packets = [{x['frame']: x for x in rows(root / f'eye-{eye}-packets.jsonl') if x['frame'] >= 0}
               for eye in range(2)]
    keep = {i for i in packets[0].keys() & packets[1].keys() if i >= skip}
    ranges = root / 'visible-ranges.json'
    if ranges.exists():
        regions = json.loads(ranges.read_text())['half_open_frame_ranges']
        keep = {i for i in keep if any(a <= i < b for a, b in regions)}
    for flag, value in (('fenced', fenced), ('direct', direct)):
        if value is not None:
            keep = {i for i in keep if all(p[i][flag] == value for p in packets)}
    if not keep:
        raise ValueError('No complete encoded pairs in the requested sample')
    result = dict(encoded_pairs=len(keep), v4l2=v4l2_timing(packets, keep))
    if not trace:
        return result
    sources = {x['frame']: x['source_display_time_ns'] for x in rows(root / 'compositor-frames.jsonl')}
    feedback, = root.glob('feedback-*.jsonl')
    displays = defaultdict(dict)
    received, decoded = (set(), set()), (set(), set())
    for row in rows(feedback):
        frame, eye = row['frame'], row['eye']
        if frame not in keep or eye not in (0, 1):
            continue
        if row['received_last_packet']:
            received[eye].add(frame)
        if row['received_from_decoder']:
            decoded[eye].add(frame)
        timestamp = row['predicted_display_time']
        if timestamp > 0:
            first_eye = displays[timestamp].setdefault(eye, row)
            if first_eye['frame'] != frame:
                raise ValueError('Ambiguous eye feedback for one prediction')
    slots = trace_rows(trace)
    matched, first, unique = {}, set(), {}
    stages = defaultdict(list)
    incomplete = 0
    for t, eyes in sorted(displays.items()):
        if len(eyes) != 2:
            incomplete += 1
            continue
        frame = eyes[0]['frame']
        if frame != eyes[1]['frame'] or eyes[0]['blitted'] != eyes[1]['blitted']:
            raise ValueError('Mismatched stereo feedback')
        if t in slots:
            if slots[t]['frame'] != frame:
                raise ValueError('Receiver trace frame mismatch')
            matched[t] = slots[t]
        if frame in first:
            continue
        first.add(frame)
        if sources.get(frame):
            unique.setdefault(sources[frame], (frame, t))
        last = max(eyes.values(), key=lambda x: x['received_from_decoder'])
        start = min(x['encode_begin'] for x in eyes.values())
        if not start or not all(x['received_from_decoder'] for x in eyes.values()):
            raise ValueError('Missing encoding or decoder time')
        marks = [start, last['encode_end'], last['send_begin'], last['received_last_packet'],
                 last['received_from_decoder'], last['blitted'], t]
        for key, a, b in zip(('encode', 'send_queue', 'network', 'decode', 'ready_to_blit', 'prediction'),
                             marks[:-1], marks[1:], strict=True):
            stages[key].append(b-a)
        stages['post_decode'].append(t-last['received_from_decoder'])
        stages['total'].append(t-start)
    # Use only contiguous stretches. Never bridge a black/loading interval
    # or a different synchronization mode in an interleaved capture.
    points = sorted(keep)
    starts = [points[0]] + [b for a, b in zip(points, points[1:]) if b != a + 1]
    ends = [a for a, b in zip(points, points[1:]) if b != a + 1] + [points[-1]]
    def pts(i):
        return min(p[i]['pts_us'] for p in packets)
    duration = 0
    gaps = []
    for a, b in zip(starts, ends, strict=True):
        duration += pts(b+1 if all(b+1 in p for p in packets) else b) - pts(a)
        times = [t for i, t in unique.values() if a <= i <= b]
        gaps.extend(y-x for x, y in zip(times, times[1:]))
    # A frame without feedback may also reflect a dropped feedback packet or
    # the end of a capture. Count observations instead of assuming a loss.
    def fps(count):
        return round(count*1e6/duration, 3) if duration > 0 else None
    encoded_sources = {sources[i] for i in keep if sources.get(i)}
    result.update(received_pairs=len(received[0] & received[1]), decoded_pairs=len(decoded[0] & decoded[1]),
                  first_pairs=len(first), sources=len(unique), incomplete=incomplete,
                  seconds=round(duration/1e6, 4), source_fps=fps(len(unique)),
                  encoded_sources=len(encoded_sources), encoded_source_fps=fps(len(encoded_sources)),
                  gaps_ms=describe(gaps), gaps_over_100ms=sum(x > 100_000_000 for x in gaps),
                  unmatched_trace=len(displays)-incomplete-len(matched), receiver=receiver_timing(matched),
                  first_pair_ms={k: describe(v) for k, v in stages.items()})
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--trace', type=Path, help='adb logcat -v raw PocketXRFrame:I *:S from one session')
    parser.add_argument('--skip', type=int, default=0, help='ignore frame indices below this value')
    parser.add_argument('--fenced', type=int, choices=(0, 1), help='filter a V4L2 comparison capture by mode')
    parser.add_argument('--direct', type=int, choices=(0, 1), help='select pairs using the same NV12 path in both eyes')
    args = parser.parse_args()
    print(json.dumps(summarize(args.capture, args.trace, args.skip, args.fenced, args.direct), indent=2))
