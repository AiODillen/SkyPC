#!/usr/bin/env python3
"""Synthetic records only: trace completeness, legacy compatibility and OAM validation."""
import importlib.util
import tempfile
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location('draws', Path(__file__).parents[1] / 'tools/native_ui_draws.py')
draws = importlib.util.module_from_spec(spec)
spec.loader.exec_module(draws)


class TraceTest(unittest.TestCase):
    def parse(self, contents):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'trace'
            path.write_text(contents)
            return draws.read_frame(path, 20), draws.stats(path)

    def test_owned_records_and_legacy(self):
        w, stats = self.parse('W 20 3 1 1 2 4 1 1 1 0 0 1 0 1\n'
                             + 'R 20 3 0 1 9 ' + '00' * 64 + '\n'
                             + 'O 20 3 1 127 12001000f80f\n'
                             + 'S 20 3 ' + '00' * 40 + '\n')
        self.assertEqual(w[3]['sprites'][0]['index'], 127)
        self.assertEqual(w[3]['sprites'][0]['tile'], 1016)
        self.assertEqual(stats['queue_index_differs_from_window_slot'], 1)
        self.assertEqual(stats['hardware_oam'], 1)
        legacy, _ = self.parse('W 20 3 1 1 2 4 0 0 0 0 0 0 0\n')
        self.assertEqual(legacy[3]['sprites'], [])

    def test_bad_or_incomplete_payloads(self):
        for record in ('', 'O 20 3 2 0 000000000000\n', 'O 20 3 0 128 000000000000\n',
                       'O 20 3 0 0 0000\n', 'O 20 3 0 0 000000000000'):
            with self.subTest(record=record):
                with self.assertRaises(ValueError):
                    self.parse('W 20 3 1 1 2 4 0 0 0 0 0 0 0 1\n' + record)


if __name__ == '__main__':
    unittest.main()
