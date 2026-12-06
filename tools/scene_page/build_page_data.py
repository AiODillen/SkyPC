#!/usr/bin/env python3
"""Turns the survey runs ($SCENE_PAGE_WORK/runs/*/: survey.csv, frames/, run.log; default ../work/survey) into the cutscene page's scenes.json and one picture per scene.

Groups the survey's two-screen intervals by scene script (+ map when there is no script), picks the most detailed 60-frame
shot inside each group's longest interval (avoids fades), and finds the scene_layouts.txt row that applies there today
(first match wins, same fields as game/src/scene_layout: chapter, map, enter, ovl, script).
Usage: python3 build_page_data.py OUT_DIR
"""
import csv
import os
import json
import re
import sys
from pathlib import Path

from PIL import Image, ImageStat

ROOT = Path(__file__).resolve().parents[2]
W = Path(os.environ.get("SCENE_PAGE_WORK", ROOT.parent / "work" / "survey"))
RUNS = W / "runs"
TABLE = ROOT / "game" / "src" / "scene_layouts.txt"
out = Path(sys.argv[1])
(out / "img").mkdir(parents=True, exist_ok=True)

ORDER = ["opening", "beach", "guild"]  # then the story routines in chapter order


def run_order(name):
    return (ORDER.index(name), "") if name in ORDER else (len(ORDER), name)


RUN_LABEL = {"opening": "Opening to the first night", "beach": "After Beach Cave", "guild": "Crew Room"}


def run_label(name):
    if name in RUN_LABEL:
        return RUN_LABEL[name]
    m = re.match(r"EVENT_M(\d\d)_", name)
    if m:
        return f"Story M{m.group(1)} ({name})"
    m = re.match(r"EVENT_S(\d\d)_", name)
    return f"Special episodes S{m.group(1)} ({name})" if m else name


# --- scene_layouts.txt rows -------------------------------------------------------------------------------------------
rows = []
for n, line in enumerate(TABLE.read_text(encoding="utf-8").splitlines(), 1):
    body, _, note = line.partition("#")
    fields = dict(f.split("=", 1) for f in body.split() if "=" in f)
    if not fields:
        continue
    rows.append({"line": n, "fields": fields, "note": note.strip(), "text": body.strip()})


def row_matches(f, s):
    if "chapter" in f:
        c = f["chapter"].split(".")
        if int(c[0]) != s["chapter"] or (len(c) > 1 and int(c[1]) != s["step"]):
            return False
    if "map" in f and int(f["map"]) != s["map"]:
        return False
    if "enter" in f and int(f["enter"]) != s["enter"]:
        return False
    if "ovl" in f and int(f["ovl"]) not in s["ovl"]:
        return False
    if "script" in f:
        want, have = f["script"], s["script"]
        if want.endswith("*"):
            if not have.startswith(want[:-1]):
                return False
        elif want != have and want != have.rsplit("/", 1)[-1]:
            return False
    return True


# --- trace states -------------------------------------------------------------------------------------------------------
SCENE = re.compile(r"^SCENE f=(\d+) chapter=(\d+)\.(\d+) map=(-?\d+) enter=(-?\d+) ovl=([\d,]*) script=(\S+)")


def states(run):
    st = []
    for line in (RUNS / run / "run.log").read_text(errors="replace").splitlines():
        m = SCENE.match(line)
        if m:
            st.append((int(m.group(1)), {"chapter": int(m.group(2)), "step": int(m.group(3)), "map": int(m.group(4)),
                                         "enter": int(m.group(5)), "ovl": {int(x) for x in m.group(6).split(",") if x},
                                         "script": m.group(7)}))
    return st


def state_at(st, frame):
    cur = None
    for f, s in st:
        if f > frame:
            break
        cur = s
    return cur


