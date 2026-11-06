#!/usr/bin/env python3
# Finds the ground backgrounds (MAP_BG/bg_list.dat ids) that are sheets of separate screen-sized pictures side by side, not one
# scene: cutscenes cut between the pictures by moving the camera (the storm's lightning, the beach's sunset and sea, animation
# frames), so a wide picture would show the gap or the neighbouring picture at its sides. The port keeps those at 4:3
# (cfie_hooks.cpp is_still_picture). Writes the list of ids (facts only, no game data) to game/src/picture_sheets.inc.
#
# Usage: uv run --with numpy tools/picture_sheets.py ROM.nds [--write game/src/picture_sheets.inc]
#        [--write-pictures game/src/story_pictures.inc] [--png DIR (needs --with pillow)]
#
# Each map is rendered from its BPL/BPC/BMA (the decompressors are the game's, see pmd-sky src/ground_bg.c and ground_bg_1.c).
# A map n cells wide (a cell: 11 to 14 chunks of 24 pixels, 264 to 336, one screen picture plus margin) is a sheet when, at one
# of the cell boundaries, the colour change between the two pixel columns is at least 4.5 times the usual change nearby (a seam),
# and the seam runs down at least half the map or the cells either side look alike (frames of one animation). A scene that
# merely has an edge there (d32p11a: a room's wall ends at the boundary) does neither.
import argparse, struct, sys
from pathlib import Path
import numpy as np

# Sheets the seams cannot find. 286 S11P02C: the title card after Beach Cave, the same stone wall twice (it tiles seamlessly),
# the second with the logo on top.
EXTRA = {286: "the same stone wall twice (tiles seamlessly), the second with the logo"}
SEAM_RATIO, SEAM_COVER, CELL_LIKENESS = 4.5, 0.5, 0.25


class Rom:
    def __init__(self, path):
        self.d = d = Path(path).read_bytes()
        fnt, fat = struct.unpack_from("<I", d, 0x40)[0], struct.unpack_from("<I", d, 0x48)[0]
        self.fat, self.files = fat, {}

        def walk(dir_id, prefix):
            sub, first, _ = struct.unpack_from("<IHH", d, fnt + 8 * (dir_id & 0xFFF))
            p, fid = fnt + sub, first
            while n := d[p]:
                name = d[p + 1:p + 1 + (n & 0x7F)].decode("latin1")
                p += 1 + (n & 0x7F)
                if n & 0x80:
                    walk(struct.unpack_from("<H", d, p)[0], prefix + name + "/")
                    p += 2
                else:
                    self.files[prefix + name] = fid
                    fid += 1

        walk(0xF000, "")

    def file(self, name):
        a, b = struct.unpack_from("<II", self.d, self.fat + 8 * self.files[name])
        return self.d[a:b]


def bma_layers(d):  # BmaLayerNrlDecompressor; returns (width, height in chunks, [chunk grid per layer, in BPC layer order])
    w, h, num_layers = d[4], d[5], struct.unpack_from("<H", d, 6)[0]
    src, layers = 12, []
    for _ in range(num_layers):
        grid, prev = [], [0] * w
        for j in range(h):
            row = []
            while len(row) < w:
                cmd = d[src]; src += 1
                if cmd >= 0xC0:
                    for _ in range(cmd - 0xBF):
                        v = d[src] | d[src + 1] << 8 | d[src + 2] << 16; src += 3
                        row += [v & 0xFFF, v >> 12]
                elif cmd >= 0x80:
                    v = d[src] | d[src + 1] << 8 | d[src + 2] << 16; src += 3
                    row += [v & 0xFFF, v >> 12] * (cmd - 0x7F)
                else:
                    row += [0, 0] * (cmd + 1)
            row = row[:w]
            if j:  # (rows after the first are XORed with the row above)
                row = [a ^ b for a, b in zip(row, prev)]
            grid.append(row)
            prev = row
        layers.append(grid)
    return w, h, layers[::-1]  # (the file stores the BPC's layers last first)


