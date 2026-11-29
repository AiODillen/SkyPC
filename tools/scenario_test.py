#!/usr/bin/env python3
"""Scenario tests: play the game headless from a test save with scripted input, then check the log, the pictures and
(optionally) the graphics memory. One test per file in tests/scenarios/*.txt; ctest runs each as scenario_<name>.

  python3 tools/scenario_test.py --skypc build/game/skypc --rom ROM --image-diff build/tests/image_diff tests/scenarios/X.txt
      [--update]   write the reference pictures from this run (scenarios/goldens/<name>/<label>.png) instead of comparing
      [--out DIR]  where the run's files go (default build/scenario_out/<name>); kept, so a failure can be looked at

Scenario file (one command per line, # comments):
  save NAME | save fresh         scenarios/NAME/start/game.sav (+ game.wfc), copied; fresh: a new game (no save)
  script FILE...                 input-script files from tests/ (eos_opening_smoke.txt ...), merged by frame
  step FRAME COMMAND...          one input-script step (press A 2, acting story:4, stairs, shot is done by `shot`)
  repeat FROM TO STEP COMMAND... the step at FROM, FROM+STEP, ... below TO
  arg ARGS...                    more command-line arguments (shell words)
  env KEY=VALUE                  an environment variable for the game (EOS_SCENE_TRACE=1 ...)
  setting KEY=VALUE              a line of the fresh data folder's settings.ini (default: none, as on a first start)
  frames N                       run N frames (then exit)
  window WxH                     window size (default 1280x720)
  expect REGEX                   the log must have a line matching it
  forbid REGEX                   no line of the log may match it (always: CRASH, fatal)
  min_gap FRAMES REGEX           log lines matching REGEX that say "(frame N)" are at least FRAMES frames apart (no flicker)
  shot FRAME LABEL [PERCENT]     a picture at FRAME, compared with the reference; at most PERCENT of the pixels (default 1)
                                 may differ (scripted runs repeat exactly; the margin is for GPU rounding)
  vram_growth MB [WARMUP [REGEX]] the game's graphics memory (Linux drm fdinfo) may grow at most MB after the WARMUP-th
                                 (default 1st) log line matching REGEX (default: dungeon or ground mode); skipped where not
                                 readable. The warm-up skips first-use allocations (driver caches) that are not a leak

Exit code 0 pass, 1 fail, 77 skipped (the save or the ROM is not here: scenarios/ is git-ignored, game data never in git).
No game data is in a scenario file; the reference pictures are game art and stay in scenarios/goldens/ (git-ignored).
"""
import argparse
import os
import re
import shlex
import shutil
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKIP = 77
ALWAYS_FORBID = [r"=== CRASH", r"^fatal:", r"layout: Controls chart shown"]  # (user: the game's Controls charts are never shown)


