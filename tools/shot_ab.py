#!/usr/bin/env python3
"""A/B check of cheap-between-screenshots (the default of unpaced screenshot runs) against --full-quality (docs/TESTING.md).

Each case runs twice, headless: full quality, then the default; the screenshots must be identical pixel for pixel and the
"layout:" log lines the same. Prints both run times. The full-quality run is kept in OUT and reused while the executable,
the case and the frames are the same, so trying other warm-ups (--warmup N [N ...]) only repeats the cheap runs.

    shot_ab.py --exe build-rel/game/skypc --rom eu.nds --out ../work/shot_ab            # all cases
    shot_ab.py ... --only dungeon --warmup 4 8 16 30

Cases need the local saves in scenarios/ (git-ignored); a case whose save is missing is skipped. Exit code 1: a difference.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# name: (save in scenarios/ or None for a new game, script in tests/ or None, shot frames, extra arguments)
CASES = {
    "boot": (None, None, [600, 1200, 1800, 2400, 3000], []),
    "guild": ("eos-guild", "eos_resume_smoke.txt", [6000, 7500, 9000], []),
    "town": ("eos-town", "eos_resume_smoke.txt", [6000, 7500, 9000], []),
    "dungeon": ("eos-beach-cave", "eos_resume_smoke.txt", [5400, 6600, 9000], []),
    "dungeon-144hz": ("eos-drenched-bluff", "eos_resume_smoke.txt", [6000, 9000], ["--display-rate"]),
}


def run(a, name, out, warmup):
    save, script, shots, extra = CASES[name]
    shutil.rmtree(out, ignore_errors=True)
    (out / "data").mkdir(parents=True)
    if save:
        start = ROOT / "scenarios" / save / "start"
        for f in ("game.sav", "game.wfc"):
            if (start / f).exists():
                shutil.copy(start / f, out / f)
    cmd = [a.exe, a.rom, "--no-settings", "--data-dir", str(out / "data"), "--save-file", str(out / "game.sav"),
           "--read-only-save", "--unpaced", "--window-size", a.window, "--exit-after-frames", str(shots[-1] + 2)] + extra
    if script:
        cmd += ["--input-script", str(ROOT / "tests" / script)]
    for f in shots:
        cmd += ["--screenshot-at-frame", str(f), str(out / f"{f}.png")]
    env = dict(os.environ, SDL_AUDIO_DRIVER="dummy", FFCC_NO_CRASH_DIALOG="1")
    env.setdefault("SDL_VIDEO_DRIVER", "offscreen")
    if warmup is None:
        cmd.append("--full-quality")
    elif warmup >= 0:
        env["EOS_CHEAP_WARMUP"] = str(warmup)
    t = time.time()
    with open(out / "run.log", "w") as log:
        rc = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=ROOT).returncode
    seconds = time.time() - t
    if rc:
        sys.exit(f"{name}: exit code {rc} (see {out / 'run.log'})")
    return seconds


def layout_lines(out):
    return [l for l in (out / "run.log").read_text(errors="replace").splitlines() if l.startswith("layout:")]


def different_pixels(exe, a, b):
    """0 when identical, else the number of differing pixels (-1: unknown), from the build's tests/image_diff."""
    if a.read_bytes() == b.read_bytes():
        return 0
    tool = Path(exe).parent.parent / "tests" / "image_diff"
    if not tool.exists():
        return -1
    r = subprocess.run([str(tool), str(a), str(b), "0", "255"], capture_output=True, text=True)
    m = re.search(r"(\d+) pixels differ", r.stdout + r.stderr)
    return int(m.group(1)) if m else (0 if r.returncode == 0 else -1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--window", default="1280x720")
    ap.add_argument("--only", nargs="*", default=list(CASES))
    ap.add_argument("--warmup", nargs="*", type=int, default=[-1], help="frames of full drawing before a shot (default: built in)")
    a = ap.parse_args()
    a.exe, a.rom, out = str(Path(a.exe).resolve()), str(Path(a.rom).resolve()), Path(a.out).resolve()
    exe_sha = hashlib.sha1(Path(a.exe).read_bytes()).hexdigest()
    differs = False
    for name in a.only:
        save, _, shots, _ = CASES[name]
        if save and not (ROOT / "scenarios" / save / "start" / "game.sav").exists():
            print(f"{name}: skipped, no scenarios/{save}/start/game.sav")
            continue
        ref, key = out / name / "full", [exe_sha, a.window, repr(CASES[name])]
        meta = ref / "meta.json"
        if not meta.exists() or json.loads(meta.read_text())["key"] != key:
            seconds = run(a, name, ref, None)
            meta.write_text(json.dumps({"key": key, "seconds": seconds}))
        full = json.loads(meta.read_text())["seconds"]
        print(f"{name}: full quality {full:.0f} s", flush=True)
        for w in a.warmup:
            got = out / name / (f"cheap-{w}" if w >= 0 else "cheap")
            seconds = run(a, name, got, w)
            counts = {f: different_pixels(a.exe, ref / f"{f}.png", got / f"{f}.png") for f in shots}
            bad = [f"{f} ({n} px)" for f, n in counts.items() if n]
            logs = layout_lines(ref) == layout_lines(got)
            differs |= bool(bad) or not logs
            print(f"  warm-up {w if w >= 0 else 'default'}: {seconds:.0f} s ({full / seconds:.1f}x), "
                  + ("pictures identical" if not bad else "DIFFERENT: " + ", ".join(bad))
                  + (", layout log same" if logs else ", layout log DIFFERS"), flush=True)
    sys.exit(1 if differs else 0)


if __name__ == "__main__":
    main()
