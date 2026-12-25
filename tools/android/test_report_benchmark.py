#!/usr/bin/env python3
"""Verify local Quest samples and WiVRn accounting with partial or repeated feedback."""
import json
from pathlib import Path
import tempfile
import unittest

from collect_quest_metrics import parse, report
from report_benchmark import stage_timings, stereo_feedback, summarize


class QuestReport(unittest.TestCase):
    def test_warmup_and_halves_use_elapsed_time(self):
        with tempfile.TemporaryDirectory() as temp:
            log = Path(temp) / 'metrics.log'
            samples = [(0, 1, 72), (2, 73, 72), (3, 60, 72), (4, 50, 72), (7, 0, 90), (12, 90, 90)]
            lines = [f'{100+t}.000 123 456 I VrApi : FPS={fps}/{hz},Lat=1\n' for t, fps, hz in samples]
            log.write_text('--------- beginning of main\n' + ''.join(lines) + '113.000 FPS=7/')
            stats = report(log, 2)
            self.assertTrue(stats['single_pid_verified'])
            self.assertEqual(stats['skipped_samples'], 1)
            self.assertEqual(stats['invalid_records'], 1)
            self.assertEqual((stats['samples'], stats['span_seconds'], stats['max_gap_seconds']), (5, 10, 5))
            self.assertEqual(stats['refresh_hz'], {'72': 3, '90': 2})
            self.assertEqual(stats['over_refresh_samples'], 1)
            self.assertEqual(stats['reported_fps'], dict(mean=54.6, p1=0, p5=0, p50=60))
            self.assertEqual(stats['first_half']['samples'], 3)
            self.assertEqual(stats['second_half']['reported_fps']['mean'], 45)
            self.assertFalse(stats['performance_gain_established'])
            self.assertFalse(stats['same_world_verified'])
            self.assertNotIn('sdk_fields_raw', json.dumps(stats))
            journal = Path(temp) / 'quest-metrics.jsonl'
            journal.write_text(''.join(json.dumps(dict(parse(line), pid=123))+'\n' for line in lines) + '{"fps"')
            self.assertEqual(report(journal, 2), stats)

    def test_invalid_records_and_process_changes(self):
        with tempfile.TemporaryDirectory() as temp:
            log = Path(temp) / 'metrics.log'
            line = '100.000 123 456 I VrApi : FPS=58.5/72\n'
            later = line.replace('100.', '101.')
            for text in ('100.000 FPS=4..5/72\n101.000 FPS=5/0\n', line, line+line, later+line,
                         line+later.replace('123', '789')):
                log.write_text(text)
                with self.assertRaises(ValueError):
                    report(log)
            log.write_text(line+later)
            self.assertIsNone(report(log)['first_half']['max_gap_seconds'])
            for skip in (-1, float('nan'), 1):
                with self.assertRaises(ValueError):
                    report(log, skip)
            journal = Path(temp) / 'quest-metrics.jsonl'
            rows = [parse(line), {}, dict(parse(line), fps=float('nan')), dict(parse(line), fps=True), parse(later)]
            journal.write_text('\n'.join(map(json.dumps, rows)))
            stats = report(journal)
            self.assertEqual(stats['invalid_records'], 3)
            self.assertFalse(stats['single_pid_verified'])


