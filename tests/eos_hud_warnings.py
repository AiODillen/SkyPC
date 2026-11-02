#!/usr/bin/env python3
"""Read-only Beach Cave warning regression. Usage: python3 tests/eos_hud_warnings.py BASELINE_RAM OUT

Make BASELINE_RAM at frame 5000 using eos_hud_sizes_input.txt and the Beach Cave quicksave.
Addresses are derived from that RAM capture, never from a user save. Guest writes affect only this test process.
"""
import os
import hashlib
from pathlib import Path
import struct
import subprocess
import sys

ram = Path(sys.argv[1]).read_bytes()
out = Path(sys.argv[2]).resolve()
save = Path('scenarios/eos-beach-cave/start/game.sav')
save_hash = hashlib.sha256(save.read_bytes()).digest()
def u32(address):
    return struct.unpack_from('<I', ram, address - 0x02000000)[0]

dungeon = u32(0x02354138)
entity = u32(dungeon + 0x12B28)
info = u32(entity + 0xB4)
assert 0x02000000 <= info < 0x02400000
assert struct.unpack_from('<h', ram, info + 0x10 - 0x02000000)[0] == 33
assert ram[info + 7 - 0x02000000] == 1

args = ['bash', 'tools/eos_smoke.sh', 'tests/eos_hud_sizes_input.txt', '6401', str(out), '6400',
        '--scale', '1', '--no-settings', '--window-size', '1280x720',
        '--set-at-frame', '1', 'interface.native_ui=supported']
def poke(frame, address, value):
    args.extend(['--poke-at-frame', str(frame), f'{address:08x}', str(value)])

poke(5100, info + 0x10, 1)              # low HP only
poke(5500, info + 0x10, 33)             # empty belly only
for offset in range(4):
    poke(5500, info + 0x146 + offset, 0)
poke(5800, info + 0x10, 1)              # low HP takes precedence over starvation
poke(6100, info + 0x10, 33)
poke(6100, info + 0x146, 100)           # restore ordinary state
for name, frame in [('low-a', 5200), ('low-b', 5216), ('starve-a', 5700), ('starve-b', 5716),
                    ('both-a', 5900), ('both-b', 5916), ('normal', 6300)]:
    args.extend(['--screenshot-at-frame', str(frame), str(out / f'{name}.png')])
env = dict(os.environ, SDL_VIDEO_DRIVER='offscreen', SDL_AUDIO_DRIVER='dummy', LP_NUM_THREADS='2',
           EOS_LAYOUT='default', EOS_HUD_TRACE='1', EOS_SAVE='scenarios/eos-beach-cave/start/game.sav')
subprocess.run(args, env=env, check=True)
assert hashlib.sha256(save.read_bytes()).digest() == save_hash, 'checkpoint save changed'

# Count opaque warning-colour border pixels only in the native HUD column.
from PIL import Image
def pixels(name, colour):
    with Image.open(out / f'{name}.png') as im:
        im = im.convert('RGB')
        return sum(pixel == colour for pixel in im.crop((0, 0, im.width // 5, im.height)).getdata())

red, orange = (255, 91, 82), (255, 188, 82)
for prefix, colour in [('low', red), ('starve', orange), ('both', red)]:
    counts = [pixels(f'{prefix}-{phase}', colour) for phase in ('a', 'b')]
    assert max(counts) > 100 and min(counts) == 0, (prefix, counts)
assert pixels('both-a', orange) == pixels('both-b', orange) == 0
assert pixels('normal', red) == pixels('normal', orange) == 0
print('PASS: low-HP blink, starvation blink, low-HP priority and warning reset; save remained read-only')
