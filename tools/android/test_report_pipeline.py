#!/usr/bin/env python3
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from report_pipeline import (delivery_by_frame_type, encoder_path, latch_timing, receiver_timing, selection_timing,
                             summarize, trace_rows, traffic_frames, v4l2_timing)


class PipelineReport(unittest.TestCase):
    def test_latch_selection_precedes_coalescing_and_waits_can_expire(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            ticks = [dict(system=i+10, display_ns=(i+10)*10_000_000, period_ns=10_000_000,
                          trial=trial, candidate=candidate, selected=selected, wait_ns=wait)
                     for i, (trial, candidate, selected, wait) in enumerate([
                         (0, -1, -1, 0), (0, 5, 4, 0), (0, 6, 6, 0),
                         (1, 7, 7, 1_000_000), (1, 8, 7, 1_600_000),
                         (1, 9, -1, 400_000), (1, 10, 10, 0), (1, -1, 11, 0)])]
            path = root / 'latch-trial.jsonl'
            path.write_text(''.join(json.dumps(x)+'\n' for x in ticks) + '{"system":18')
            stats = latch_timing(root)
            self.assertEqual(stats['unobserved_system_ids'], 0)
            control, trial = stats['control'], stats['trial']
            self.assertEqual((control['slots'], control['candidates'], control['waits']), (3, 2, 0))
            self.assertEqual(control['selection']['selected_pct'], 50)
            self.assertIsNone(control['wait_ms'])
            self.assertIsNone(control['waited_selection']['selected_pct'])
            self.assertEqual((trial['slots'], trial['candidates'], trial['waits']), (5, 4, 3))
            self.assertEqual(trial['selection'], dict(known=3, unknown=1, selected=2, selected_pct=66.667))
            self.assertEqual(trial['waited_selection'], dict(known=2, unknown=1, selected=1, selected_pct=50))
            self.assertEqual(trial['wait_ms']['mean'], 1)
            # Only three ticks were encoded. A fourth pair lacks a latch row.
            for eye in (0, 1):
                (root / f'eye-{eye}-packets.jsonl').write_text(''.join(
                    json.dumps(dict(frame=i, pts_us=i*10000))+'\n' for i in range(4)))
            frames = [dict(frame=i, compositor_frame_id=j, display_time_ns=j*10_000_000)
                      for i, j in enumerate((12, 13, 17, 18))]
            compositor = root / 'compositor-frames.jsonl'
            compositor.write_text(''.join(json.dumps(x)+'\n' for x in frames))
            self.assertEqual(summarize(root)['encoded_pairs'], 4)
            self.assertEqual(summarize(root, latch=0)['encoded_pairs'], 1)
            self.assertEqual(summarize(root, latch=1)['encoded_pairs'], 2)
            self.assertEqual(summarize(root, latch=1, skip=2)['encoded_pairs'], 1)
            compositor.write_text(json.dumps(dict(frames[0], display_time_ns=1)))
            with self.assertRaisesRegex(ValueError, 'timestamp mismatch'):
                summarize(root, latch=0)
            path.write_text(''.join(json.dumps(x)+'\n' for x in ticks[::2]))
            self.assertEqual(latch_timing(root)['unobserved_system_ids'], 3)

    def test_incomplete_and_contradictory_latch_records(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            path = root / 'latch-trial.jsonl'
            row = dict(system=1, display_ns=10, period_ns=10, trial=1, candidate=5, selected=-1, wait_ns=2)
            with self.assertRaisesRegex(ValueError, 'requires'):
                latch_timing(root)
            path.write_text(json.dumps(row))
            self.assertIsNone(latch_timing(root)['trial']['selection']['selected_pct'])
            for records in ([], [row, row], [{}], [dict(row, trial=0)], [dict(row, wait_ns=-1)],
                            [dict(row, candidate=-1)], [dict(row, selected=None)]):
                path.write_text(''.join(json.dumps(x)+'\n' for x in records))
                with self.assertRaises(ValueError):
                    latch_timing(root)

    @staticmethod
    def stereo_packets(n):
        eyes = [{}, {}]
        for frame in range(n):
            start = (frame+1)*100
            # Eye 0's QBUF lies inside the second wait. It returns last on
            # frame 0 only. Other frames finish on eye 1.
            for eye, (wait, ready, submit, queue, end) in enumerate((
                    (3, 8, 9, 12, 21), (10, 14, 15, 16, 25 if frame else 18))):
                def stamp(offset):
                    return (start+offset)*1_000_000
                eyes[eye][frame] = dict(frame=frame, pts_us=(start+eye)*1000, draw_ns=stamp(eye-1),
                    dispatch_ns=stamp(1+eye), wait_ns=stamp(wait), ready_ns=stamp(ready),
                    submitted_ns=stamp(submit), qbuf_ns=stamp(queue), dqbuf_ns=stamp(end-1),
                    received_ns=stamp(end), depth=1, limit=3, direct=0, fenced=1)
        return eyes

    def test_encoder_output_and_first_display_can_choose_different_eyes(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            eyes = self.stereo_packets(2)
            for eye, packets in enumerate(eyes):
                (root / f'eye-{eye}-packets.jsonl').write_text(''.join(
                    json.dumps(p)+'\n' for p in packets.values()))
            phone = summarize(root)['v4l2']['last_output']
            self.assertEqual(phone['eyes'], {0: 1, 1: 1})
            self.assertEqual(phone['ms']['pre_qbuf']['mean'], 14)
            self.assertEqual(phone['ms']['wait_1']['mean'], 2)
            self.assertEqual(phone['ms']['encode']['mean'], 23)
            # Only frame 0 has feedback. Its repeat must not change the
            # selected eye. Receiver timestamps are on a different clock.
            (root / 'compositor-frames.jsonl').write_text('')
            trace = root / 'trace.txt'
            trace.write_text('xr 400000000 10000000 0 0 0 0 0 1 2 3 4 5 6 7 8 9 10 11 12 13\n')
            feedback = [dict(frame=0, eye=e, encode_begin=(300+e)*1_000_000,
                             encode_end=eyes[e][0]['received_ns']+200_000_000, send_begin=330_000_000,
                             received_last_packet=340_000_000, received_from_decoder=350_000_000+(e==last),
                             blitted=t-10_000_000, predicted_display_time=t)
                        for t, last in [(400_000_000, 1), (410_000_000, 0)] for e in (0, 1)]
            (root / 'feedback-run.jsonl').write_text(''.join(json.dumps(x)+'\n' for x in feedback))
            report = summarize(root, trace)['v4l2']
            self.assertEqual(report['last_output'], phone)
            path = report['first_display']
            self.assertEqual(path['eyes'], {1: 1})
            self.assertEqual({k: s['mean'] for k, s in path['ms'].items()}, {
                'pts_to_wait': 3, 'wait_0': 5, 'between_waits': 2, 'wait_1': 4, 'sync_wait': 9,
                'ready_to_submit': 1, 'submit_to_qbuf': 1, 'pre_qbuf': 16, 'qbuf_to_dqbuf': 1,
                'encode': 18, 'return': 1})

    def test_encoder_tail_uses_same_pairs_and_unrounded_cutoff(self):
        eyes = self.stereo_packets(21)
        # Three equal outliers at the cutoff, all rounding to the same
        # millisecond value as the other 18. The longest wait is elsewhere.
        for i in (4, 5, 6):
            eyes[1][i]['qbuf_ns'] += 10
        eyes[0][0]['wait_ns'] -= 500_000
        selected = dict.fromkeys(range(21), 1)
        tail = encoder_path(eyes, selected)['pre_qbuf_tail']
        self.assertEqual(tail['eyes'], {1: 3})
        self.assertEqual(tail['ms']['wait_0']['mean'], 5)
        self.assertEqual(tail['ms']['encode']['mean'], 25)
        self.assertIsNone(encoder_path(eyes, {}))
        del eyes[0][0]['direct']
        self.assertIsNone(v4l2_timing(eyes, {0, 1})['0']['direct'])
        submitted = eyes[1][0]['submitted_ns']
        eyes[1][0]['submitted_ns'] = eyes[1][0]['qbuf_ns']+1
        with self.assertRaises(ValueError):
            encoder_path(eyes, selected)
        eyes[1][0]['submitted_ns'] = submitted
        eyes[1][0]['wait_ns'] = eyes[0][0]['submitted_ns']-1
        with self.assertRaisesRegex(ValueError, 'stereo submission'):
            encoder_path(eyes, selected)
        del eyes[0][0]['submitted_ns']
        self.assertIsNone(encoder_path(eyes, selected))

    def test_gpu_marks_include_only_available_timestamps_on_matching_frames(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            eyes = self.stereo_packets(7)
            for eye, packets in enumerate(eyes):
                (root / f'eye-{eye}-packets.jsonl').write_text(''.join(
                    json.dumps(p)+'\n' for p in packets.values()))
            path = root / 'v4l2-gpu.jsonl'
            with self.assertRaisesRegex(ValueError, 'requires'):
                summarize(root, gpu_timing=1)
            entries = [dict(frame=i, state=state) for i, state in enumerate(
                ['off', 'ok', 'disjoint', 'unavailable', 'error', 'unsupported'])]
            entries[1]['offsets_ns'] = [v*1_000_000 for v in (2, 3, 6, 7, 9, 13)]

            def write():
                path.write_text(''.join(json.dumps(x)+'\n' for x in reversed(entries)))

            write()
            plain = summarize(root)['v4l2']['last_output']
            self.assertEqual(plain['gpu']['states']['missing'], 1)
            self.assertEqual(summarize(root, gpu_timing=0)['encoded_pairs'], 1)
            timed = summarize(root, gpu_timing=1)
            self.assertEqual(timed['encoded_pairs'], 5)
            g = timed['v4l2']['last_output']['gpu']
            self.assertEqual(g['ms']['draw']['count'], 1)
            self.assertEqual({k: v['mean'] for k,v in g['ms'].items()}, dict(
                issue_to_start=2, draw_0=1, compute_0=3, between_eyes=1, draw_1=2,
                compute_1=4, draw=3, compute=7, start_to_end=11, issue_to_end=13))
            self.assertEqual(summarize(root, skip=2)['v4l2']['last_output']['gpu']['ms'], {})
            entries.append(entries[0])
            write()
            with self.assertRaisesRegex(ValueError, 'Ambiguous'):
                summarize(root)
            entries.pop()
            entries[1]['offsets_ns'][2] = 0
            write()
            with self.assertRaisesRegex(ValueError, 'timestamp order'):
                summarize(root)

    def test_without_network_uses_local_spans_of_each_first_pair(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            ms = 1_000_000
            feedback, trace = [], []
            # The critical eye alternates. The first two pairs have the
            # same local cost despite a 40 ms difference in transport.
            for frame, (network, headset) in enumerate([(10, 10), (50, 10), (5, 28)]):
                start = (frame+1)*100
                received = start+10+network
                prediction = (received+headset)*ms
                for eye in (0, 1):
                    early = int(eye != frame % 2)
                    feedback.append(dict(frame=frame, eye=eye, encode_begin=(start+1-early)*ms,
                                         encode_end=(start+8-early)*ms, send_begin=(start+10-early)*ms,
                                         received_last_packet=(received-2*early)*ms,
                                         received_from_decoder=(received+4-early)*ms,
                                         blitted=(received+5)*ms, predicted_display_time=prediction))
                trace.append(f'xr {prediction} 10000000 {frame} 0 0 0 0 1 2 3 4 5 6 7 8 9 10 11 12 13\n')
            for eye in (0, 1):
                (root / f'eye-{eye}-packets.jsonl').write_text(''.join(
                    json.dumps(dict(frame=i, pts_us=i*100000))+'\n' for i in range(3)))
            (root / 'compositor-frames.jsonl').write_text('')
            path = root / 'trace.txt'
            path.write_text(''.join(trace))

            def report():
                (root / 'feedback-run.jsonl').write_text(''.join(json.dumps(x)+'\n' for x in feedback))
                return summarize(root, path)

            result = report()
            stages = result['first_pair_ms']
            self.assertNotIn('draw_without_network_ms', result)
            self.assertNotIn('draw_without_network_ms', result['by_policy'][0])
            self.assertNotIn('first_source_ms', result)
            self.assertEqual(stages['phone_to_send']['mean'], 10)
            self.assertEqual(stages['headset_to_prediction']['mean'], 16)
            self.assertEqual(stages['without_network']['mean'], 26)
            self.assertEqual(stages['without_network']['p95'], 20)
            self.assertEqual(stages['total']['p95']-stages['network']['p95'], 33)
            self.assertEqual(result['by_policy'][0]['without_network_ms'], stages['without_network'])
            self.assertEqual(result['by_policy'][0]['network_ms'], stages['network'])
            self.assertEqual(result['without_network_under_50ms'], 3)
            self.assertEqual(result['first_pairs_under_50ms'], 2)
            # Keep the display in the total but never reuse a previous
            # pair's local timing when either endpoint is unavailable.
            feedback[3]['received_last_packet'] = 0
            feedback[4]['send_begin'] = 0
            result = report()
            self.assertEqual(result['first_pairs'], 3)
            self.assertEqual(result['first_pair_ms']['without_network']['count'], 1)
            self.assertEqual(result['without_network_under_50ms'], 1)
            self.assertEqual(result['by_policy'][0]['without_network_ms']['count'], 1)

    def test_draw_and_source_timings_follow_the_last_decoder_across_clock_updates(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            ms = 1_000_000
            eyes = self.stereo_packets(2)

            def write(name, data):
                (root / name).write_text(''.join(json.dumps(x)+'\n' for x in data))

            for eye in (0, 1):
                write(f'eye-{eye}-packets.jsonl', eyes[eye].values())
            # Both video frames encode the same source. Frame 0 is also
            # repeated across a policy change before frame 1 is first shown.
            source = dict(source_display_time_ns=110*ms, app_frame_id=7, app_delivered_ns=89*ms,
                          app_ready_ns=95*ms, app_latched_ns=97*ms)
            write('compositor-frames.jsonl', [dict(source, frame=0), dict(source, frame=1, app_latched_ns=197*ms)])
            feedback, trace = [], []
            for frame, t, policy in ((0, 370, 0), (0, 380, 1), (1, 469, 1)):
                trace.append(f'xr {t*ms} {10*ms} {frame} {policy} 0 0 0 1 2 3 4 5 6 7 8 9 10 11 12 13\n')
                for eye in (0, 1):
                    packet = eyes[eye][frame]
                    offset = (210+2*eye)*ms
                    end = packet['received_ns']+offset
                    feedback.append(dict(frame=frame, eye=eye, encode_begin=packet['pts_us']*1000+offset,
                                         encode_end=end, send_begin=end+2*ms, received_last_packet=end+12*ms,
                                         received_from_decoder=(t-5+(eye != frame))*ms, blitted=(t-2)*ms,
                                         predicted_display_time=t*ms))
            path = root / 'trace.txt'
            path.write_text(''.join(trace))
            write('feedback-run.jsonl', feedback)
            result = summarize(root, path)
            # Eye 1 finishes decoding last on frame 0, despite eye 0's
            # later phone output. Draw to prediction costs 19+2+28 ms.
            self.assertEqual(result['by_policy'][0]['without_network_ms']['mean'], 50)
            self.assertEqual(result['by_policy'][0]['without_network_under_50ms'], 0)
            self.assertEqual(result['by_policy'][0]['draw_without_network_ms']['mean'], 49)
            self.assertEqual(result['by_policy'][0]['draw_without_network_under_50ms'], 1)
            self.assertEqual(result['by_policy'][1]['draw_without_network_ms']['mean'], 50)
            self.assertEqual(result['by_policy'][1]['draw_without_network_under_50ms'], 0)
            self.assertEqual(result['draw_without_network_ms']['count'], 2)
            self.assertEqual(result['draw_without_network_ms']['mean'], 49.5)
            self.assertEqual(result['draw_without_network_under_50ms'], 1)
            stages = result['first_source_ms']
            self.assertEqual(stages['delivered_without_network']['count'], 1)
            self.assertEqual({k: v['mean'] for k, v in stages.items()}, dict(
                delivered_to_ready=6, ready_to_latch=2, latch_to_draw=2,
                draw_without_network=49, delivered_without_network=59))
            # Never substitute a later encoding if the first lacks timing.
            write('compositor-frames.jsonl', [dict(source, frame=0, app_ready_ns=0), dict(source, frame=1)])
            self.assertNotIn('first_source_ms', summarize(root, path))
            write('compositor-frames.jsonl', [dict(source, frame=0, app_ready_ns=98*ms)])
            with self.assertRaisesRegex(ValueError, 'application timestamps'):
                summarize(root, path)
            write('compositor-frames.jsonl', [])
            feedback[1]['encode_end'] += 1
            write('feedback-run.jsonl', feedback)
            with self.assertRaisesRegex(ValueError, 'Encoder interval'):
                summarize(root, path)

    def test_time_windows_keep_gaps_and_do_not_count_repeats_as_first_displays(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            for eye in (0, 1):
                (root / f'eye-{eye}-packets.jsonl').write_text('{"frame":0,"pts_us":1}\n')
            (root / 'compositor-frames.jsonl').write_text('{"frame":0,"source_display_time_ns":10}\n')
            predictions = [100_000_000, 1_100_000_000, 3_100_000_000]
            path = root / 'trace.txt'
            path.write_text(''.join(f'xr {t} 10000000 0 0 0 0 0 1 2 3 4 5 6 7 8 9 10 11 12 13\n'
                                    for t in predictions))
            (root / 'feedback-run.jsonl').write_text(''.join(
                json.dumps(dict(frame=0, eye=eye, encode_begin=30, encode_end=40, send_begin=50,
                                received_last_packet=60, received_from_decoder=70,
                                blitted=80, predicted_display_time=t))+'\n'
                for t in predictions for eye in (0, 1)))
            windows = summarize(root, path, window_seconds=1)['by_elapsed_seconds']
            self.assertEqual(list(windows), [0, 1, 3])
            self.assertEqual(windows[0]['sources'], 1)
            self.assertEqual(windows[0]['feedback_source_fps'], 1)
            self.assertEqual(windows[1]['matched_seconds'], 0.01)
            self.assertIsNone(windows[1]['without_network_ms'])
            self.assertEqual(windows[1]['feedback_source_fps'], 0)
            self.assertEqual(windows[3]['sources'], 0)
            self.assertTrue(windows[3]['partial'])
            self.assertIsNone(windows[3]['feedback_source_fps'])
            with self.assertRaisesRegex(ValueError, 'Time windows'):
                summarize(root, window_seconds=1)
            with self.assertRaisesRegex(ValueError, 'Time windows'):
                summarize(root, path, window_seconds=0)

    def test_elapsed_fps_counts_feedback_without_trace_and_includes_stalls(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            for eye in (0, 1):
                (root / f'eye-{eye}-packets.jsonl').write_text(''.join(
                    json.dumps(dict(frame=i, pts_us=i*1000))+'\n' for i in range(4)))
            (root / 'compositor-frames.jsonl').write_text(''.join(
                json.dumps(dict(frame=i, source_display_time_ns=i+1))+'\n' for i in range(4)))
            path = root / 'trace.txt'
            # One matched display, a trace without feedback, two displays
            # missing from logcat, then a repeat in the last partial window.
            path.write_text(''.join(f'xr {t} 10000000 {frame} 0 0 0 0 1 2 3 4 5 6 7 8 9 10 11 12 13\n'
                                    for t, frame in [(100, 0), (200, 3), (2_500_000_100, 2)]))
            (root / 'feedback-run.jsonl').write_text(''.join(
                json.dumps(dict(frame=frame, eye=eye, encode_begin=30, encode_end=40, send_begin=50,
                                received_last_packet=49 if frame == 1 else 60, received_from_decoder=70,
                                blitted=80, predicted_display_time=t))+'\n'
                for t, frame in [(100, 0), (300, 1), (1_000_000_100, 2), (2_500_000_100, 2)] for eye in (0, 1)))
            result = summarize(root, path, window_seconds=1)
            self.assertEqual(result['unmatched_feedback'], 1)
            self.assertEqual(result['unmatched_trace'], 2)
            self.assertEqual(result['negative_network_samples'], 1)
            windows = result['by_elapsed_seconds']
            self.assertEqual(windows[0]['source_fps'], 100)
            self.assertEqual(windows[0]['feedback_source_fps'], 2)
            self.assertEqual(windows[0]['feedback_slots'], 2)
            self.assertEqual(windows[1]['feedback_source_fps'], 1)
            self.assertIsNone(windows[1]['source_fps'])
            self.assertEqual(windows[2]['feedback_sources'], 0)
            self.assertEqual(windows[2]['elapsed_seconds'], 0.5)
            self.assertIsNone(windows[2]['feedback_source_fps'])

    def test_traffic_requires_two_confirmed_eyes(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            path = root / 'traffic-run.jsonl'
            rows = [(0, 0, 0), (0, 1, 0), (1, 0, 34), (2, 0, 0), (2, 1, 34),
                    (3, 0, -1), (3, 1, -1), (4, 1, 34), (4, 0, 34)]
            path.write_text(''.join(json.dumps(dict(frame=i, eye=e, dscp=m))+'\n' for i, e, m in rows))
            self.assertEqual(traffic_frames(root, 0), {0})
            self.assertEqual(traffic_frames(root, 34), {4})
            path.write_text(path.read_text()*2)
            with self.assertRaises(ValueError):
                traffic_frames(root, 0)

    def test_repeats_and_fence_association(self):
        with TemporaryDirectory() as folder:
            path = Path(folder) / 'sample.txt'
            real = 'xr 10000000 10000000 8 1 1 0 0 1 2 3 4 5 6 7 8 9 10 11 12 13'
            repeat = 'xr 10000000 10000000 8 1 0 1 1 1 2 3 4 5 6 0 0 0 0 0 12 13'
            path.write_text('--------- beginning of main\n' + real + '\ngpu 10000000 14 15 500000\n' +
                            repeat + '\n' + repeat.replace('xr 10000000', 'xr 20000000') + '\n')
            report = receiver_timing(trace_rows(path))
            self.assertEqual(report['slots'], 2)
            self.assertEqual(report['bursts'], 1)
            self.assertEqual(report['reuses'], 1)
            self.assertEqual(report['ms']['gpu']['mean'], .5)
            self.assertEqual(report['ms']['projection_gpu_per_slot']['mean'], .25)
            self.assertEqual(report['missing_gpu'], 0)
            self.assertEqual(report['ms']['acquire']['count'], 1)
            self.assertEqual(report['hz'], {100: 2})
            self.assertNotIn('waits', selection_timing(trace_rows(path).values()))
            path.write_text(real + ' 1 0\n' + repeat.replace('xr 10000000', 'xr 20000000') + ' 1 1\n' +
                            real.replace('xr 10000000 10000000 8 1 1 0', 'xr 30000000 10000000 8 1 0 1') + ' 0 1\n')
            selection = selection_timing(trace_rows(path).values())
            self.assertEqual(selection['waits'], 2)
            self.assertEqual(selection['waits_with_pair'], 1)
            self.assertEqual(selection['waited_selection_ms']['count'], 2)
            self.assertEqual(selection['blur_repeats'], 2)
            self.assertEqual(selection['blur_reuses'], 1)
            self.assertEqual(selection['repeats'], 2)
            self.assertEqual(selection['reuses'], 1)
            report = receiver_timing(trace_rows(path))
            self.assertEqual(report['missing_gpu'], 2)
            self.assertEqual(report['ms']['projection_gpu_per_slot']['count'], 1)
            self.assertEqual(report['ms']['projection_gpu_per_slot']['mean'], 0)
            path.write_text(real + ' 1\n')
            with self.assertRaises(ValueError):
                trace_rows(path)
            path.write_text(real + '\n' + repeat.replace(' 8 1 ', ' 9 1 ') + '\n')
            with self.assertRaises(ValueError):
                trace_rows(path)

    def test_post_submit_work_and_missing_intervals(self):
        with TemporaryDirectory() as folder:
            path = Path(folder) / 'sample.txt'

            def xr(i):
                return 'xr {} 10000000 {} 0 0 0 0 {}\n'.format(
                    (i+1)*10_000_000, i, ' '.join(str(i*10_000_000+j) for j in range(1, 14)))

            post = 'post 10000000 30 3000030 3000040 4000040\n'
            path.write_text(xr(0)+post+'gpu 10000000 31 32 33\n'+xr(1)+
                            'post 20000000 0 0 12000000 14000000\n'+xr(2))
            slots = trace_rows(path)
            result = receiver_timing(slots)
            self.assertEqual(result['post_slots'], 2)
            self.assertEqual(result['ms']['read_actions']['mean'], 1.5)
            self.assertEqual(result['ms']['feedback_send']['count'], 1)
            self.assertEqual(result['ms']['end_to_next_wait']['count'], 2)
            self.assertEqual(result['longest_end_to_next_wait'],
                             dict(ms=10, feedback_send_ms=3, read_actions_ms=1))
            # Do not bridge a policy or visibility filter.
            del slots[20_000_000]
            self.assertIsNone(receiver_timing(slots)['longest_end_to_next_wait'])
            path.write_text(xr(0)+xr(0)+post+xr(1))
            self.assertEqual(receiver_timing(trace_rows(path))['post_slots'], 0)
            for invalid in ('30 20 40 50', '0 30 40 50', '20 50 40 60', '0 0 40 30', '1 2'):
                path.write_text(xr(0)+'post 10000000 '+invalid+'\n')
                with self.assertRaises(ValueError):
                    trace_rows(path)

    def test_comparison_counts_only_complete_observations(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)

            def write(name, data):
                (root / name).write_text(''.join(json.dumps(row) + '\n' for row in data))

            for eye in (0, 1):
                write(f'eye-{eye}-packets.jsonl', (
                    dict(frame=i, pts_us=i*10000, direct=int(i != 2), fenced=eye if i == 4 else 1,
                         operating_hz=120 if i == 3 or eye else 72,
                         flags=int(i == 0 or (i == 1 and eye)))
                    for i in range(6)))
            write('compositor-frames.jsonl', (dict(frame=i, source_display_time_ns=i+1) for i in range(6)))
            (root / 'visible-ranges.json').write_text('{"half_open_frame_ranges":[[0,5]]}')
            trace = root / 'sample.txt'
            trace.write_text(''.join(f'xr {t} 10000000 {i} {int(t>10000000)} 0 0 0 1 2 3 4 5 6 7 8 9 10 11 12 13\n'
                                     for i, t in [(0, 10000000), (0, 20000000), (3, 300000000)]))
            write('feedback-run.jsonl', (
                dict(eye=eye, frame=i, predicted_display_time=t, received_last_packet=3000003,
                     received_first_packet=1000003 if i == 0 else 0,
                     received_from_decoder=0 if i == 1 and eye else 4000000, blitted=5000000 if t else 0,
                     encode_begin=1, encode_end=2, send_begin=3)
                for i, t in [(0, 10000000), (0, 20000000), (1, 0), (3, 300000000)] for eye in (0, 1)))
            result = summarize(root, trace, fenced=1, direct=1)
            self.assertEqual(summarize(root, trace, operating_hz=120)['encoded_pairs'], 1)
            with self.assertRaisesRegex(ValueError, 'No complete encoded pairs'):
                summarize(root, trace, operating_hz=72)
            self.assertEqual(result['encoded_pairs'], 3)
            self.assertEqual(result['received_pairs'], 3)
            self.assertEqual(result['decoded_pairs'], 2)
            self.assertEqual(result['first_pairs'], 2)
            self.assertEqual(result['first_pair_ms']['without_network']['count'], 2)
            self.assertEqual(result['by_policy'][1]['without_network_ms']['count'], 1)
            self.assertEqual(result['first_pairs_under_50ms'], 1)
            self.assertEqual(result['first_pair_ms']['send_to_first_packet']['count'], 1)
            self.assertEqual(result['first_pair_ms']['send_to_first_packet']['mean'], 1)
            self.assertEqual(result['first_pair_ms']['first_to_last_packet']['mean'], 2)
            self.assertEqual(result['delivery']['pictures']['key']['encoded'], 3)
            self.assertEqual(result['delivery']['pictures']['key']['decoded'], 2)
            self.assertEqual(result['delivery']['pairs']['one']['displayed'], 0)
            self.assertEqual(result['delivery']['pairs']['both']['displayed'], 1)
            self.assertEqual(result['delivery']['pairs']['neither']['displayed'], 1)
            self.assertEqual(result['receiver']['slots'], 3)
            self.assertEqual(result['by_policy'][0]['source_fps'], 100)
            self.assertEqual(result['by_policy'][1]['source_fps'], 50)
            self.assertEqual(result['by_policy'][1]['total_ms']['count'], 1)
            self.assertEqual(result['by_policy'][0]['first_pairs_under_50ms'], 1)
            self.assertEqual(result['by_policy'][1]['first_pairs_under_50ms'], 0)
            self.assertEqual(result['gaps_over_100ms'], 0)
            self.assertEqual(result['encoded_source_fps'], 100)
            self.assertEqual(result['source_fps'], 66.667)
            # A refresh change can occur during a repeat. Count the new
            # period in that group without crediting a second first display.
            trace.write_text(trace.read_text().replace(' 10000000 0 1 ', ' 12500000 0 1 ')
                             .replace(' 10000000 3 1 ', ' 12500000 3 1 '))
            rates = summarize(root, trace, fenced=1, direct=1)['by_hz']
            self.assertEqual(rates[100]['slots'], 1)
            self.assertEqual(rates[80]['slots'], 2)
            self.assertEqual(rates[80]['source_fps'], 40)
            self.assertEqual(rates[80]['without_network_ms']['count'], 1)
            write('traffic-run.jsonl', (dict(eye=e, frame=i, dscp=34 if i in (0, 2, 5) or e else 0)
                                        for i in range(6) for e in (0, 1)))
            marked = summarize(root, trace, dscp=34, direct=1)
            self.assertEqual(marked['encoded_pairs'], 1)
            self.assertEqual(marked['first_pairs'], 1)
            self.assertEqual(marked['receiver']['slots'], 2)
            with self.assertRaisesRegex(ValueError, 'No complete encoded pairs'):
                summarize(root, trace, dscp=0)

    def test_incomplete_picture_and_absent_feedback_are_distinct(self):
        packets = [[dict(flags=1), dict(flags=1)], [dict(flags=0), dict(flags=0)]]
        args = ({0, 1}, ({0, 1}, {0}), ({1}, {0}), (set(), set()), set())
        delivery = delivery_by_frame_type(packets, *args)
        self.assertEqual(delivery['pictures']['key']['incomplete'], 1)
        self.assertEqual(delivery['pictures']['non_key']['no_feedback'], 1)
        self.assertEqual(delivery['pairs']['one'], dict(encoded=2, no_feedback=1, incomplete=1,
                                                       received=0, decoded=0, displayed=0))
        del packets[0][1]['flags']
        self.assertIsNone(delivery_by_frame_type(packets, *args))

    def test_slowest_eye_can_change(self):
        def packet(start, end):
            return dict(draw_ns=start, dispatch_ns=3, wait_ns=4, ready_ns=5, qbuf_ns=6, dqbuf_ns=7,
                        received_ns=end, depth=1, limit=3, direct=0, fenced=1)
        eyes = [{0: packet(1, 8000001), 1: packet(1, 9000001)},
                {0: packet(2, 10000001), 1: packet(2, 7000001)}]
        self.assertEqual(v4l2_timing(eyes, {0, 1})['pair_ms']['mean'], 9.5)
        self.assertEqual(v4l2_timing(eyes, {1})['pair_ms']['mean'], 9)
        eyes[0][0]['dqbuf_ns'] = 1
        with self.assertRaises(ValueError):
            v4l2_timing(eyes, {0})


if __name__ == '__main__':
    unittest.main()