class StereoReport(unittest.TestCase):
    def test_excess_excludes_a_game_pause(self):
        ms = 1_000_000
        compositions = [dict(frame=i, source_display_time_ns=i+1) for i in range(4)]
        slots = {t*ms: {0: i, 1: i} for i, t in enumerate([100, 400, 480, 600])}
        feedback = {(eye, i): dict(encode_begin=t*ms) for eye in (0, 1)
                    for i, t in enumerate([10, 310, 330, 350])}
        del feedback[1, 3]
        result = stereo_feedback(slots, compositions, feedback)
        self.assertEqual(result['stereo_intervals_compared'], 2)
        self.assertEqual(result['stereo_intervals_over_50ms_excess'], 1)
        self.assertEqual(result['stereo_interval_excess_ms']['p50'], 0)

    def test_reuse_regression_and_pair_latency(self):
        ms = 1_000_000
        frames = [dict(frame=i, source_display_time_ns=i+1) for i in range(3)]
        slots = {t*ms: dict(enumerate(pair)) for t, pair in (
            (100, (0, 0)), (110, (0, 0)), (120, (1,)), (130, (1, 2)),
            (180, (1, 1)), (190, (0, 0)), (200, (2, 2)))}
        feedback = {(eye, i): dict(encode_begin=(60+eye+10*i)*ms,
                                    received_last_packet=(80+eye+75*i)*ms)
                    for i in (0, 1) for eye in (0, 1)}
        result = stereo_feedback(slots, frames, feedback)
        for counter in ('incomplete_eye_slots', 'mismatched_eye_slots',
                        'repeated_stereo_slots', 'regressed_stereo_slots'):
            self.assertEqual(result[counter], 1)
        self.assertEqual(result['unique_displayed_sources'], 3)
        self.assertEqual(result['stereo_encode_to_first_predicted_display_ms']['p50'], 40)
        self.assertEqual(result['last_packet_gaps_during_over_50ms_excess_ms']['p50'], 75)

    def test_incomplete_or_reversed_stage(self):
        stages = stage_timings({0: dict(send_begin=1, received_last_packet=4_000_001),
                                1: dict(send_begin=10, received_last_packet=5),
                                2: dict(received_last_packet=4_000_001)})
        self.assertEqual(stages['send_to_last_packet']['samples'], 1)
        self.assertEqual(stages['send_to_last_packet']['ms']['p95'], 4)
        self.assertIsNone(stages['decode']['ms'])

    def test_image_check_is_not_a_benchmark(self):
        with tempfile.TemporaryDirectory() as temp:
            d = Path(temp)
            (d / 'run-summary.json').write_text('{"image_check":true}')
            with self.assertRaisesRegex(RuntimeError, 'Image-only'):
                summarize(d, 10)

    def test_only_matched_stereo_and_unique_sources(self):
        compositions = [dict(frame=i, source_display_time_ns=source)
                        for i, source in enumerate([0, 101, 101, 102, 103])]
        slots = {i * 10_000_000: dict(enumerate(eyes)) for i, eyes in enumerate([
            (0, 0), (1, 1), (1, 1), (2, 2), (3, 4), (4,), (4, 4)])}
        result = stereo_feedback(slots, compositions)
        self.assertEqual(result['unique_stereo_frames'], 4)
        self.assertEqual(result['unique_displayed_sources'], 2)
        self.assertEqual(result['displayed_source_fps'], 20)
        self.assertIsNone(stereo_feedback({}, compositions)['displayed_source_fps'])

    def test_first_display_and_reconnect(self):
        with tempfile.TemporaryDirectory() as temp:
            d = Path(temp)
            (d / 'run-summary.json').write_text('{"observation_seconds":10}')
            (d / 'compositor-frames.jsonl').write_text(
                '{"frame":1,"display_time_ns":10,"source_display_time_ns":1}\n{"partial"')
            for i in (0, 1):
                reports = [dict(eye=eye, frame=1, encode_begin=10_000_000,
                                received_from_decoder=30_000_000, predicted_display_time=t)
                           for eye in (1, 0) for t in (70_000_000, 0, 50_000_000)]
                (d / f'feedback-{i}.jsonl').write_text('\n'.join(map(json.dumps, reports)))
            result = summarize(d, 10)
            self.assertEqual(result['predicted_display_samples'], 4)
            self.assertEqual(result['encode_submission_to_predicted_display_ms']['p95'], 40)
            self.assertEqual(len(result['wivrn_display_sessions']), 2)
            self.assertFalse(result['remote_duration_gate_passed'])

    def test_duration_requires_distinct_sources_in_one_session(self):
        with tempfile.TemporaryDirectory() as temp:
            d = Path(temp)
            (d / 'run-summary.json').write_text('{"observation_seconds":15,"offline_test":false}')
            (d / 'transport-summary.json').write_text('{"connection_generations":1}')
            (d / 'compositor-frames.jsonl').write_text(
                '{"frame":0,"display_time_ns":1,"source_display_time_ns":1}\n'
                '{"frame":1,"display_time_ns":2,"source_display_time_ns":2}\n')

            def capture(last_frame, gap):
                entries = [dict(eye=eye, frame=i, predicted_display_time=t)
                           for i, t in ((0, 1), (last_frame, 1+gap)) for eye in (0, 1)]
                (d / 'feedback-1.jsonl').write_text('\n'.join(map(json.dumps, entries)))
                return summarize(d, 10)

            self.assertFalse(summarize(d, 10)['remote_duration_gate_passed'])
            self.assertFalse(capture(0, 12_000_000_000)['remote_duration_gate_passed'])
            self.assertFalse(capture(1, 9_999_999_999)['remote_duration_gate_passed'])
            result = capture(1, 10_000_000_000)
            self.assertTrue(result['remote_duration_gate_passed'])
            self.assertEqual(result['wivrn_display_sessions'][0]['longest_source_gap_ms'], 10000)
            self.assertFalse(result['benchmark_complete'])
            (d / 'transport-summary.json').unlink()
            result = summarize(d, 10)
            self.assertTrue(result['single_session_source_span_met'])
            self.assertFalse(result['remote_duration_gate_passed'])
            (d / 'feedback-2.jsonl').write_bytes((d / 'feedback-1.jsonl').read_bytes())
            self.assertFalse(summarize(d, 10)['single_session_source_span_met'])

    def test_disconnect_summary_requires_matching_raw_feedback_and_one_connection(self):
        with tempfile.TemporaryDirectory() as temp:
            d = Path(temp)
            (d / 'run-summary.json').write_text('{"observation_seconds":15,"offline_test":false}')
            (d / 'compositor-frames.jsonl').write_text(
                '{"frame":0,"display_time_ns":1,"source_display_time_ns":1}\n'
                '{"frame":1,"display_time_ns":2,"source_display_time_ns":2}\n')
            journal = d / 'feedback-1.jsonl'
            # Decoder-only packets and repeats count toward the journal size.
            journal.write_text(''.join(json.dumps(dict(eye=e, frame=i, predicted_display_time=t))+'\n'
                for e in (0, 1) for i, t in ((0, 0), (0, 1), (0, 2), (1, 10_000_000_001))))
            path = d / 'transport-disconnect-summary.json'
            valid = dict(journal=journal.name, feedback_packets=8, displayed_feedback=6, connection_generations=1)

            def check(**changes):
                path.write_text(json.dumps(dict(valid, **changes)))
                return summarize(d, 10)

            self.assertEqual(summarize(d, 10)['transport_source'], 'missing')
            self.assertEqual(check()['transport_source'], 'disconnect')
            self.assertTrue(check()['remote_duration_gate_passed'])
            for changes in (dict(journal='feedback-2.jsonl'), dict(feedback_packets=4), dict(displayed_feedback=4)):
                result = check(**changes)
                self.assertEqual(result['transport_source'], 'unverified_disconnect')
                self.assertFalse(result['remote_duration_gate_passed'])
            for count in (0, 2, True, 1.0):
                self.assertFalse(check(connection_generations=count)['remote_duration_gate_passed'])
            (d / 'feedback-other.jsonl').write_text('')
            self.assertFalse(check()['remote_duration_gate_passed'])
            (d / 'transport-summary.json').write_text('{"connection_generations":2}')
            self.assertEqual(check()['transport_source'], 'final')
            self.assertFalse(check()['remote_duration_gate_passed'])


if __name__ == '__main__':
    unittest.main()
