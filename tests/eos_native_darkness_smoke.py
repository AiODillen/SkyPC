#!/usr/bin/env python3
"""EU integration probe: native UI/HUD/world beneath the original 3D darkness pass.

Forces the existing darkness flag/alpha in a disposable replay; this is not a natural dark-floor fixture.
Run from port/: python3 tests/eos_native_darkness_smoke.py /tmp/w3-darkness
"""
import hashlib
import os
from pathlib import Path
import subprocess
import sys

from PIL import Image, ImageChops

out = Path(sys.argv[1]).resolve()
save = Path('scenarios/eos-beach-cave/start/game.sav')
before = hashlib.sha256(save.read_bytes()).digest()
env = dict(os.environ, SDL_VIDEO_DRIVER=os.environ.get('SDL_VIDEO_DRIVER', 'offscreen'),
           SDL_AUDIO_DRIVER='dummy', LP_NUM_THREADS='2', EOS_LAYOUT='default',
           EOS_SAVE=str(save), EOS_WORLD_TRACE='1', EOS_SPRITE_TRACE='1', EOS_UI_VANISH_TRACE='1', EOS_EFFECT_TRACE='1')
for mode in ('off', 'supported'):
    folder = out / mode
    args = ['bash', 'tools/eos_smoke.sh', 'tests/eos_world_shadow_scroll.txt', '6401', str(folder), '6400',
            '--scale', '1', '--no-settings', '--window-size', '1280x720', '--aspect', '21:9',
            '--set-at-frame', '1', 'interface.native_ui=supported',
            '--set-at-frame', '1', f'graphics.native_world={mode}', '--frame-hash', str(folder / 'hashes.txt')]
    # EU DARKNESS is a render flag with an alpha byte at +4. Leave gameplay/sight radius untouched.
    for frame, address, value in [(5100, '0235419c', 1), (5100, '023541a0', 16),
                                   (5700, '023541a0', 24), (6100, '0235419c', 0)]:
        args += ['--poke-at-frame', str(frame), address, str(value)]
    for name, frame in [('clear', 5000), ('dark', 5250), ('darker', 5800), ('recovered', 6350)]:
        args += ['--screenshot-at-frame', str(frame), str(folder / f'{name}.png')]
    subprocess.run(args, env=env, check=True)
    log = (folder / 'run.log').read_text()
    assert not any(error in log for error in ('fatal:', 'MISMATCH', 'VANISH')), mode
    assert 'darkness DRAW alpha=16' in log and 'darkness DRAW alpha=24' in log, 'darkness pass was not exercised'
    if mode == 'supported':
        assert 'world provider 0/3 SUBSTITUTE' in log
        assert 'sprites INDEPENDENT' in log and 'visible=1' in log

def hashes(mode):
    return [line.split() for line in (out / mode / 'hashes.txt').read_text().splitlines()
            if line and not line.startswith('#')]

a, b = hashes('off'), hashes('supported')
assert len(a) == len(b) == 6400
assert a == b, 'world substitution changed RAM/clock or composited picture under darkness'
for name in ('clear', 'dark', 'darker', 'recovered'):
    with Image.open(out / 'off' / f'{name}.png') as original, Image.open(out / 'supported' / f'{name}.png') as native:
        assert ImageChops.difference(original.convert('RGB'), native.convert('RGB')).getbbox() is None, name
assert hashlib.sha256(save.read_bytes()).digest() == before
print('PASS: 6400 identical RAM/clock/picture hashes with native UI/HUD, 21:9 world and forced 3D darkness; save unchanged')
