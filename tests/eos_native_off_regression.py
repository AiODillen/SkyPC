#!/usr/bin/env python3
"""Default-off regression gate: the native presentation work must not change the game when its options are off.

Runs the same read-only replays with this checkout's build and with a baseline checkout's build (use the pre-N3
audit commit df49752, built in its own worktree), every native option at its default (off) and the native HUD
disabled in both (it was redesigned since; the N0 observer gate used the same rule). The ground behaviours that change
guest memory on purpose and were added after the baseline (mirrored map edges, sprite margin, cutscene entrances, map
wraps, picture sheets; bug dumps record when they came on) are kept off in this build with EOS_BEHAVIOURS_FROM=<last frame + 1>.
Every frame's RAM/clock hash and picture hash must agree. Setup once:
  git worktree add --detach ../port-df49752 df49752 && (cd ../port-df49752 && git submodule update --init &&
  cmake -S . -B build -G Ninja -DFFCC_ROM=<rom> -DFFCC_BUILD_TESTS=OFF && cmake --build build)
Run from port/: python3 tests/eos_native_off_regression.py /tmp/w3-off --baseline ../port-df49752 [--only beach|opening] [--aspect 4:3]
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('output', type=Path)
parser.add_argument('--baseline', type=Path, required=True)
parser.add_argument('--jobs', type=int, choices=(1, 2), default=2, help='maximum concurrent games (default: 2)')
parser.add_argument('--only', choices=('beach', 'opening'))
parser.add_argument('--aspect', help='e.g. 4:3; default: the settings default (auto, wide)')
args = parser.parse_args()
out = args.output.resolve()
here = Path.cwd().resolve()
baseline = args.baseline.resolve()
assert (baseline / 'build/game/skypc').exists(), 'build the baseline first'
save = (here / 'scenarios/eos-beach-cave/start/game.sav').resolve()
sources = [save, save.with_suffix('.wfc')]
before = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in sources if p.exists()}

# (name, script, frames, cartridge save or None for a fresh game)
CASES = [('beach', 'tests/eos_beach_cave_smoke.txt', 45000, save), ('opening', 'tests/eos_opening_smoke.txt', 64500, None)]
CASES = [c for c in CASES if not args.only or c[0] == args.only]


def capture(tree, label, name, script, frames, cartridge):
    folder = out / name / label
    assert not folder.exists() or not any(folder.iterdir()), 'use a fresh output directory'
    folder.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, SDL_VIDEO_DRIVER=os.environ.get('SDL_VIDEO_DRIVER', 'offscreen'), SDL_AUDIO_DRIVER='dummy',
               LP_NUM_THREADS='2', EOS_LAYOUT='default')
    env.pop('EOS_SAVE', None)
    env.pop('EOS_BEHAVIOURS_FROM', None)
    if label == 'head':  # (the deliberate guest-memory ground behaviours since the baseline: mirrored edges, entrances, ...)
        env['EOS_BEHAVIOURS_FROM'] = str(frames + 1)
    if cartridge:
        env['EOS_SAVE'] = str(cartridge)
    cmd = ['bash', 'tools/eos_smoke.sh', script, str(frames + 1), str(folder), str(frames), '--layout', 'single', '--scale', '1', '--no-settings',
           '--data-dir', str(folder / 'data'), '--window-size', '640x360', '--set-at-frame', '1', 'display.team_overlay=false',
           '--set-at-frame', '1', 'interface.native_ui=off', '--set-at-frame', '1', 'graphics.native_world=off',
           '--frame-hash', str(folder / 'hashes.txt')] + (['--aspect', args.aspect] if args.aspect else [])
    return subprocess.Popen(cmd, cwd=tree, env=env)


for name, script, frames, cartridge in CASES:
    jobs = []
    for tree, label in ((here, 'head'), (baseline, 'baseline')):
        job = capture(tree, label, name, script, frames, cartridge)
        jobs.append(job)
        if args.jobs == 1:
            assert job.wait() == 0, 'a replay failed'
    results = [job.wait() for job in jobs]  # At most two games, including when both cases run.
    assert all(code == 0 for code in results), 'a replay failed'

summary = {}
for name, script, frames, cartridge in CASES:
    rows = {}
    for label in ('head', 'baseline'):
        log = (out / name / label / 'run.log').read_text()
        assert 'fatal:' not in log, (name, label)
        rows[label] = [line.split() for line in (out / name / label / 'hashes.txt').read_text().splitlines()
                       if line and not line.startswith('#')]
        assert len(rows[label]) == frames, (name, label, len(rows[label]))
    state = [int(a[0]) for a, b in zip(rows['head'], rows['baseline']) if a[1] != b[1]]
    picture = [int(a[0]) for a, b in zip(rows['head'], rows['baseline']) if a[2] != b[2]]
    summary[name] = dict(frames=frames, state_differs=len(state), first_state=state[:10],
                         picture_differs=len(picture), first_picture=picture[:10])
assert all(hashlib.sha256(p.read_bytes()).hexdigest() == h for p, h in before.items()), 'cartridge save/profile changed'
(out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
ok = all(s['state_differs'] == 0 and s['picture_differs'] == 0 for s in summary.values())
print(('PASS' if ok else 'FAIL') + ': default-off HEAD vs baseline ' + json.dumps(summary))
sys.exit(0 if ok else 1)
