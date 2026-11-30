#!/usr/bin/env python3
"""Writes the cutscene layout page's picks into game/src/scene_layouts.txt.

Usage: tools/scene_page/apply_picks.py SCENES_JSON PICKS_DIR [--dry-run]
  SCENES_JSON  the page's scenes.json (tools/scene_page/build_page_data.py), which names the row that applied to each scene
  PICKS_DIR    the page's `choices` collection saved as JSON files (ArtifactData list with out_dir: PICKS_DIR/<id>.json)

A pick that equals what the table does already is skipped. A scene whose row matches only its own script (script=NAME, with or
without map=) gets that row edited in place; a scene covered by a shared row (map=12, ovl=1, chapter=...) or by no row gets a
row of its own, placed just before the shared row (the first matching row wins) or, without one, at the end of the table.
"""
import json
import re
import sys
from pathlib import Path

TABLE = Path(__file__).resolve().parents[2] / "game" / "src" / "scene_layouts.txt"
MATCH = ("chapter", "map", "enter", "ovl", "script")


def doc_id(s):
    return re.sub(r"[^A-Za-z0-9_-]", "_", s)


def main():
    scenes = {doc_id(s["id"]): s for s in json.load(open(sys.argv[1], encoding="utf-8"))}
    picks = {}
    for f in sorted(Path(sys.argv[2]).glob("*.json")):
        d = json.load(open(f, encoding="utf-8"))
        picks[f.stem] = d.get("data", d)
    dry = "--dry-run" in sys.argv
    lines = TABLE.read_text(encoding="utf-8").split("\n")
    edits, inserts, appends, report = {}, {}, [], []
    for pid, p in sorted(picks.items()):
        s = scenes.get(pid)
        if not s:
            report.append(f"skip {pid}: not on the page")
            continue
        row = s.get("row")
        now_show, now_other = (row["show"], row["other"]) if row else ("auto", "overlay")
        show, other = p.get("show") or now_show, p.get("other") or now_other
        if (show, other) == (now_show, now_other):
            continue
        layout = f"show={show}" + (f" other={other}" if other != "overlay" else "")
        if s["script"].startswith("request/"):
            match = f"script={s['script'].rsplit('/', 1)[-1]}"
        elif s["script"] not in ("none", ""):
            match = f"script={s['script']}"
        else:
            match = f"map={s['map']}"
        if s.get("ownMap"):  # (one map of a scene that changes maps: its own row, before the scene's general one)
            match += f" map={s['map']}"
        note = p.get("note") or ""
        label = s["name"] if s["name"] != "none" else f"map {s['map']}"
        if row:
            body, _, comment = lines[row["line"] - 1].partition("#")
            fields = dict(f.split("=", 1) for f in body.split() if "=" in f)
            own = set(fields) & set(MATCH) <= {"script", "map"} and "script" in fields \
                and fields["script"].rsplit("/", 1)[-1] == s["script"].rsplit("/", 1)[-1] \
                and (not s.get("ownMap") or fields.get("map") == str(s["map"]))
            if own:
                keep = " ".join(f"{k}={v}" for k, v in fields.items() if k in MATCH)
                text = f"{keep} {layout}"
                tail = comment.strip().replace("(layout page)", "").strip() or s["name"]
                tail += f"; {note}" if note else ""
                edits[row["line"]] = (text.ljust(48) + f"# {tail} (layout page)").rstrip()
                report.append(f"edit line {row['line']}: {text}")
                continue
            inserts.setdefault(row["line"], []).append(f"{match} {layout}".ljust(48) + f"# {label}{': ' + note if note else ''} (layout page)")
            report.append(f"insert before line {row['line']}: {match} {layout}")
        else:
            appends.append(f"{match} {layout}".ljust(48) + f"# {label}{': ' + note if note else ''} (layout page)")
            report.append(f"append: {match} {layout}")
    out = []
    for n, line in enumerate(lines, 1):
        out.extend(inserts.get(n, []))
        out.append(edits.get(n, line))
    if appends:
        while out and out[-1] == "":
            out.pop()
        header = "# Picked on the cutscene layout page (tools/scene_page), scenes no row above covers."
        if header not in out:
            out += ["", header]
        out += appends + [""]
    print("\n".join(report))
    if not dry:
        TABLE.write_text("\n".join(out), encoding="utf-8")


main()
