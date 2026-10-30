#!/usr/bin/env python3
"""Summarize private EOS_UI_DRAW_TRACE evidence without printing descriptors/game assets."""
import argparse
import json
import struct
from collections import Counter
from pathlib import Path


def read_frame(path, target):
    windows = {}
    with Path(path).open() as stream:
        for line in stream:
            if not line.endswith("\n"):
                break
            w = line.split()
            frame, slot = int(w[1]), int(w[2])
            if frame > target:
                break
            if frame != target:
                continue
            if w[0] == "W":
                windows[slot] = dict(screen=int(w[3]), session=int(w[4]), scene=int(w[5]), generation=int(w[6]),
                    passes=int(w[7]), cursor_calls=int(w[8]), displays=int(w[9]), queued=int(w[10]),
                    rendered=int(w[11]), oam=int(w[12]), unsupported=bool(int(w[13])), draws=[], textures=[], hardware_oam=int(w[14]) if len(w)>14 else 0, sprites=[])
            elif w[0] == "R":
                raw = bytes.fromhex(w[6])
                if len(raw) != 64 or int(w[4]) not in (0, 1):
                    raise ValueError("invalid root descriptor")
                windows[slot]["draws"].append(dict(queue_pair=int(w[3]), part=int(w[4]), build=int(w[5]),
                    bounds=struct.unpack_from("<hhhh", raw), type=raw[0x3c], flags=raw[0x3d], alpha=raw[0x2f]))
            elif w[0] == "O":
                raw = bytes.fromhex(w[5])
                if len(raw) != 6 or int(w[3]) not in (0, 1) or not 0 <= int(w[4]) < 128:
                    raise ValueError("invalid hardware OAM record")
                a0, a1, a2 = struct.unpack("<HHH", raw)
                windows[slot]["sprites"].append(dict(screen=int(w[3]), index=int(w[4]),
                    x=a1 & 511, y=a0 & 255, tile=a2 & 1023, priority=(a2 >> 10) & 3,
                    palette=(a2 >> 12) & 15, affine=bool(a0 & 256), disabled=not bool(a0 & 256) and bool(a0 & 512)))
            elif w[0] == "S":
                raw = bytes.fromhex(w[3])
                if len(raw) != 40:
                    raise ValueError("invalid cursor context")
                mode, phase, x, y = struct.unpack_from("<IIii", raw)
                windows[slot]["cursor"] = dict(mode=mode, phase=phase, position=[x, y],
                    blink_allows_draw=0 < mode <= 7 and not (phase & 16))
            elif w[0] == "T":
                raw = bytes.fromhex(w[3])
                if len(raw) != 40:
                    raise ValueError("invalid rendered cursor texture")
                windows[slot]["textures"].append(dict(position=struct.unpack_from("<hh", raw, 0x16),
                    dimensions=struct.unpack_from("<hh", raw, 0x10), alpha=raw[0x27], z=struct.unpack_from("<H", raw, 2)[0]))
    for v in windows.values():
        if len(v["sprites"]) != v["hardware_oam"]:
            raise ValueError("incomplete OAM records")
        if len(v["draws"]) != v["passes"] or len(v["textures"]) != min(v["rendered"], 8):
            raise ValueError("incomplete frame; wait for complete trace output")
    return windows


def stats(path):
    result = Counter()
    with Path(path).open() as stream:
        for line in stream:
            if not line.endswith("\n"):
                break
            w = line.split()
            if w[0] == "W":
                result["window_frames"] += 1
                if len(w)>14:
                    result["hardware_oam"] += int(w[14])
                for key, index in [("passes",7),("cursor_calls",8),("displays",9),("queued",10),("rendered",11),("oam",12),("unsupported",13)]:
                    result[key] += int(w[index])
            elif w[0] == "R":
                result["queue_index_differs_from_window_slot"] += int(w[2] != w[3])
    return dict(result)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("trace", type=Path)
    p.add_argument("--frame", type=int)
    args = p.parse_args()
    print(json.dumps(read_frame(args.trace, args.frame) if args.frame is not None else stats(args.trace), indent=2))


if __name__ == "__main__":
    main()