def parse(path):
    s = {"save": None, "scripts": [], "steps": [], "args": [], "settings": [], "env": [], "frames": None, "window": "1280x720",
         "expect": [], "forbid": list(ALWAYS_FORBID), "gaps": [], "shots": [], "vram": None}
    for n, raw in enumerate(open(path, encoding="utf-8"), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        cmd, _, rest = line.partition(" ")
        rest = rest.strip()
        w = rest.split()
        if cmd == "save":
            s["save"] = rest
        elif cmd == "script":
            s["scripts"] += w
        elif cmd == "step":
            s["steps"].append((int(w[0]), " ".join(w[1:])))
        elif cmd == "repeat":
            a, b, st = int(w[0]), int(w[1]), int(w[2])
            s["steps"] += [(f, " ".join(w[3:])) for f in range(a, b, st)]
        elif cmd == "arg":
            s["args"] += shlex.split(rest)
        elif cmd == "env":
            s["env"].append(rest)
        elif cmd == "setting":
            s["settings"].append(rest)
        elif cmd == "frames":
            s["frames"] = int(rest)
        elif cmd == "window":
            s["window"] = rest
        elif cmd == "expect":
            s["expect"].append(rest)
        elif cmd == "forbid":
            s["forbid"].append(rest)
        elif cmd == "min_gap":
            s["gaps"].append((int(w[0]), " ".join(w[1:])))
        elif cmd == "shot":
            s["shots"].append((int(w[0]), w[1], float(w[2]) if len(w) > 2 else 1.0))
        elif cmd == "vram_growth":
            s["vram"] = (float(w[0]), int(w[1]) if len(w) > 1 else 1, " ".join(w[2:]) or r"layout: (dungeon|ground mode)")
        else:
            raise SystemExit(f"{path}:{n}: unknown command {cmd}")
    if not s["frames"]:
        raise SystemExit(f"{path}: no `frames`")
    return s


def script_steps(files):
    steps = []
    for f in files:
        for raw in open(os.path.join(ROOT, "tests", f), encoding="utf-8"):
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            frame, _, cmd = line.partition(" ")
            if frame.startswith("+"):
                raise SystemExit(f"{f}: relative frames (+N) are not supported in scenario scripts")
            steps.append((int(frame), cmd))
    return steps


def vram_kib(pid):
    """The process's VRAM (KiB) from its DRM file descriptors' fdinfo, or None where the driver does not say."""
    total, seen = {}, False
    try:
        for fd in os.listdir(f"/proc/{pid}/fdinfo"):
            try:
                text = open(f"/proc/{pid}/fdinfo/{fd}").read()
            except OSError:
                continue
            client = re.search(r"^drm-client-id:\s*(\d+)", text, re.M)
            mem = re.search(r"^drm-memory-vram:\s*(\d+)", text, re.M)
            if client and mem:
                total[client.group(1)] = int(mem.group(1))
                seen = True
    except OSError:
        return None
    return sum(total.values()) if seen else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("scenario")
    ap.add_argument("--skypc", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--image-diff", required=True)
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--out")
    a = ap.parse_args()
    name = os.path.splitext(os.path.basename(a.scenario))[0]
    s = parse(a.scenario)
    if not os.path.exists(a.rom):
        print(f"skip: no ROM at {a.rom}")
        return SKIP
    out = os.path.abspath(a.out or os.path.join(ROOT, "build", "scenario_out", name))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "data"))
    save = os.path.join(out, "game.sav")
    if s["save"] and s["save"] != "fresh":
        src = os.path.join(ROOT, "scenarios", s["save"], "start", "game.sav")
        if not os.path.exists(src):
            print(f"skip: no test save {src} (scenarios/ is local, never in git)")
            return SKIP
        shutil.copy(src, save)
        if os.path.exists(src[:-4] + ".wfc"):
            shutil.copy(src[:-4] + ".wfc", os.path.join(out, "game.wfc"))
    if s["settings"]:
        with open(os.path.join(out, "data", "settings.ini"), "w") as f:
            f.write("\n".join(s["settings"]) + "\n")
    steps = script_steps(s["scripts"]) + s["steps"]
    for frame, label, _ in s["shots"]:
        steps.append((frame, "shot " + os.path.join(out, label + ".png")))
    steps.sort(key=lambda x: x[0])  # (stable: a file's own order is kept within a frame)
    with open(os.path.join(out, "script.txt"), "w") as f:
        f.write("".join(f"{fr} {c}\n" for fr, c in steps))
    cmd = [a.skypc, a.rom, "--data-dir", os.path.join(out, "data"), "--save-file", save, "--input-script",
           os.path.join(out, "script.txt"), "--unpaced", "--window-size", s["window"],
           "--exit-after-frames", str(s["frames"])] + s["args"]
    env = dict(os.environ)
    env.setdefault("SDL_VIDEODRIVER", "offscreen")
    env["SDL_AUDIO_DRIVER"] = "dummy"  # (silent: agent and test runs never play sound)
    env["FFCC_NO_CRASH_DIALOG"] = "1"
    for kv in s["env"]:
        k, _, v = kv.partition("=")
        env[k] = v
    log_path = os.path.join(out, "run.log")
    print("run:", " ".join(shlex.quote(c) for c in cmd), flush=True)
    with open(log_path, "w") as log:
        proc = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=ROOT)
        samples = []  # (VRAM KiB, log size at the time)

        def sample():
            while proc.poll() is None:
                v = vram_kib(proc.pid)
                if v is not None:
                    samples.append((v, os.path.getsize(log_path)))
                time.sleep(0.25)

        sampler = threading.Thread(target=sample, daemon=True)
        if s["vram"]:
            sampler.start()
        rc = proc.wait()
        if s["vram"]:
            sampler.join()
    text = open(log_path, encoding="utf-8", errors="replace").read()
    lines = text.splitlines()
    fails = []
    if rc != 0:
        fails.append(f"exit code {rc}")
    for rx in s["expect"]:
        if not any(re.search(rx, l) for l in lines):
            fails.append(f"no log line matches: {rx}")
    for rx in s["forbid"]:
        hit = next((l for l in lines if re.search(rx, l)), None)
        if hit:
            fails.append(f"forbidden log line: {hit}")
    for gap, rx in s["gaps"]:
        frames = [int(m.group(1)) for l in lines if re.search(rx, l) for m in [re.search(r"\(frame (\d+)\)", l)] if m]
        for a_, b_ in zip(frames, frames[1:]):
            if b_ - a_ < gap:
                fails.append(f"two lines matching {rx} only {b_ - a_} frames apart (frames {a_}, {b_}; at least {gap})")
                break
    goldens = os.path.join(ROOT, "scenarios", "goldens", name)
    for frame, label, pct in s["shots"]:
        got = os.path.join(out, label + ".png")
        ref = os.path.join(goldens, label + ".png")
        if not os.path.exists(got):
            fails.append(f"no picture {label} (frame {frame})")
            continue
        if a.update:
            os.makedirs(goldens, exist_ok=True)
            shutil.copy(got, ref)
            print(f"reference written: {ref}")
            continue
        if not os.path.exists(ref):
            fails.append(f"no reference picture {ref} (make it with --update and look at it)")
            continue
        w, h = (int(x) for x in s["window"].split("x"))
        limit = int(w * h * pct / 100)
        r = subprocess.run([a.image_diff, got, ref, str(limit), "255"], capture_output=True, text=True)
        print(f"{label}: {r.stdout.strip() or r.stderr.strip()} (limit {limit})")
        if r.returncode != 0:
            fails.append(f"picture {label} differs from the reference: {got} vs {ref}")
    if s["vram"]:
        limit_mb, warmup, rx = s["vram"]
        start = None
        pos = seen = 0
        for l in text.splitlines(keepends=True):
            pos += len(l.encode("utf-8", errors="replace"))
            if re.search(rx, l):
                seen += 1
                if seen == warmup:
                    start = pos
                    break
        later = [v for v, size in samples if start is not None and size > start]
        if not samples:
            print("vram: not readable here (no drm-memory-vram in fdinfo): check skipped")
        elif len(later) < 4:
            fails.append("vram: too few samples after the start line")
        else:
            growth = (max(later) - later[0]) / 1024
            print(f"vram: {later[0] / 1024:.0f} MB at the start, at most {max(later) / 1024:.0f} MB (+{growth:.0f} MB, limit {limit_mb:.0f})")
            if growth > limit_mb:
                fails.append(f"vram grew by {growth:.0f} MB (limit {limit_mb:.0f})")
    if fails:
        print(f"FAIL {name} (files in {out}):")
        for f in fails:
            print("  - " + f)
        return 1
    print(f"PASS {name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