def bpc_layers(d):  # the BPC part of LoadBackground (ground_bg.c); returns [(tiles 8x8 colour indexes, chunks of 9 entries)] per layer
    offs = struct.unpack_from("<HH", d, 0)
    present = [offs[0] != 0, offs[0] != 0 and offs[1] != 0]
    specs, p = [], 4
    for i in range(2):
        if present[i]:
            v = struct.unpack_from("<6H", d, p); p += 12
            specs.append((v[0], v[5]))
    out = []
    for i, (num_tiles, num_chunks) in enumerate(specs):
        src, words, target = offs[i], [], (num_tiles - 1) * 16
        lv1 = lv2 = lbuf = 0
        left = False
        while len(words) < target:
            cmd = d[src]; src += 1
            if cmd < 0x80:  # copy bytes
                if cmd == 0x7F: n = d[src] | d[src + 1] << 8; src += 2
                elif cmd == 0x7E: n = d[src]; src += 1
                else: n = cmd
                if left:
                    words.append(lv1 | d[src] << 8); src += 1; left = False; n -= 1
                k = 0
                while k < n:
                    words.append(d[src] | d[src + 1] << 8); src += 2; k += 2
                if k <= n:
                    left, lv1 = True, d[src]; src += 1
            else:  # repeat a byte: a new one, the last one, or the one before
                if cmd < 0xC0:
                    if cmd == 0xBF: n = d[src]; src += 1
                    else: n = cmd - 0x80
                    lbuf, lv2 = lv2, d[src]; src += 1
                elif cmd < 0xE0:
                    if cmd == 0xDF: n = d[src]; src += 1
                    else: n = cmd - 0xC0
                else:
                    if cmd == 0xFF: n = d[src]; src += 1
                    else: n = cmd - 0xE0
                    lbuf, lv2 = lv2, lbuf
                if left:
                    words.append(lv1 | lv2 << 8); left = False; n -= 1
                lv1 = lv2 | lv2 << 8
                k = 0
                while k < n:
                    words.append(lv1); k += 2
                if k <= n:
                    left, lv1 = True, lv2
        src += src & 1
        n = (num_chunks - 1) * 9
        entries = [0] * n
        for shift in (8, 0):  # the entries' high bytes, then their low bytes
            t = 0
            while t < n:
                cmd = d[src]; src += 1
                if cmd >= 0xC0:
                    for _ in range(cmd - 0xBF):
                        entries[t] |= d[src] << shift; src += 1; t += 1
                elif cmd >= 0x80:
                    b = d[src]; src += 1
                    for _ in range(cmd - 0x7F):
                        entries[t] |= b << shift; t += 1
                else:
                    t += cmd + 1
        raw = np.array(words[:target], np.uint16).view(np.uint8)
        tiles = np.zeros((num_tiles, 8, 8), np.uint8)
        tiles[1:1 + len(raw) // 32] = np.stack([raw & 15, raw >> 4], -1).reshape(-1, 8, 8)
        out.append((tiles, [[0] * 9] + [entries[k * 9:(k + 1) * 9] for k in range(num_chunks - 1)]))
    return out


def render(rom, entry):
    names = [entry[k:k + 8].split(b"\0")[0].decode().lower() for k in (0, 8, 16)]
    bpl = rom.file(f"MAP_BG/{names[0]}.bpl")
    pals = np.zeros((16, 16, 3), np.uint8)
    for i in range(min(struct.unpack_from("<H", bpl, 0)[0], 16)):
        for c in range(15):
            pals[i, c + 1] = list(bpl[4 + (i * 15 + c) * 4:7 + (i * 15 + c) * 4])
    w, h, grids = bma_layers(rom.file(f"MAP_BG/{names[2]}.bma"))
    layers = bpc_layers(rom.file(f"MAP_BG/{names[1]}.bpc"))
    img = np.zeros((h * 24, w * 24, 3), np.uint8)
    for li in (1, 0):  # (layer 1 is below layer 0)
        if li >= len(layers) or li >= len(grids):
            continue
        tiles, chunks = layers[li]
        for cy, row in enumerate(grids[li]):
            for cx, chunk in enumerate(row):
                if not chunk or chunk >= len(chunks):
                    continue
                for k, e in enumerate(chunks[chunk]):
                    t = e & 0x3FF
                    if not t or t >= len(tiles):  # (0: empty; past the tiles: animated tiles from a BPA, left out)
                        continue
                    px = tiles[t][:, ::-1] if e & 0x400 else tiles[t]
                    px = px[::-1] if e & 0x800 else px
                    y0, x0 = cy * 24 + k // 3 * 8, cx * 24 + k % 3 * 8
                    m = px != 0
                    img[y0:y0 + 8, x0:x0 + 8][m] = pals[e >> 12][px][m]
    return names[2], w, img


def sheet_cells(w, img):  # the cell width in chunks if the map is a sheet, else None
    f = img.astype(np.int32)
    step = np.abs(f[:, 1:] - f[:, :-1]).sum(2)  # step[:, x - 1]: the change from pixel column x - 1 to x
    change, cover = step.mean(0), (step > 24).mean(0)
    for c in range(11, 15):
        n = w // c
        if w % c or n < 2:
            continue
        cw = c * 24
        cells = [f[:, k * cw:(k + 1) * cw] for k in range(n)]
        spread = np.mean([np.abs(cl - cl.mean((0, 1))).mean() for cl in cells]) + 1
        alike = max(1 - np.abs(cells[k] - cells[k + 1]).mean() / spread for k in range(n - 1))
        for k in range(1, n):
            x = k * cw
            near = np.r_[x - 9:x - 2, x + 1:x + 8]
            if change[x - 1] / (np.median(change[near]) + 4) >= SEAM_RATIO and (cover[x - 1] >= SEAM_COVER or alike >= CELL_LIKENESS):
                return c
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom")
    ap.add_argument("--write", help="write the C++ list here (game/src/picture_sheets.inc)")
    ap.add_argument("--png", help="also save each sheet's rendering here, for review (never commit these)")
    ap.add_argument("--write-pictures", help="write the single story pictures' list here (game/src/story_pictures.inc)")
    args = ap.parse_args()
    rom = Rom(args.rom)
    bg_list = rom.file("MAP_BG/bg_list.dat")
    found, pictures = [], []
    for i in range(len(bg_list) // 88):
        name, w, img = render(rom, bg_list[88 * i:88 * i + 88])
        c = sheet_cells(w, img)
        # A single story picture: the cutscene art maps (BMA names V..) at most 13 chunks (312 pixels, one screen plus the
        # margin the camera pans in) wide, e.g. V01P04B / V01P05B, the Krabby close-ups: past their edges a wide picture
        # showed the picture mirrored and a blank column.
        if not c and name.lower().startswith("v") and w <= 13:
            pictures.append((i, name.upper(), f"one picture of {w * 24} x {img.shape[0]} pixels"))
        if c or i in EXTRA:
            note = f"{w // c} pictures of {c * 24} pixels" if c else EXTRA[i]
            found.append((i, name.upper(), note))
            print(f"{i:4d} {name.upper():9s} {note}")
            if args.png:
                from PIL import Image
                Image.fromarray(img).save(Path(args.png) / f"bg{i}_{name}.png")
    if args.write:
        lines = ["// Generated by tools/picture_sheets.py from the ROM's MAP_BG (bg_list.dat ids of picture sheets); do not edit.",
                 "// bg id, BMA name, layout"]
        lines += [f"{i}, // {name}: {note}" for i, name, note in found]
        Path(args.write).write_text("\n".join(lines) + "\n")
    if args.write_pictures:
        lines = ["// Generated by tools/picture_sheets.py from the ROM's MAP_BG (bg_list.dat ids of single story pictures); do not edit.",
                 "// bg id, BMA name, size"]
        lines += [f"{i}, // {name}: {note}" for i, name, note in pictures]
        Path(args.write_pictures).write_text("\n".join(lines) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
