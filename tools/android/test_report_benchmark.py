#!/usr/bin/env python3
"""Verify WiVRn accounting with partial, repeated and reordered feedback."""
import json
from pathlib import Path
import tempfile
import unittest

from report_benchmark import stage_timings, stereo_feedback, summarize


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


if __name__ == '__main__':
    unittest.main()
