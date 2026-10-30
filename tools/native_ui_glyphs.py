#!/usr/bin/env python3
"""Inspect an EOS_UI_GLYPH_TRACE at a frame; optionally audit copied foreground bits against main RAM.

Trace/RAM/image outputs contain game data and must stay outside git. No Unicode/control-code interpretation occurs.
The PNG preview needs Pillow; parsing and pixel auditing use only the standard library.
"""
import argparse
import json
import struct
from pathlib import Path


def pages_at(path, frame, committed=False):
    pages = {}
    with Path(path).open() as stream:
        for line in stream:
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
            elif words[0] == "P" and not committed:
                options = dict(w.split("=", 1) for w in words[7:] if "=" in w)
                pages[slot] = dict(frame=event_frame, generation=int(words[3]), from_clear=bool(int(words[4])),
                                   unsupported=bool(int(words[5])), expected=int(words[6]), glyphs=[], icons=[],
                                   expected_icons=int(options.get("icons", "0")))
            elif words[0] == "C" and committed:
                if int(words[3]) == 0:
                    pages.pop(slot, None)
                    continue
                options = dict(w.split("=", 1) for w in words[11:] if "=" in w)
                pages[slot] = dict(frame=event_frame, generation=int(words[3]), width=int(words[4]), height=int(words[5]),
                    screen=int(words[6]), current=bool(int(words[7])), tile_hash=int(words[8], 16), expected=int(words[9]),
                    expected_icons=int(words[10]), from_clear=bool(int(options.get("clear", "0"))),
                    unsupported=bool(int(options.get("unsupported", "1"))), glyphs=[], icons=[])
            elif words[0] == ("J" if committed else "G"):
                if slot not in pages or len(words) < 12:
                    raise ValueError("glyph outside a complete page record")
                record = bytes.fromhex(words[11])
                if len(record) != 28:
                    raise ValueError("invalid glyph record length")
                pages[slot]["glyphs"].append(dict(x=int(words[3]), y=int(words[4]), requested=int(words[5], 16),
                    colour=int(words[6]), advance=int(words[7]), mode=int(words[8]), height=int(words[9]),
                    shadow=bool(int(words[10])), record=record,
                    ordinal=int(words[12].split("=")[1]) if len(words)>12 else len(pages[slot]["glyphs"])))
            elif words[0] == ("B" if committed else "I"):
                if slot not in pages or len(words) < 10:
                    raise ValueError("bitmap outside a page record")
                width, height = int(words[7]), int(words[8])
                pixels = bytes.fromhex(words[9])
                if not 0 < width <= 64 or not 0 < height <= 64 or len(pixels) != width * height:
                    raise ValueError("invalid bitmap dimensions")
                pages[slot]["icons"].append(dict(x=int(words[3]), y=int(words[4]), index=int(words[5]), advance=int(words[6]),
                    width=width, height=height, pixels=pixels, ordinal=int(words[10].split("=")[1])))
    for page in pages.values():
        if page["expected"] != len(page["glyphs"]):
            raise ValueError("incomplete page group (wait for a complete frame or close the process)")
        if page["expected_icons"] != len(page["icons"]):
            raise ValueError("incomplete icon group")
    return pages


def foreground(page, width=256, height=192):
    pixels = {}
    ordered = [(g["ordinal"], "glyph", g) for g in page["glyphs"]]
    ordered += [(g["ordinal"], "icon", g) for g in page.get("icons", [])]
    for _, kind, glyph in sorted(ordered, key=lambda item: item[0]):
        if kind == "icon":
            for dy in range(glyph["height"]):
                for dx in range(glyph["width"]):
                    x, y = glyph["x"] + dx, glyph["y"] + dy
                    if 0 <= x < width and 0 <= y < height:
                        pixels[x, y] = glyph["pixels"][dy * glyph["width"] + dx]
            continue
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


def audit(page, ram, slot, vram=None, vram_base=0x06000000):
    if len(ram) != 0x400000 or not 0 <= slot < 20:
        raise ValueError("expected 4 MiB main RAM and a valid window slot")
    window = 0x2A921C + slot * 0xE0
    if not ram[window + 0xB6]:
        raise ValueError("window is no longer allocated")
    columns, rows = ram[window + 6:window + 8]
    start = struct.unpack_from("<I", ram, window + 0x14)[0] - 0x02000000
    if not columns or not rows or not 0 <= start <= len(ram) - columns * rows * 64:
        raise ValueError("invalid tile buffer")
    data = ram
    full = {}
    if vram is not None:
        start = struct.unpack_from("<I", ram, window + 0x18)[0] - vram_base
        size = columns * rows * 64
        if not 0 <= start <= len(vram) - size:
            raise ValueError("VRAM dump does not contain this window's full tile allocation")
        data = vram
        if "tile_hash" in page:
            digest = 14695981039346656037
            for b in data[start:start+size]:
                digest = ((digest ^ b) * 1099511628211) & 0xffffffffffffffff
            full = dict(transferred_bytes=size, tile_hash_matches=digest==page["tile_hash"], current=page["current"])
    expected = foreground(page, columns * 8, rows * 8)
    wrong = []
    for (x, y), colour in expected.items():
        offset = start + ((y // 8) * columns + x // 8) * 64 + (y % 8) * 8 + x % 8
        if data[offset] != colour:
            wrong.append((x, y, colour, data[offset]))
    return dict(foreground_pixels=len(expected), mismatches=len(wrong), first_mismatches=wrong[:8], **full)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("frame", type=int)
    parser.add_argument("--slot", type=int)
    parser.add_argument("--ram", type=Path, help="dump from exactly the requested frame")
    parser.add_argument("--committed", action="store_true", help="select the last actual full VRAM copy, not the pending CPU journal")
    parser.add_argument("--vram", type=Path, help="VRAM dump to audit instead of the mutable CPU tile buffer")
    parser.add_argument("--vram-base", type=lambda x: int(x, 0), default=0x06000000)
    parser.add_argument("--out", type=Path, help="256x192 monochrome foreground preview, one slot required")
    args = parser.parse_args()
    if args.vram and not args.ram:
        parser.error("--vram requires the matching --ram header dump")
    pages = pages_at(args.trace, args.frame, args.committed)
    if args.slot is not None:
        if args.slot not in pages:
            parser.error("no matching window/commit at the requested frame")
        pages = {args.slot: pages[args.slot]}
    result = {}
    failed = False
    for slot, page in pages.items():
        summary = {k: v for k, v in page.items() if k not in ("glyphs", "icons")}
        summary["glyphs"] = len(page["glyphs"])
        summary["icons"] = len(page["icons"])
        summary["distinct_icons"] = len({(g["width"], g["height"], g["pixels"]) for g in page["icons"]})
        summary["distinct_assets"] = len({(g["mode"], g["height"], g["shadow"], g["record"]) for g in page["glyphs"]})
        if args.ram and (page["glyphs"] or page["icons"] or "tile_hash" in page):
            summary["audit"] = audit(page, args.ram.read_bytes(), slot,
                                    args.vram.read_bytes() if args.vram else None, args.vram_base)
            failed |= summary["audit"]["mismatches"] > 0
            failed |= not summary["audit"].get("tile_hash_matches", True)
            failed |= not summary["audit"].get("current", True)
        result[slot] = summary
    if args.out:
        if args.slot is None:
            parser.error("--out requires --slot")
        from PIL import Image
        image = Image.new("L", (256, 192))
        for position, colour in foreground(pages[args.slot]).items():
            image.putpixel(position, 255 if colour else 0)
        image.save(args.out)
    print(json.dumps(result, indent=2))
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
