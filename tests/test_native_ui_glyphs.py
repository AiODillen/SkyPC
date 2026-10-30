"""Synthetic trace/RAM/VRAM regression; no ROM, Pillow or game data required."""
import importlib.util
import struct
import tempfile
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location("glyphs", Path(__file__).parents[1]/"tools/native_ui_glyphs.py")
glyphs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(glyphs)


class GlyphTraceTest(unittest.TestCase):
    def fixture(self):
        record = bytearray(28)
        record[0], record[2], record[4] = 65, 2, 3
        g = f"1 0 7 7 41 23 2 0 1 0 {record.hex()} order=0"
        i = "1 0 8 7 1 1 1 1 00 order=1"
        ram, vram = bytearray(0x400000), bytearray(256)
        window = 0x2a921c
        ram[window+0xb6] = 2
        ram[window+6:window+8] = b"\2\2"
        struct.pack_into("<I", ram, window+0x14, 0x02100000)
        struct.pack_into("<I", ram, window+0x18, 0x06000000)
        vram[63] = 23
        ram[0x100000:0x100100] = vram
        ram[0x100000+122] = 25  # Later CPU-only glyph at x=10,y=7, across the tile boundary.
        digest = 14695981039346656037
        for byte in vram:
            digest = ((digest ^ byte)*1099511628211) & 0xffffffffffffffff
        trace = (f"P 1 0 1 1 0 1 reveal=1 screen=0 icons=1\nG {g}\nI {i}\n"
                 f"C 1 0 1 16 16 0 1 {digest:016x} 1 1 clear=1 unsupported=0\nJ {g}\nB {i}\n"
                 f"P 2 0 1 1 0 2 reveal=2 screen=0 icons=1\nG {g.replace('1 0', '2 0', 1)}\n"
                 f"G 2 0 10 7 41 25 2 0 1 0 {bytes(4).hex()}0100{bytes(22).hex()} order=2\n"
                 f"I {i.replace('1 0', '2 0', 1)}\nD 3 0\n")
        return trace, ram, vram

    def test_pending_commit_order_and_full_raster(self):
        trace, ram, vram = self.fixture()
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/"trace"
            path.write_text(trace)
            pending = glyphs.pages_at(path, 2)[0]
            committed = glyphs.pages_at(path, 2, True)[0]
            self.assertEqual(len(pending["glyphs"]), 2)
            self.assertEqual(len(committed["glyphs"]), 1)
            self.assertEqual(glyphs.foreground(committed)[8,7], 0)  # Bitmap zero erases an earlier glyph pixel.
            self.assertEqual(glyphs.audit(pending, ram, 0)["mismatches"], 0)
            result = glyphs.audit(committed, ram, 0, vram)
            self.assertEqual(result["mismatches"], 0)
            self.assertTrue(result["tile_hash_matches"])
            self.assertGreater(glyphs.audit(pending, ram, 0, vram)["mismatches"], 0)
            changed = bytearray(vram)
            changed[0] = 1
            self.assertFalse(glyphs.audit(committed, ram, 0, changed)["tile_hash_matches"])
            self.assertEqual(glyphs.pages_at(path, 3, True), {})
            self.assertEqual(glyphs.pages_at(path, 3), {})

    def test_malformed_and_legacy(self):
        trace, _, _ = self.fixture()
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/"trace"
            path.write_text(trace.replace("1 1 1 00 order=1", "1 2 1 00 order=1"))
            with self.assertRaises(ValueError):
                glyphs.pages_at(path, 1)
            record = bytearray(28)
            record[2] = 6
            path.write_text(f"P 1 0 1 1 0 1 reveal=1 screen=0\nG 1 0 0 0 41 23 6 0 11 0 {record.hex()}\n")
            self.assertEqual(len(glyphs.pages_at(path, 1)[0]["glyphs"]), 1)


if __name__ == "__main__":
    unittest.main()
