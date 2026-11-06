#!/usr/bin/env python3
"""Natural EU Beach Cave floor/boss/ground transitions, native UI/HUD in both world modes.

Also the natural 3D darkness fixture: Beach Cave B1F-B4F hallways have a vision range of 2 (ROM floor data), so the game
draws its darkness pass naturally, as bands around rooms and as the light circle in corridors (EOS_EFFECT_CENSUS).
Run from port/: python3 tests/eos_native_transitions_smoke.py /tmp/w3-transitions
All game output remains local; cartridge save and companion profile stay read-only.
"""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

from PIL import Image, ImageChops

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('output', type=Path)
parser.add_argument('--mode', choices=('all', 'off', 'supported', 'check'), default='all')
args = parser.parse_args()
out = args.output.resolve()
save = Path('scenarios/eos-beach-cave/start/game.sav')
assert save.is_file(), f'missing fixture: {save}'
sources = [save, save.with_suffix('.wfc')]
before = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in sources if p.exists()}
env = dict(os.environ, SDL_VIDEO_DRIVER=os.environ.get('SDL_VIDEO_DRIVER', 'offscreen'),
           SDL_AUDIO_DRIVER='dummy', LP_NUM_THREADS='2', EOS_LAYOUT='default', EOS_SAVE=str(save),
           EOS_WORLD_TRACE='1', EOS_SPRITE_TRACE='1', EOS_UI_VANISH_TRACE='1', EOS_EFFECT_TRACE='1')
def run(mode):
    folder = out / mode
    assert not folder.exists() or not any(folder.iterdir()), 'use a fresh output directory'
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'inputs-before.json').write_text(json.dumps({str(p): h for p, h in before.items()}))
    run_env = dict(env, EOS_PRESENTATION_TRACE=str(folder / 'presentation.csv'),
                   EOS_PRESENTATION_SHOTS=str(folder / 'fades'), EOS_EFFECT_CENSUS=str(folder / 'census.csv'))
    args = ['bash', 'tools/eos_smoke.sh', 'tests/eos_beach_cave_smoke.txt', '45001', str(folder), '45000',
            '--layout', 'single', '--scale', '1', '--no-settings', '--data-dir', str(folder / 'data'), '--window-size', '640x360', '--aspect', '21:9',
            '--set-at-frame', '1', 'interface.native_ui=supported',
            '--set-at-frame', '1', f'graphics.native_world={mode}', '--frame-hash', str(folder / 'hashes.txt'), '--fps-probe']
    for name, frame in [('floor', 8000), ('corridor', 11600), ('boss', 25800),
                        ('victory', 29400), ('beach', 39000), ('guild', 44900), ('renderer-change', 43945), ('guild-picture', 44400)]:
        args += ['--screenshot-at-frame', str(frame), str(folder / f'{name}.png')]
    if mode == 'supported' and (out / 'off' / 'hashes.txt').is_file():
        run_env['EOS_HASH_REFERENCE'] = str(out / 'off' / 'hashes.txt')
    subprocess.run(args, env=run_env, check=True)
    log = (folder / 'run.log').read_text()
    assert not any(error in log for error in ('fatal:', 'MISMATCH', 'VANISH')), mode
    assert re.search(r'interpreter 0 calls, 0 instructions/frame', log), mode
    assert not re.search(r'interpreter [1-9][0-9]* calls', log), 'ARM9 fallback reached'
    assert 'layout: ground mode' in log, 'boss exit did not reach ground'
    if mode == 'supported':
        assert 'world provider 0/3 SUBSTITUTE' in log and 'world provider 1/3 SUBSTITUTE' in log
        assert re.search(r'sprites INDEPENDENT .*visible=1', log)

# Default: sequential software GPU runs. Separate isolated captures can also be orchestrated, then checked together.
if args.mode != 'check':
    for mode in (('off', 'supported') if args.mode == 'all' else (args.mode,)):
        run(mode)
    if args.mode != 'all':
        assert all(hashlib.sha256(p.read_bytes()).hexdigest() == h for p, h in before.items())
        print(f'CAPTURE complete: {args.mode}; run --mode check after both captures')
        sys.exit(0)
for mode in ('off', 'supported'):
    saved = json.loads((out / mode / 'inputs-before.json').read_text())
    assert saved == {str(p): h for p, h in before.items()}, 'source inputs changed since capture'

def rows(mode):
    return [line.split() for line in (out / mode / 'hashes.txt').read_text().splitlines()
            if line and not line.startswith('#')]

a, b = rows('off'), rows('supported')
assert len(a) == len(b) == 45000
different = [i + 1 for i, (x, y) in enumerate(zip(a, b)) if x != y]
assert not different, f'RAM/clock or composited pixels differ at {different[:20]}'

def trace(mode):
    with (out / mode / 'presentation.csv').open() as f:
        return [{k: int(v) for k, v in row.items()} for row in csv.DictReader(f)]

