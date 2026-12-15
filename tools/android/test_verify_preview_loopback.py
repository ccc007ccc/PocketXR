#!/usr/bin/env python3
"""Offline failure cases for the phone preview verifier. No phone or game is used."""
import json
from pathlib import Path
import tempfile
import unittest

import numpy as np
from PIL import Image

from verify_runtime_capture import verify
from verify_preview_loopback import (HEIGHT, WIDTH, SHOTS_PER_MODE, check_telemetry,
                                     compare_shot, index_shots, match_packets, read_tag)


def eye_image(frame, eye):
    rgb = np.full((HEIGHT, WIDTH, 3), 110, np.uint8)
    tag = 1 | (eye << 2) | (frame << 3)
    tag |= (tag.bit_count() % 2) << 15
    for bit in range(16):
        x = int((bit + 1.5) * WIDTH / 40)
        rgb[18:23, x-2:x+3] = 255 * ((tag >> bit) & 1)
    return rgb


class PreviewImages(unittest.TestCase):
    def test_local_peer_does_not_count_as_headset(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            (directory / 'run-summary.json').write_text(json.dumps({'success': True, 'mode': 'remote'}))
            (directory / 'compositor-summary.json').write_text('{}')
            for host in ('127.0.0.1', '::1'):
                (directory / 'stream-profile.json').write_text(json.dumps({'headset_address': host}))
                with self.assertRaisesRegex(RuntimeError, 'local loopback'):
                    verify(directory, 30, 3, require_remote=True)

    def test_eye_parity_and_orientation(self):
        picture = eye_image(237, 1)
        self.assertEqual(read_tag(picture, 1), 237)
        for image, eye in [(picture, 0), (picture[::-1], 1), (picture[:, ::-1], 1)]:
            with self.assertRaises(RuntimeError):
                read_tag(image, eye)
        picture[20, int(4.5 * WIDTH / 40)] ^= 255
        with self.assertRaisesRegex(RuntimeError, 'damaged'):
            read_tag(picture, 1)

    def test_frozen_preview(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            shots = [dict(mode=mode, index=i, start_ns=i*10, end_ns=i*10+1)
                     for mode in (1, 2) for i in range(SHOTS_PER_MODE)]
            (directory / 'shots.json').write_text(json.dumps(shots))
            for i in (0, 1):
                Image.fromarray(eye_image(85, 1)).save(directory / f'preview-1-{i}.png')
            with self.assertRaisesRegex(RuntimeError, 'Frozen'):
                index_shots(directory)

    def test_damaged_pixels_with_intact_tag(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            shot = {'file': 'right.png', 'mode': 1}
            image = eye_image(381, 1)
            Image.fromarray(image).save(directory / shot['file'])
            decoded = np.concatenate((eye_image(381, 0), image), axis=1)
            self.assertGreater(compare_shot(directory, shot, decoded)['right'], 30)
            decoded[100:300, WIDTH:] = 0
            with self.assertRaisesRegex(RuntimeError, 'PSNR'):
                compare_shot(directory, shot, decoded)

    def test_target_mismatch_and_no_shutdown(self):
        samples = [dict(mode=mode, requested=(30, 40, 20)[mode], preview_mode=mode,
                        preview_fps=24 if mode else 0, preview_limit=24 if mode else 0,
                        encoder_target=target, rejected_target=0)
                   for mode, target in [(1, 20), (1, 40), (2, 20), (0, 30)]]
        check_telemetry(samples, samples)
        samples[-1]['preview_fps'] = 1
        with self.assertRaisesRegex(RuntimeError, 'shutdown'):
            check_telemetry(samples, samples)
        samples[-1]['preview_fps'] = 0
        samples[2]['encoder_target'] = 40
        with self.assertRaisesRegex(RuntimeError, 'target'):
            check_telemetry(samples, samples)


class PacketRecovery(unittest.TestCase):
    def setUp(self):
        self.units = [b'config', bytes([0, 0, 1, 40, 1]), b'inter1', b'inter2', bytes([0, 0, 1, 38, 2]), b'inter4']
        self.encoded = b''.join(self.units)
        self.rows = [dict(frame=i-1, flags=flag, offset=sum(map(len, self.units[:i])), bytes=len(self.units[i]))
                     for i, flag in enumerate((2, 1, 0, 0, 1, 0))]

    def test_lossless_and_recovery(self):
        _, drops, recovery = match_packets(self.rows, self.encoded, self.encoded)
        self.assertEqual((drops, recovery), ([], []))
        peer = b''.join(self.units[:2] + self.units[4:])
        _, drops, recovery = match_packets(self.rows, self.encoded, peer)
        self.assertEqual((drops, recovery), ([1, 2], [3]))

    def test_incomplete_reordered_or_corrupt_stream(self):
        for data in (self.encoded[:-1], self.encoded[:-6], self.encoded + b'junk',
                     self.encoded.replace(b'inter1', b'inter0'), self.encoded[1:],
                     self.encoded.replace(b'inter1inter2', b'inter2inter1')):
            with self.assertRaises(RuntimeError):
                match_packets(self.rows, self.encoded, data)

    def test_missing_reference_and_fake_keyframe(self):
        peer = b''.join(self.units[:2] + self.units[3:])
        for flags in (0, 1):
            self.rows[3]['flags'] = flags
            with self.assertRaisesRegex(RuntimeError, 'without HEVC IDR'):
                match_packets(self.rows, self.encoded, peer)


if __name__ == '__main__':
    unittest.main()
