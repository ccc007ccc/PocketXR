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
POST = 'prediction send_begin send_end actions_begin actions_end'.split()


def describe(samples):
    values = [v / 1e6 for v in samples]
    return dict(count=len(values), mean=round(mean(values), 4), **percentiles(values)) if values else None


def latch_rows(root):
    path = root / 'latch-trial.jsonl'
    if not path.is_file():
        raise ValueError('Latch comparison requires latch-trial.jsonl')
    result = {}
    fields = ('system', 'display_ns', 'period_ns', 'trial', 'candidate', 'selected', 'wait_ns')
    for row in rows(path):
        if (not isinstance(row, dict) or any(type(row.get(k)) is not int for k in fields) or
                row['system'] < 0 or row['display_ns'] <= 0 or row['period_ns'] <= 0 or
                row['trial'] not in (0, 1) or min(row['candidate'], row['selected']) < -1 or
                row['wait_ns'] < 0 or (row['wait_ns'] and (not row['trial'] or row['candidate'] < 0))):
            raise ValueError('Invalid latch trial record')
        if row['system'] in result:
            raise ValueError('Duplicate latch trial system frame')
        result[row['system']] = row
    if not result:
        raise ValueError('No complete latch trial records')
    return result


def latch_timing(root):
    # This journal precedes coalescing. Restricting it to encoded frames
    # would hide candidate misses when the previous projection is reused.
    journal = latch_rows(root)

    def selection(candidates):
        known = [r for r in candidates if r['selected'] >= 0]
        hits = sum(r['selected'] == r['candidate'] for r in known)
        return dict(known=len(known), unknown=len(candidates)-len(known), selected=hits,
                    selected_pct=round(100*hits/len(known), 3) if known else None)

    def group(trial):
        slots = [r for r in journal.values() if r['trial'] == trial]
        candidates = [r for r in slots if r['candidate'] >= 0]
        waited = [r for r in candidates if r['wait_ns'] > 0]
        return dict(slots=len(slots), candidates=len(candidates), selection=selection(candidates),
                    waits=len(waited), waited_selection=selection(waited),
                    wait_ms=describe(r['wait_ns'] for r in waited))

    # The renderer can replace pending work before the journal sees it.
    # No observation is available for an ID gap or a truncated tail.
    return dict(unobserved_system_ids=max(journal)-min(journal)+1-len(journal),
                control=group(0), trial=group(1))


def latch_frames(root, trial):
    journal = latch_rows(root)
    assigned = {}
    for row in rows(root / 'compositor-frames.jsonl'):
        tick = journal.get(row.get('compositor_frame_id'))
        if tick is None:
            continue
        if tick['display_ns'] != row.get('display_time_ns'):
            raise ValueError('Latch trial compositor timestamp mismatch')
        if row['frame'] in assigned:
            raise ValueError('Duplicate video frame in latch comparison')
        assigned[row['frame']] = tick['trial']
    # Keep the entire assigned arm, including ticks with no wait.
    return {frame for frame, arm in assigned.items() if arm == trial}


def trace_rows(path):
    slots, intervals = {}, {}
    previous = None
    for line in path.read_text().splitlines():
        words = line.split()
        if not words:
            continue
        if words[0] == 'post':
            post = dict(zip(POST, map(int, words[1:]), strict=True))
            # Only the first use of a prediction owns its timing. A new xr
            # row or a duplicate prediction must not fill a missing post.
            if previous is None or previous['prediction'] != post['prediction'] or 'actions_end' in previous:
                continue
            start, end = post['send_begin'], post['send_end']
            if (not previous['end_done'] <= post['actions_begin'] <= post['actions_end'] or
                    ((start or end) and not previous['end_done'] <= start <= end <= post['actions_begin'])):
                raise ValueError('Out-of-order post-submit timing')
            previous.update(post)
            continue
        if words[0] not in ('xr', 'gpu'):
            continue
        fields, target = (XR, slots) if words[0] == 'xr' else (GPU, intervals)
        # Earlier traces did not record pending-eye waits or blur redraws.
        keys = XR + ['waited', 'blur'] if fields is XR and len(words) == len(XR)+3 else fields
        item = dict(zip(keys, map(int, words[1:]), strict=True))
        key = item['prediction']
        # A runtime can return the same prediction on a subsequent reuse.
        # Keep the first blit and its GPU interval, just as for feedback.
        if key in target and fields is XR and target[key]['frame'] != item['frame']:
            raise ValueError('Multiple video frames for one prediction')
        if fields is XR:
            if previous is not None and key > previous['prediction']:
                previous['next_prediction'] = key
            previous = item if key not in target else None
        target.setdefault(key, item)
    for key, item in slots.items():
        if key in intervals and not item['reuse']:
            item.update(intervals[key])
    return slots


