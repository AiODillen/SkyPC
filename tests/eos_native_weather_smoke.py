#!/usr/bin/env python3
"""EU integration gate: every dungeon weather over native UI/HUD and the native world, Beach Cave B1F at 21:9.

Each weather is started as a weather move starts it: its turn counter in the dungeon struct (DoMoveRainDance writes
dungeon + 0xCD42), after which the game's own per-turn TryActivateWeather changes the weather, prints its message and
loads its palette/overlay. The player walks in the first room so turns pass. Developer pokes in a disposable replay
(bug reports do not replay pokes); simulation is otherwise untouched. Natural darkness (room bands) stays on throughout.
640x360 like the transition gate: at 1280x720 native windows intermittently drop a 2x2 pixel quad on AMD radeonsi in either
world mode (open N3 bug, docs/EOS_STATUS.md), which would fail exact picture comparisons for an unrelated reason.
Run from port/: python3 tests/eos_native_weather_smoke.py /tmp/w3-weather [--mode off|supported|check]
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
before = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in sources if p.exists()}

DUNGEON = 0x021BA674  # EU DUNGEON_PTR target in this replay (fixed: the replay is deterministic); checked via the census
FRAMES = 9800
# (start frame, weather_id): rain, fog, sandstorm, hail, cloudy, sunny, snow, then every counter cleared (natural: clear).
WEATHERS = [(5050, 4), (5650, 6), (6250, 2), (6850, 5), (7450, 3), (8050, 1), (8650, 7), (9250, 0)]
NAMES = {0: 'clear', 1: 'sunny', 2: 'sandstorm', 3: 'cloudy', 4: 'rain', 5: 'hail', 6: 'fog', 7: 'snow'}

env = dict(os.environ, SDL_VIDEO_DRIVER=os.environ.get('SDL_VIDEO_DRIVER', 'offscreen'),
           SDL_AUDIO_DRIVER='dummy', LP_NUM_THREADS='2', EOS_LAYOUT='default', EOS_SAVE=str(save),
           EOS_WORLD_TRACE='1', EOS_SPRITE_TRACE='1', EOS_UI_VANISH_TRACE='1', EOS_EFFECT_TRACE='1')


def run(mode):
    folder = out / mode
    assert not folder.exists() or not any(folder.iterdir()), 'use a fresh output directory'
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'inputs-before.json').write_text(json.dumps(before))
    cmd = ['bash', 'tools/eos_smoke.sh', 'tests/eos_native_weather.txt', str(FRAMES + 1), str(folder), str(FRAMES),
           '--layout', 'single', '--scale', '1', '--no-settings', '--data-dir', str(folder / 'data'), '--window-size', '640x360', '--aspect', '21:9',
           '--set-at-frame', '1', 'interface.native_ui=supported',
           '--set-at-frame', '1', f'graphics.native_world={mode}', '--frame-hash', str(folder / 'hashes.txt')]
    previous = None
    for frame, weather in WEATHERS:
        if previous:
            cmd += ['--poke-at-frame', str(frame), f'{DUNGEON + 0xCD3A + 2 * previous:08x}', '0']
        if weather:
            cmd += ['--poke-at-frame', str(frame), f'{DUNGEON + 0xCD3A + 2 * weather:08x}', '40']
        cmd += ['--screenshot-at-frame', str(frame + 350), str(folder / f'{frame + 350}-{NAMES[weather]}.png')]
        previous = weather
    run_env = dict(env, EOS_EFFECT_CENSUS=str(folder / 'census.csv'))
    if mode == 'supported' and (out / 'off' / 'hashes.txt').is_file():
        run_env['EOS_HASH_REFERENCE'] = str(out / 'off' / 'hashes.txt')
    subprocess.run(cmd, env=run_env, check=True)
    log = (folder / 'run.log').read_text()
    assert not any(error in log for error in ('fatal:', 'MISMATCH', 'VANISH')), mode
    assert not re.search(r'interpreter [1-9][0-9]* calls', log), 'ARM9 fallback reached'
    if mode == 'supported':
        assert 'world provider 0/3 SUBSTITUTE' in log and 'sprites USE' in log


if args.mode != 'check':
    for mode in (('off', 'supported') if args.mode == 'all' else (args.mode,)):
        run(mode)
    if args.mode != 'all':
        print(f'CAPTURE complete: {args.mode}; run --mode check after both captures')
        sys.exit(0)
for mode in ('off', 'supported'):
    assert json.loads((out / mode / 'inputs-before.json').read_text()) == before, 'source inputs changed since capture'


def rows(mode):
    return [line.split() for line in (out / mode / 'hashes.txt').read_text().splitlines()
            if line and not line.startswith('#')]


a, b = rows('off'), rows('supported')
assert len(a) == len(b) == FRAMES
different = [i + 1 for i, (x, y) in enumerate(zip(a, b)) if x != y]
assert not different, f'RAM/clock or composited pixels differ at {different[:20]}'


def census(mode):
    with (out / mode / 'census.csv').open() as f:
        return list(csv.DictReader(f))


c = census('off')
assert c == census('supported'), 'effect census differs between world modes'
by_frame = {int(r['frame']): r for r in c}
activated = {}
for (start, weather), (end, _) in zip(WEATHERS, WEATHERS[1:] + [(FRAMES, None)]):
    seen = [f for f in range(start, end) if int(by_frame[f]['weather']) == weather]
    assert seen, f'{NAMES[weather]} never became the current weather between {start} and {end}'
    activated[NAMES[weather]] = seen[0]
    shot = by_frame[start + 350]
    assert int(shot['weather']) == weather and shot['dark_room'] == '1', f'{NAMES[weather]} screenshot frame not in weather/darkness'
sand = {by_frame[f]['bldcnt_a'] for f in range(activated['sandstorm'], WEATHERS[3][0])}
assert sand != {by_frame[activated['rain']]['bldcnt_a']}, 'sandstorm blend not exercised'

# The native floor must really be drawn while each weather is on (trace lines are bracketed by the perf frame lines).
# `sprites USE` counts segment requests, including native actors decoded from WAN or committed VRAM.
# Tinted/effect groups may keep the original path; require some native use over the fixture.
log_frame, during = 0, {name: dict(floor=0, sprite_draws=0) for name in activated}
for line in (out / 'supported' / 'run.log').read_text().splitlines():
    if m := re.match(r'perf: frame (\d+):', line):
        log_frame = int(m.group(1))
        continue
    current = int(by_frame[log_frame]['weather']) if log_frame in by_frame and log_frame >= activated['rain'] else None
    if current is None or NAMES[current] not in during:
        continue
    during[NAMES[current]]['floor'] += 'world provider 0/3 SUBSTITUTE' in line
    if m := re.search(r'sprites USE .* independent=(\d+)', line):
        during[NAMES[current]]['sprite_draws'] += int(m.group(1))
assert any(v['sprite_draws'] for v in during.values()), f'native sprites unused: {during}'
assert all(v['floor'] for v in during.values()), f'native floor unused under weather: {during}'

files = sorted(p.name for p in (out / 'off').glob('*.png'))  # weather shots + the helper's frame_003000
assert len(files) == len(WEATHERS) + 1 and files == sorted(p.name for p in (out / 'supported').glob('*.png'))
for name in files:
    with Image.open(out / 'off' / name) as original, Image.open(out / 'supported' / name) as native:
        assert original.size == native.size == (640, 360), name
        assert ImageChops.difference(original.convert('RGB'), native.convert('RGB')).getbbox() is None, name
for path, digest in before.items():
    assert hashlib.sha256(Path(path).read_bytes()).hexdigest() == digest, path

summary = dict(frames=FRAMES, activated=activated, identical_pngs=len(files),
               native_use_under_weather=during, sandstorm_bldcnt_a=sorted(sand), saves_unchanged=True)
(out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
print('PASS: all weathers with native UI/HUD/world at 21:9, exact hashes/PNGs vs original world; ' + json.dumps(summary))