# --- groups ---------------------------------------------------------------------------------------------------------------
groups = {}
for run_dir in sorted((p for p in RUNS.iterdir() if (p / "survey.csv").exists()), key=lambda p: run_order(p.name)):
    run = run_dir.name
    st = states(run)
    for r in csv.DictReader(open(run_dir / "survey.csv", newline="")):
        a, b = int(r["first_frame"]), int(r["last_frame"])
        key = r["scene_key"]
        script = re.search(r":script=([^:]+)", key)
        script = script.group(1) if script else "none"
        mp = re.search(r":map=(-?\d+)", key)
        main = re.search(r":main=([^:]+)", key)
        name = script.rsplit("/", 1)[-1] if script.startswith("request/") else script
        gid = name if name not in ("none",) and not name.startswith("common/") else f"{main.group(1) if main else 'x'}-map{mp.group(1) if mp else '?'}"
        g = groups.setdefault(gid, {"id": gid, "script": script, "name": name, "map": int(mp.group(1)) if mp else None,
                                    "main": main.group(1) if main else "", "intervals": [], "runs": [], "keys": set(),
                                    "top": r["top"], "bottom": r["bottom"]})
        g["intervals"].append((run, a, b, int(mp.group(1)) if mp else None))
        if run not in g["runs"]:
            g["runs"].append(run)
        g["keys"].add(key)

# A scene that changes maps (M02A0101: the guild gate on map 337, then the guild front on 198) is one entry per map: the
# map with the most time keeps the scene's own id (earlier picks stay with it), the others get "<id>_map<N>" and own_map,
# so apply_picks.py writes "script=NAME map=N" for them. (One entry per scene hid the gate on 2026-11-28.)
split = {}
for gid, g in groups.items():
    by_map = {}
    for iv in g["intervals"]:
        by_map.setdefault(iv[3], []).append(iv)
    if len(by_map) <= 1 or g["name"] in ("none",) or g["name"].startswith("common/") or "-map" in gid:
        split[gid] = dict(g, own_map=False)
        continue
    main_map = max(by_map, key=lambda m: sum(y - x + 1 for _, x, y, _m in by_map[m]))
    for m, ivs in by_map.items():
        sid = gid if m == main_map else f"{gid}_map{m}"
        split[sid] = dict(g, id=sid, map=m, intervals=ivs, own_map=m != main_map,
                          runs=[r for r in g["runs"] if any(iv[0] == r for iv in ivs)])
groups = split

scenes = []
for gid, g in groups.items():
    run, a, b, _m = max(g["intervals"], key=lambda t: t[2] - t[1])
    frames = RUNS / run / "frames"
    best, best_score = None, -1.0
    for f in range(((a + 59) // 60) * 60, b + 1, 60):
        p = frames / f"frame_{f:06d}.png"
        if not p.exists():
            continue
        im = Image.open(p).convert("RGB")
        top, bottom = im.crop((0, 0, 256, 192)), im.crop((256, 0, 512, 192))
        # both screens should show something: score the less detailed one (stddev) plus a little brightness
        score = min(sum(ImageStat.Stat(x).stddev) + sum(ImageStat.Stat(x).mean) * 0.1 for x in (top, bottom))
        if score > best_score:
            best, best_score = (p, f), score
    if best is None:  # (shorter than the 60-frame shot step: the survey's own first-frame shot)
        p = RUNS / run / "shots" / f"frame_{a:06d}.png"
        if not p.exists():
            continue
        best = (p, a)
    img_name = f"{len(scenes):03d}.png"
    Image.open(best[0]).convert("RGB").save(out / "img" / img_name, optimize=True)
    s = state_at(states(run), best[1])
    row = None
    if s:
        row = next((r for r in rows if row_matches(r["fields"], s)), None)
    total = sum(y - x + 1 for _, x, y, _m in g["intervals"])
    scenes.append({
        "id": gid, "name": g["name"] + (f" (map {g['map']})" if g.get("own_map") else ""), "script": g["script"],
        "map": g["map"], "main": g["main"], "ownMap": g.get("own_map", False),
        "run": run, "section": run_label(g["runs"][0]), "frame": best[1], "first": a, "last": b,
        "seconds": round(total / 60, 1), "intervals": len(g["intervals"]),
        "chapter": f"{s['chapter']}.{s['step']}" if s else "",
        "img": "img/" + img_name,
        "row": {"line": row["line"], "text": row["text"], "note": row["note"],
                "show": row["fields"].get("show", "auto"), "other": row["fields"].get("other", "overlay")} if row else None,
        "topInfo": g["top"], "bottomInfo": g["bottom"],
    })

json.dump(scenes, open(out / "scenes.json", "w"), indent=0, ensure_ascii=False)
print(len(scenes), "scenes;", sum(1 for s in scenes if s["row"]), "with a table row;", len(groups), "groups")