t = trace('off')
assert len(t) == 45001 and t == trace('supported'), 'presentation state changed'
assert max(row['floor'] for row in t) >= 4, 'four floors not exercised'
assert any(row['ground'] and row['frame'] > 30000 for row in t), 'post-boss ground missing'
assert any(row['dialogue'] == 0 and row['portrait'] for row in t), 'native dialogue/portrait missing'
partial = [row for row in t if (row['dungeon'] or row['ground']) and
           (row['main'] >> 14) in (1, 2) and 0 < (row['main'] & 31) < 16]
assert any(row['dungeon'] for row in partial), 'natural dungeon fade missing'
assert any(row['ground'] for row in partial), 'natural ground fade missing'
assert any(row['cards'] or row['map'] for row in partial), 'no HUD visible during a natural fade'
assert all(row['valid'] and row['uniform_main'] for row in partial), 'fade fixture has incomplete/split compositor evidence'
assert any(row['main'] != row['main_live'] for row in partial), 'live/completed-frame phase difference not exercised'

def census(mode):
    with (out / mode / 'census.csv').open() as f:
        return list(csv.DictReader(f))

effects = census('off')
assert len(effects) == 45001 and effects == census('supported'), 'effect census differs between world modes'
dark_room = [int(r['frame']) for r in effects if r['dark_room'] != '0']
dark_corridor = [int(r['frame']) for r in effects if r['dark_corridor'] != '0']
assert dark_room and dark_corridor, 'natural darkness (room bands and corridor circle) not exercised'
assert {r['frame']: r for r in effects}['11600']['dark_corridor'] == '1', 'corridor screenshot not under darkness'
captures = sum(int(n) for n in re.findall(r'capture (\d+)/60', (out / 'off' / 'run.log').read_text()))
masks = dict(windows=sum((int(r['dispcnt_a'], 16) | int(r['dispcnt_b'], 16)) >> 13 & 7 != 0 for r in effects),
             hblank_dma=sum(r['hdma'] != '0' for r in effects), mosaic=sum(r['mosaic_a'] != '0' or r['mosaic_b'] != '0' for r in effects),
             display_capture_frames=captures)

files = sorted(p.relative_to(out / 'off') for p in (out / 'off').rglob('*.png'))
assert any(p.parts[0] == 'fades' for p in files), 'no fade screenshots'
assert files == sorted(p.relative_to(out / 'supported') for p in (out / 'supported').rglob('*.png'))
by_frame = {row['frame']: row for row in t}
full_black = full_white = white_hud = black_hud = 0
with Image.open(out / 'supported' / 'floor.png') as reference:
    hud_colour = reference.convert('RGB').getpixel((5, 4)) # opaque upper-left card border, same layout throughout this fixture
for file in files:
    with Image.open(out / 'off' / file) as original, Image.open(out / 'supported' / file) as native:
        assert original.size == native.size == (640, 360), file
        assert ImageChops.difference(original.convert('RGB'), native.convert('RGB')).getbbox() is None, file
        if file.parts[0] == 'fades':
            row = by_frame[int(file.stem.split('-')[1])]
            if row['dungeon'] and row['main'] == row['sub'] == 0x8010 and (row['cards'] or row['map']):
                if native.convert('RGB').getextrema() == ((0, 0), (0, 0), (0, 0)):
                    full_black += 1
            if row['main'] == 0x4010 and row['dialogue'] == 0:
                if all(250 <= low <= high <= 254 for low, high in native.convert('RGB').getextrema()):
                    full_white += 1
            if row['cards'] and row['main'] in (0x4008, 0x8008):
                target = 252 if row['main'] == 0x4008 else 0
                colour = native.convert('RGB').getpixel((5, 4))
                assert all(abs(actual - (base + target) / 2) <= 2 for actual, base in zip(colour, hud_colour)), file
                white_hud += target == 252
                black_hud += target == 0
assert full_black > 0, 'no completed full-black world/HUD frame verified'
assert white_hud and black_hud, 'natural partial white/black HUD colours not verified'
for source, digest in before.items():
    assert hashlib.sha256(source.read_bytes()).hexdigest() == digest, source

summary = dict(frames=45000, identical_pngs=len(files), floors=sorted(set(row['floor'] for row in t)),
               fade_modes=sorted(set(row['main'] >> 14 for row in partial)),
               partial_fade_frames=len(partial),
               faded_native_dialogue_frames=sum(row['dialogue'] >= 0 for row in partial),
               faded_hud_frames=sum(row['cards'] or row['map'] for row in partial),
               latched_phase_differences=sum(row['main'] != row['main_live'] for row in partial),
               full_black_pngs=full_black, full_white_pngs=full_white,
               white_hud_pngs=white_hud, black_hud_pngs=black_hud, natural_dark_room_frames=len(dark_room),
               natural_dark_corridor_frames=len(dark_corridor), first_dark_corridor=dark_corridor[0],
               mask_capture_split_frames=masks, saves_unchanged=True)
(out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
print('PASS: 45000 exact RAM/clock/picture hashes through four floors, boss and ground; ' + json.dumps(summary))
