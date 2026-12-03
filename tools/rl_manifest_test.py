#!/usr/bin/env python3
"""recomplauncher.json against the game's settings: every value a launcher setting writes is one the game takes, and the
"defaults" it shows for a key missing from settings.ini are the game's own. Usage: rl_manifest_test.py TEST_SETTINGS MANIFEST"""
import json
import os
import subprocess
import sys
import tempfile

tool, manifest = sys.argv[1], sys.argv[2]
with tempfile.TemporaryDirectory() as tmp:
    path = os.path.join(tmp, "defaults.ini")
    subprocess.run([tool, "--defaults", path], check=True)
    with open(path, encoding="utf-8") as f:
        game = dict((k.strip(), v.strip()) for k, v in (l.split("=", 1) for l in f if "=" in l and not l.startswith("#")))
fails = []
for s in json.load(open(manifest, encoding="utf-8"))["settings"]:
    writes = [(k, v) for c in s.get("choices", []) for k, v in c["set"].items()]
    slider = s.get("slider")
    if slider:
        writes += [(slider["key"], slider.get("format", "%g") % slider[end]) for end in ("min", "max")]
    for k, v in writes:
        if k not in game or subprocess.run([tool, "--accepts", k, v]).returncode != 0:
            fails.append(f"{s['id']}: the game does not take {k} = {v}")
    for k in {k for k, _ in writes}:
        if s.get("defaults", {}).get(k) != game.get(k):
            fails.append(f"{s['id']}: default of {k} is {s.get('defaults', {}).get(k)!r}, the game's is {game.get(k)!r}")
print("\n".join(fails) or "ok")
sys.exit(1 if fails else 0)