def selection_timing(active):
    result = dict(repeats=sum(x['repeat'] for x in active), reuses=sum(x['reuse'] for x in active),
                  bursts=sum(x['burst'] for x in active),
                  end_after_prediction=sum(x['end_done'] > x['prediction'] for x in active),
                  after_end_to_prediction_ms=describe(x['prediction'] - x['end_done'] for x in active))
    if all('waited' in x for x in active):
        waited = [x for x in active if x['waited']]
        result.update(waits=len(waited), waits_with_pair=sum(not x['repeat'] for x in waited),
                      waited_selection_ms=describe(x['select_end'] - x['select_start'] for x in waited),
                      blur_repeats=sum(x['blur'] and x['repeat'] for x in active),
                      blur_reuses=sum(x['blur'] and x['reuse'] for x in active))
    return result


def receiver_timing(slots):
    active = list(slots.values())
    if not active:
        raise ValueError('No PocketXRFrame rows matched this run')
    drawn = [x for x in active if not x['reuse']]
    gpu = [x for x in drawn if 'gpu' in x]
    post = [x for x in active if 'actions_end' in x]
    sent = [x for x in post if x['send_begin']]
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
            (gpu, 'next_fence_wait', 'fence_start', 'fence_end'),
            (sent, 'feedback_send', 'send_begin', 'send_end'),
            (post, 'read_actions', 'actions_begin', 'actions_end')):
        stages[name] = describe(x[end] - x[start] for x in group)
    # Require two adjacent log entries in the selected sample. This interval
    # includes unlogged iterations and pauses, not just send and input work.
    between = []
    for item in active:
        following = slots.get(item.get('next_prediction'))
        if following and following['wait_start'] >= item['end_done']:
            between.append((following['wait_start'] - item['end_done'], item))
    stages['end_to_next_wait'] = describe(span for span, _ in between)
    longest = None
    if between:
        span, item = max(between, key=lambda entry: entry[0])
        longest = dict(ms=round(span/1e6, 3),
                       feedback_send_ms=round((item['send_end']-item['send_begin'])/1e6, 3)
                       if item.get('send_begin') else None,
                       read_actions_ms=round((item['actions_end']-item['actions_begin'])/1e6, 3)
                       if 'actions_end' in item else None)
    stages['gpu'] = describe(x['gpu'] for x in gpu)
    # Reuse still submits an OpenXR layer, but skips the projection pass.
    # A drawn frame with an unavailable timestamp has unknown GPU cost.
    stages['projection_gpu_per_slot'] = describe(0 if x['reuse'] else x['gpu'] for x in active
                                                if x['reuse'] or 'gpu' in x)
    return dict(slots=len(active), bursts=sum(x['burst'] for x in active), repeats=sum(x['repeat'] for x in active),
                reuses=len(active)-len(drawn), missing_gpu=len(drawn)-len(gpu),
                post_slots=len(post), longest_end_to_next_wait=longest,
                policies=dict(Counter(x['policy'] for x in active)),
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
        # The first fence probes predate the direct NV12 mode flag.
        direct = sum(x['direct'] for x in items) if all('direct' in x for x in items) else None
        result[str(eye)] = dict(ms=stages, depth=dict(Counter(x['depth'] for x in items)),
                                limits=dict(Counter(x['limit'] for x in items)),
                                direct=direct, fenced=sum(x['fenced'] for x in items))
    result['pair_ms'] = describe(max(x['received_ns'] for x in p)-min(x['draw_ns'] for x in p) for p in pairs)
    return result


def gpu_rows(path):
    if not path.is_file():
        return None
    result = {}
    for row in rows(path):
        frame, state = row['frame'], row['state']
        if frame in result or state not in ('off', 'ok', 'unsupported', 'error', 'disjoint', 'unavailable', 'invalid'):
            raise ValueError('Ambiguous GPU timing journal')
        if state == 'ok':
            t = row['offsets_ns']
            if (len(t) != 6 or any(type(x) is not int or x < 0 for x in t) or
                    t != sorted(t) or t[-1] == t[0]):
                raise ValueError('Invalid GPU timestamp order')
        result[frame] = row
    return result


def encoder_gpu(journal, frames):
    states, stages = Counter(), defaultdict(list)
    for frame in frames:
        row = journal.get(frame)
        state = row['state'] if row else 'missing'
        states[state] += 1
        if state != 'ok':
            continue
        a, b, c, d, e, f = row['offsets_ns']
        # Only subtract timestamps in the GPU clock domain. The CPU fence
        # waits overlap these intervals and cannot be added to them.
        spans = dict(issue_to_start=a, draw_0=b-a, compute_0=c-b, between_eyes=d-c,
                     draw_1=e-d, compute_1=f-e, draw=(b-a)+(e-d), compute=(c-b)+(f-e),
                     start_to_end=f-a, issue_to_end=f)
        for k, v in spans.items():
            stages[k].append(v)
    return dict(states=dict(states), ms={k: describe(v) for k, v in stages.items()})


def encoder_path(packets, critical, gpu=None):
    """Split phone time from the earliest stereo PTS to the selected eye's output."""
    samples = []
    for frame, eye in critical.items():
        left, right = (p[frame] for p in packets)
        if any('submitted_ns' not in p for p in (left, right)):
            return None
        last = (left, right)[eye]
        start = min(left['pts_us'], right['pts_us'])*1000
        # Both jobs are dispatched before the first wait. The helper may
        # queue eye 0 during eye 1's wait, so never add both QBUF spans.
        if (max(left['dispatch_ns'], right['dispatch_ns']) > left['wait_ns'] or
                left['submitted_ns'] > right['wait_ns'] or
                any(not p['ready_ns'] <= p['submitted_ns'] <= p['qbuf_ns'] for p in (left, right))):
            raise ValueError('Out-of-order stereo submission')
        spans = {
            'pts_to_wait': left['wait_ns']-start,
            'wait_0': left['ready_ns']-left['wait_ns'],
            'between_waits': right['wait_ns']-left['ready_ns'] if eye else 0,
            'wait_1': right['ready_ns']-right['wait_ns'] if eye else 0,
            'ready_to_submit': last['submitted_ns']-last['ready_ns'],
            'submit_to_qbuf': last['qbuf_ns']-last['submitted_ns'],
            'qbuf_to_dqbuf': last['dqbuf_ns']-last['qbuf_ns'],
            'return': last['received_ns']-last['dqbuf_ns'],
            'pre_qbuf': last['qbuf_ns']-start,
            'encode': last['received_ns']-start,
        }
        if min(spans.values()) < 0:
            raise ValueError('Out-of-order encoder path')
        spans['sync_wait'] = spans['wait_0'] + spans['wait_1']
        samples.append((frame, spans))
    if not samples:
        return None

    def stats(group):
        result = dict(eyes=dict(Counter(critical[i] for i, _ in group)),
                      ms={k: describe(row[k] for _, row in group) for k in group[0][1]})
        if gpu is not None:
            result['gpu'] = encoder_gpu(gpu, (i for i, _ in group))
        return result

    # Select whole observations at or above the unrounded pre-QBUF P95.
    # The slowest samples of different stages need not be the same frames.
    cutoff = sorted(row['pre_qbuf'] for _, row in samples)[(len(samples)-1)*95//100]
    result = stats(samples)
    result['pre_qbuf_tail'] = stats([x for x in samples if x[1]['pre_qbuf'] >= cutoff])
    return result


def delivery_by_frame_type(packets, keep, reported, received, decoded, first):
    # A recovery request can target just one eye. Never classify the other
    # eye as a keyframe, or count a repeated display as another delivery.
    pictures = defaultdict(set)
    pairs = defaultdict(set)
    for frame in keep:
        flags = [eye[frame].get('flags') for eye in packets]
        if None in flags:
            return None
        keys = [bool(flag & 1) for flag in flags]
        pairs[('neither', 'one', 'both')[sum(keys)]].add(frame)
        for eye, key in enumerate(keys):
            pictures['key' if key else 'non_key'].add((eye, frame))

    def counts(ids, seen, complete, ready, shown):
        return dict(encoded=len(ids), no_feedback=len(ids - seen),
                    incomplete=len((ids & seen) - complete), received=len(ids & complete),
                    decoded=len(ids & ready), displayed=len(ids & shown))

    def stereo(eyes):
        return eyes[0] & eyes[1]

    def mono(eyes):
        return {(eye, frame) for eye, frames in enumerate(eyes) for frame in frames}

    eye_sets = mono(reported), mono(received), mono(decoded), mono((first, first))
    pair_sets = stereo(reported), stereo(received), stereo(decoded), first
    return dict(pictures={kind: counts(ids, *eye_sets) for kind, ids in pictures.items()},
                pairs={kind: counts(ids, *pair_sets) for kind, ids in pairs.items()})


def traffic_frames(root, dscp):
    journal, = root.glob('traffic-*.jsonl')
    eyes = ({}, {})
    for item in rows(journal):
        eye, frame = item['eye'], item['frame']
        if eye not in (0, 1) or frame in eyes[eye]:
            raise ValueError('Ambiguous traffic journal')
        eyes[eye][frame] = item['dscp']
    return {i for i, mark in eyes[0].items() if mark == dscp and eyes[1].get(i) == dscp}


def draw_summary(samples):
    if not samples:
        return {}
    return dict(draw_without_network_ms=describe(samples),
                draw_without_network_under_50ms=sum(t < 50_000_000 for t in samples))


def source_path(source, draw, software):
    delivered = source.get('app_delivered_ns')
    ready = source.get('app_ready_ns')
    latch = source.get('app_latched_ns')
    if not (delivered and ready and latch):
        return {}
    if not 0 < delivered <= ready <= latch <= draw:
        raise ValueError('Out-of-order application timestamps')
    return dict(delivered_to_ready=ready-delivered, ready_to_latch=latch-ready, latch_to_draw=draw-latch,
                draw_without_network=software, delivered_without_network=draw-delivered+software)


def summarize(root, trace=None, skip=0, fenced=None, direct=None, dscp=None, operating_hz=None, gpu_timing=None,
              latch=None, window_seconds=None):
    if window_seconds is not None and (not trace or window_seconds < 1):
        raise ValueError('Time windows require a receiver trace and positive duration')
    if list(root.glob('segment-*')):
        raise ValueError('A single capture segment is required')
    packets = [{x['frame']: x for x in rows(root / f'eye-{eye}-packets.jsonl') if x['frame'] >= 0}
               for eye in range(2)]
    keep = {i for i in packets[0].keys() & packets[1].keys() if i >= skip}
    ranges = root / 'visible-ranges.json'
    if ranges.exists():
        regions = json.loads(ranges.read_text())['half_open_frame_ranges']
        keep = {i for i in keep if any(a <= i < b for a, b in regions)}
    for flag, value in (('fenced', fenced), ('direct', direct), ('operating_hz', operating_hz)):
        if value is not None:
            keep = {i for i in keep if all(p[i].get(flag) == value for p in packets)}
    if dscp is not None:
        keep &= traffic_frames(root, dscp)
    if latch is not None:
        keep &= latch_frames(root, latch)
    gpu = gpu_rows(root / 'v4l2-gpu.jsonl')
    if gpu_timing is not None:
        if gpu is None:
            raise ValueError('GPU timing filter requires v4l2-gpu.jsonl')
        # Keep failed attempts in the timed arm to avoid sampling only fast queries.
        keep = {i for i in keep if i in gpu and (gpu[i]['state'] != 'off') == gpu_timing}
    if not keep:
        raise ValueError('No complete encoded pairs in the requested sample')
    result = dict(encoded_pairs=len(keep), v4l2=v4l2_timing(packets, keep))
    if result['v4l2']:
        last_output = {i: int(packets[1][i]['received_ns'] > packets[0][i]['received_ns']) for i in keep}
        result['v4l2']['last_output'] = encoder_path(packets, last_output, gpu)
    if not trace:
        return result
    compositor = {x['frame']: x for x in rows(root / 'compositor-frames.jsonl') if x['frame'] in keep}
    feedback, = root.glob('feedback-*.jsonl')
    displays = defaultdict(dict)
    reported, received, decoded = (set(), set()), (set(), set()), (set(), set())
    for row in rows(feedback):
        frame, eye = row['frame'], row['eye']
        if frame not in keep or eye not in (0, 1):
            continue
        reported[eye].add(frame)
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
    matched, first, unique = {}, {}, {}
    policy_metrics = ('without_network', 'network', 'post_decode', 'total')
    def new_group():
        return dict(observations=[], sources=0, draw=[], **{key: [] for key in policy_metrics})
    by_policy, by_hz = defaultdict(new_group), defaultdict(new_group)
    windows = defaultdict(new_group)
    first_prediction = last_prediction = None
    stages = defaultdict(list)
    draw_samples, source_stages = [], defaultdict(list)
    incomplete = 0
    for t, eyes in sorted(displays.items()):
        if len(eyes) != 2:
            incomplete += 1
            continue
        frame = eyes[0]['frame']
        if frame != eyes[1]['frame'] or eyes[0]['blitted'] != eyes[1]['blitted']:
            raise ValueError('Mismatched stereo feedback')
        groups = []
        window = None
        if window_seconds is not None:
            if first_prediction is None and t in slots:
                first_prediction = t
            if first_prediction is not None:
                last_prediction = t
                offset = (t - first_prediction) // (window_seconds * 1_000_000_000)
                window = windows[offset * window_seconds]
                window['feedback_slots'] = window.get('feedback_slots', 0) + 1
        if t in slots:
            if slots[t]['frame'] != frame:
                raise ValueError('Receiver trace frame mismatch')
            matched[t] = slots[t]
            groups.append(by_policy[slots[t]['policy']])
            period = slots[t]['period']
            if period > 0:
                groups.append(by_hz[round(1e9 / period)])
            if window is not None:
                groups.append(window)
            for group in groups:
                group['observations'].append(slots[t])
        if frame in first:
            continue
        last = max(eyes.values(), key=lambda x: x['received_from_decoder'])
        first[frame] = last['eye']
        source = compositor.get(frame, {})
        stamp = source.get('source_display_time_ns')
        new_source = stamp and stamp not in unique
        if new_source:
            unique[stamp] = (frame, t)
            if window is not None:
                window['feedback_sources'] = window.get('feedback_sources', 0) + 1
        start = min(x['encode_begin'] for x in eyes.values())
        if not start or not all(x['received_from_decoder'] for x in eyes.values()):
            raise ValueError('Missing encoding or decoder time')
        # Keep the same critical eye across all stages. Sum local spans on
        # each observation before computing percentiles. The transfer can
        # still affect which eye finishes last and the phase of the next blit.
        send, received_at = last['send_begin'], last['received_last_packet']
        decoded_at = last['received_from_decoder']
        sample = dict(post_decode=t-decoded_at, total=t-start,
                      ready_to_blit=last['blitted']-decoded_at, prediction=t-last['blitted'])
        if start <= last['encode_end'] <= send:
            sample.update(encode=last['encode_end']-start, send_queue=send-last['encode_end'])
        if 0 < received_at <= decoded_at:
            sample['decode'] = decoded_at-received_at
        if 'encode' in sample and 'decode' in sample:
            sample.update(phone_to_send=send-start, headset_to_prediction=t-received_at,
                          without_network=(send-start)+(t-received_at), network=received_at-send)
            # V4L2 writes PTS after drawing starts. The clock offset applied
            # at send time can differ between eyes, so bridge the same eye's
            # phone output to its send queue instead of extending the first PTS.
            draw = min(p[frame].get('draw_ns', 0) for p in packets)
            output = packets[last['eye']][frame]
            if draw and output.get('received_ns'):
                if output['received_ns']-output['pts_us']*1000 != last['encode_end']-last['encode_begin']:
                    raise ValueError('Encoder interval does not match receiver feedback')
                software = output['received_ns']-draw + sample['send_queue'] + sample['headset_to_prediction']
                draw_samples.append(software)
                for group in groups:
                    group['draw'].append(software)
                if new_source:
                    for key, duration in source_path(source, draw, software).items():
                        source_stages[key].append(duration)
        for key, duration in sample.items():
            stages[key].append(duration)
        # The receiver also timestamps incomplete pictures when abandoning
        # them. Only split the network interval for a complete first display.
        arrival = last.get('received_first_packet', 0)
        if 0 < arrival <= last['received_last_packet'] and last['send_begin'] > 0:
            stages['send_to_first_packet'].append(arrival-last['send_begin'])
            stages['first_to_last_packet'].append(last['received_last_packet']-arrival)
        for group in groups:
            group['sources'] += int(bool(new_source))
            for key in policy_metrics:
                if key in sample:
                    group[key].append(sample[key])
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
    encoded_sources = {x['source_display_time_ns'] for x in compositor.values() if x.get('source_display_time_ns')}
    result.update(draw_summary(draw_samples))
    if source_stages:
        result['first_source_ms'] = {k: describe(v) for k, v in source_stages.items()}
    # A repeat crossing a group boundary contributes time, never another first pair.
    for group in (*by_policy.values(), *by_hz.values(), *windows.values()):
        observations = group.pop('observations')
        group['slots'] = len(observations)
        period = sum(x['period'] for x in observations)
        group['matched_seconds'] = round(period/1e9, 4)
        group['source_fps'] = round(group['sources']*1e9/period, 3) if period > 0 else None
        group['first_pairs_under_50ms'] = sum(t < 50_000_000 for t in group['total'])
        group['without_network_under_50ms'] = sum(t < 50_000_000 for t in group['without_network'])
        group.update(draw_summary(group.pop('draw')))
        group['selection'] = selection_timing(observations)
        for key in policy_metrics:
            group[key+'_ms'] = describe(group.pop(key))
    if window_seconds is not None:
        # A slow or missing trace must not shorten the denominator. Only a
        # later stereo prediction proves that a full window has elapsed.
        for offset, group in windows.items():
            elapsed = last_prediction - first_prediction - offset * 1_000_000_000
            complete = elapsed >= window_seconds * 1_000_000_000
            sources = group.setdefault('feedback_sources', 0)
            group.update(partial=not complete, elapsed_seconds=min(window_seconds, round(elapsed/1e9, 6)),
                         feedback_source_fps=round(sources/window_seconds, 3) if complete else None)
        result.update(window_seconds=window_seconds, by_elapsed_seconds=dict(windows))
    if result['v4l2']:
        result['v4l2']['first_display'] = encoder_path(packets, first, gpu)
    result.update(received_pairs=len(received[0] & received[1]), decoded_pairs=len(decoded[0] & decoded[1]),
                  delivery=delivery_by_frame_type(packets, keep, reported, received, decoded, first.keys()),
                  first_pairs_under_50ms=sum(t < 50_000_000 for t in stages['total']),
                  without_network_under_50ms=sum(t < 50_000_000 for t in stages.get('without_network', [])),
                  first_pairs=len(first), sources=len(unique), incomplete=incomplete,
                  seconds=round(duration/1e6, 4), source_fps=fps(len(unique)),
                  encoded_sources=len(encoded_sources), encoded_source_fps=fps(len(encoded_sources)),
                  gaps_ms=describe(gaps), gaps_over_100ms=sum(x > 100_000_000 for x in gaps),
                  unmatched_trace=len(displays)-incomplete-len(matched),
                  unmatched_feedback=sum(s['frame'] in keep and t not in matched for t, s in slots.items()),
                  negative_network_samples=sum(t < 0 for t in stages.get('network', [])),
                  receiver=receiver_timing(matched),
                  by_policy=dict(by_policy), by_hz=dict(by_hz),
                  first_pair_ms={k: describe(v) for k, v in stages.items()})
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--trace', type=Path, help='adb logcat -v raw PocketXRFrame:I *:S from one session')
    parser.add_argument('--skip', type=int, default=0, help='ignore frame indices below this value')
    parser.add_argument('--fenced', type=int, choices=(0, 1), help='filter a V4L2 comparison capture by mode')
    parser.add_argument('--direct', type=int, choices=(0, 1), help='select pairs using the same NV12 path in both eyes')
    parser.add_argument('--dscp', type=int, choices=(0, 34), help='require the same verified UDP marking for both eyes')
    parser.add_argument('--operating-hz', type=int, help='select the same V4L2 operating rate in both eyes (0 = unverified)')
    parser.add_argument('--gpu-timing', type=int, choices=(0, 1), help='select GPU timer controls (0) or attempts (1)')
    parser.add_argument('--latch', type=int, choices=(0, 1), help='select phone latch control (0) or trial (1) pairs')
    parser.add_argument('--latch-only', action='store_true', help='summarize all phone latch ticks before coalescing')
    parser.add_argument('--window-seconds', type=int, help='group matched predictions by elapsed time (requires --trace)')
    args = parser.parse_args()
    if args.latch_only:
        if args.skip or any(v is not None for v in (args.trace, args.window_seconds, args.fenced, args.direct, args.dscp,
                                                   args.operating_hz, args.gpu_timing, args.latch)):
            parser.error('--latch-only reads the full journal and cannot use trace or frame filters')
        result = latch_timing(args.capture)
    else:
        result = summarize(args.capture, args.trace, args.skip, args.fenced, args.direct, args.dscp,
                           args.operating_hz, args.gpu_timing, args.latch, args.window_seconds)
    print(json.dumps(result, indent=2))
