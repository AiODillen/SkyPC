#!/usr/bin/env python3
"""Inspect an EOS_UI_GLYPH_TRACE at a frame; optionally audit copied foreground bits against main RAM.

Trace/RAM/image outputs contain game data and must stay outside git. No Unicode/control-code interpretation occurs.
The PNG preview needs Pillow; parsing and pixel auditing use only the standard library.
"""
import argparse
import json
import struct
from pathlib import Path


def pages_at(path, frame):
    pages = {}
    for line in Path(path).open():
        if not line.endswith("\n"):  # A live trace can end in a buffered partial record.
            break
        words = line.split()
        if not words:
            continue
        event_frame, slot = int(words[1]), int(words[2])
        if event_frame > frame:
            break
        if words[0] == "D":
            pages.pop(slot, None)
        elif words[0] == "P":
            pages[slot] = dict(frame=event_frame, generation=int(words[3]), from_clear=bool(int(words[4])),
                               unsupported=bool(int(words[5])), expected=int(words[6]), glyphs=[])
        elif words[0] == "G":
            if slot not in pages or len(words) != 12:
                raise ValueError("glyph outside a complete page record")
            record = bytes.fromhex(words[11])
            if len(record) != 28:
                raise ValueError("invalid glyph record length")
            pages[slot]["glyphs"].append(dict(x=int(words[3]), y=int(words[4]), requested=int(words[5], 16),
                colour=int(words[6]), advance=int(words[7]), mode=int(words[8]), height=int(words[9]),
                shadow=bool(int(words[10])), record=record))
    for page in pages.values():
        if page["expected"] != len(page["glyphs"]):
            raise ValueError("incomplete page group (wait for a complete frame or close the process)")
    return pages


def foreground(page, width=256, height=192):
    pixels = {}
    for glyph in page["glyphs"]:
        if not 0 < glyph["height"] <= 12:
            raise ValueError("unsupported glyph height")
        for dy in range(glyph["height"]):
            row = struct.unpack_from("<H", glyph["record"], 4 + dy * 2)[0]
            y = glyph["y"] + dy
            for dx in range(12):
                x = glyph["x"] + dx
                if row & (1 << dx) and 0 <= x < width and 0 <= y < height:
                    pixels[x, y] = glyph["colour"]
    return pixels


def audit(page, ram, slot):
    if len(ram) != 0x400000 or not 0 <= slot < 20:
        raise ValueError("expected 4 MiB main RAM and a valid window slot")
    window = 0x2A921C + slot * 0xE0
    if not ram[window + 0xB6]:
        raise ValueError("window is no longer allocated")
    columns, rows = ram[window + 6:window + 8]
    start = struct.unpack_from("<I", ram, window + 0x14)[0] - 0x02000000
    if not columns or not rows or not 0 <= start <= len(ram) - columns * rows * 64:
        raise ValueError("invalid tile buffer")
    expected = foreground(page, columns * 8, rows * 8)
    wrong = []
    for (x, y), colour in expected.items():
        offset = start + ((y // 8) * columns + x // 8) * 64 + (y % 8) * 8 + x % 8
        if ram[offset] != colour:
            wrong.append((x, y, colour, ram[offset]))
    return dict(foreground_pixels=len(expected), mismatches=len(wrong), first_mismatches=wrong[:8])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("frame", type=int)
    parser.add_argument("--slot", type=int)
    parser.add_argument("--ram", type=Path, help="dump from exactly the requested frame")
    parser.add_argument("--out", type=Path, help="256x192 monochrome foreground preview, one slot required")
    args = parser.parse_args()
    pages = pages_at(args.trace, args.frame)
    if args.slot is not None:
        pages = {args.slot: pages[args.slot]}
    result = {}
    failed = False
    for slot, page in pages.items():
        summary = {k: v for k, v in page.items() if k != "glyphs"}
        summary["glyphs"] = len(page["glyphs"])
        summary["distinct_assets"] = len({(g["mode"], g["height"], g["shadow"], g["record"]) for g in page["glyphs"]})
        if args.ram and page["glyphs"]:
            summary["audit"] = audit(page, args.ram.read_bytes(), slot)
            failed |= summary["audit"]["mismatches"] > 0
        result[slot] = summary
    if args.out:
        if args.slot is None:
            parser.error("--out requires --slot")
        from PIL import Image
        image = Image.new("L", (256, 192))
        for position in foreground(pages[args.slot]):
            image.putpixel(position, 255)
        image.save(args.out)
    print(json.dumps(result, indent=2))
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
