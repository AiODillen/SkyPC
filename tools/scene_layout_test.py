#!/usr/bin/env python3
"""Scene layout table test (ctest scene_layout_table): every `script=SCENE` row of game/src/scene_layouts.txt is played.

For each row whose scene has a level in game/src/story_points.txt (scene rows), the scene is started by itself from the
guild test save (Continue, then `acting story:s:LEVEL/SCENE` while walking, A pressed through its talk), with
EOS_SCENE_TRACE=1. The test checks that the row itself was chosen (the trace line "-> line N"), then compares a picture a
little after it took effect with the reference in scenarios/goldens/scene_layouts/<SCENE>.png. The frame of the picture is
kept beside the reference (<SCENE>.frame), so a check is one run; --update makes both (two runs: find the frame, then shoot).

  python3 tools/scene_layout_test.py --skypc build/game/skypc --rom ROM --image-diff build/tests/image_diff [--update]
      [--only SCENE,...] [--jobs 4]

Rows that are not single scenes (map=, ovl=, chapter=, request/..., common/...) are listed as covered elsewhere or not
covered; the scenario tests in tests/scenarios/ cover the dungeon row (beach_cave_layout) and walking (story_* tests).
Exit 0 pass, 1 fail, 77 skip (no save or ROM).
"""
import argparse
import concurrent.futures as cf
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SAVE = os.path.join(ROOT, "scenarios", "eos-guild", "start", "game.sav")
GOLD = os.path.join(ROOT, "scenarios", "goldens", "scene_layouts")
START = 2400        # the scene is asked for here (the guild save is walking by then)
LENGTH = 2400       # frames the scene may take to reach its row
AFTER = 90          # the picture is taken this many frames after the row took effect (a glide or fade has settled)
WINDOW = (1280, 720)
# Rows a scene started by itself cannot reach (they need the story's own order); the scenario named covers them.
STORY_ORDER = {"M01A0103_map328": "opening_layouts (map 328 is set by the opening routine before the wake-up scene)"}


def rows():
    out = []
    for n, line in enumerate(open(os.path.join(ROOT, "game", "src", "scene_layouts.txt"), encoding="utf-8"), 1):
        body = line.split("#", 1)[0].strip()
        if body:
            out.append((n, body, line.split("#", 1)[1].strip() if "#" in line else ""))
    return out


def levels():
    lv = {}
    for line in open(os.path.join(ROOT, "game", "src", "story_points.txt"), encoding="utf-8"):
        w = line.split()
        if len(w) == 5 and w[0] == "scene":
            lv.setdefault(w[4], [])
            if w[3] not in lv[w[4]]:
                lv[w[4]].append(w[3])
    return lv


def run(skypc, rom, out, scene, level, shot_frame):
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "data"))
    shutil.copy(SAVE, os.path.join(out, "game.sav"))
    steps = [f"{f} press A 2" for f in range(600, START, 45)]
    steps.append(f"{START} acting story:s:{level}/{scene}")
    steps += [f"{f} press A 2" for f in range(START + 100, START + LENGTH, 45)]
    if shot_frame:
        steps.append(f"{shot_frame} shot {os.path.join(out, 'shot.png')}")
    steps.sort(key=lambda s: int(s.split()[0]))
    open(os.path.join(out, "script.txt"), "w").write("\n".join(steps) + "\n")
    end = (shot_frame + 1) if shot_frame else START + LENGTH
    env = dict(os.environ, EOS_SCENE_TRACE="1", FFCC_NO_CRASH_DIALOG="1")
    env.setdefault("SDL_VIDEODRIVER", "offscreen")
    env["SDL_AUDIO_DRIVER"] = "dummy"  # (silent: agent and test runs never play sound)
    cmd = [skypc, rom, "--data-dir", os.path.join(out, "data"), "--save-file", os.path.join(out, "game.sav"),
           "--input-script", os.path.join(out, "script.txt"), "--unpaced", "--window-size", f"{WINDOW[0]}x{WINDOW[1]}",
           "--exit-after-frames", str(end)]
    with open(os.path.join(out, "run.log"), "w") as log:
        rc = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=ROOT).returncode
    return rc, open(os.path.join(out, "run.log"), encoding="utf-8", errors="replace").read()


def matched_frame(log, line_no):
    for m in re.finditer(r"^SCENE f=(\d+) .* -> line (\d+) ", log, re.M):
        if int(m.group(2)) == line_no and int(m.group(1)) >= START:
            return int(m.group(1))
    return None


def check(a, n, key, scene, levels):
    """key: the row's name for its files (the scene, plus its other fields when it has some: M01A0103_map328)."""
    out = os.path.join(a.outdir, key)
    ref, frame_file = os.path.join(GOLD, key + ".png"), os.path.join(GOLD, key + ".frame")
    if a.update:
        for level in levels:  # (a scene can be listed under several levels: the row may need a particular one)
            rc, log = run(a.skypc, a.rom, out, scene, level, None)
            f = matched_frame(log, n)
            if f is not None:
                break
        else:
            return key, False, f"row {n} never chosen from levels {', '.join(levels)} (rc {rc}); see {out}/run.log"
        rc, log = run(a.skypc, a.rom, out, scene, level, f + AFTER)
        if not os.path.exists(os.path.join(out, "shot.png")):
            return key, False, f"no picture (rc {rc})"
        os.makedirs(GOLD, exist_ok=True)
        shutil.copy(os.path.join(out, "shot.png"), ref)
        open(frame_file, "w").write(f"{f} {level}\n")
        return key, True, f"reference written (row {n} at frame {f}, level {level})"
    if not os.path.exists(ref) or not os.path.exists(frame_file):
        return key, False, "no reference: run with --update and look at the pictures"
    f, level = open(frame_file).read().split()
    f = int(f)
    rc, log = run(a.skypc, a.rom, out, scene, level, f + AFTER)
    got = matched_frame(log, n)
    if re.search(r"^layout: Controls chart shown", log, re.M):
        return key, False, f"a Controls chart is shown (user: never); see {out}/run.log"
    if rc != 0 or re.search(r"=== CRASH|^fatal:", log, re.M):
        return key, False, f"exit {rc} or a crash; see {out}/run.log"
    if got != f:
        return key, False, f"row {n} chosen at frame {got}, the reference at {f}"
    limit = WINDOW[0] * WINDOW[1] // 100
    r = subprocess.run([a.image_diff, os.path.join(out, "shot.png"), ref, str(limit), "255"], capture_output=True, text=True)
    if r.returncode != 0:
        return key, False, f"picture differs ({r.stdout.strip() or r.stderr.strip()}): {out}/shot.png vs {ref}"
    return key, True, f"row {n} at frame {f}, picture ok"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--skypc", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--image-diff", required=True)
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--only")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--outdir", default=os.path.join(ROOT, "build", "scenario_out", "scene_layouts"))
    a = ap.parse_args()
    if not os.path.exists(a.rom) or not os.path.exists(SAVE):
        print("skip: no ROM or no scenarios/eos-guild save")
        return 77
    lv = levels()
    todo, other = [], []
    for n, body, note in rows():
        m = re.match(r"script=([A-Z][A-Z0-9]{3,7})\s", body + " ")
        if m and m.group(1) in lv:
            extra = [w.replace("=", "") for w in body.split() if re.match(r"(map|enter|chapter|ovl)=", w)]
            maps = re.findall(r"\bmap=(\d+)", body)  # (the row's own map first: the scene started on that level number)
            todo.append((n, "_".join([m.group(1)] + extra), m.group(1), maps + lv[m.group(1)]))
        else:
            other.append((n, body, note))
    for t in [t for t in todo if t[1] in STORY_ORDER]:
        todo.remove(t)
        other.append((t[0], f"script={t[2]} ...", "covered by " + STORY_ORDER[t[1]]))
    if a.only:
        keep = set(a.only.split(","))
        todo = [t for t in todo if t[1] in keep or t[2] in keep]
    fails = 0
    with cf.ThreadPoolExecutor(max_workers=a.jobs) as pool:
        for scene, ok, msg in pool.map(lambda t: check(a, *t), todo):
            print(f"{'ok  ' if ok else 'FAIL'} {scene}: {msg}", flush=True)
            fails += not ok
    print(f"\n{len(todo) - fails} of {len(todo)} scene rows pass. Rows not played here ({len(other)}):")
    for n, body, note in other:
        print(f"  line {n}: {body}  # {note}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
