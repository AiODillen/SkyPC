#!/usr/bin/env python3
"""Co-op camera check (docs/COOP.md, build step 1): the dungeon camera's *position* may follow another team member without
changing the game. Plays tests/coop_camera_walk.txt from the Drenched Bluff test save twice, once as the game does and once
with EOS_COOP_CAMERA_SLOT=mid (coop_hooks.cpp: the camera sits between leader and partner, the co-op default), dumps main RAM at a few frames and checks:
  - the dungeon struct is the same in both runs except the camera's own fields (display_data) and the sprites' screen
    positions (each entity's animation control, entity +0x2C..+0xA8; monster::pixel_pos, monster +0x182);
  - the second run's camera really is between the two.

  python3 tools/coop_camera_test.py --skypc build/game/skypc --rom ROM [--out DIR]
Exit 0 pass, 1 fail, 77 skipped (no ROM or test save).
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKIP = 77
BASE = 0x02000000
DUNGEON_PTR = 0x02354138
TEAM = 0x12B28                    # dungeon + this: the team's entity pointers
DISPLAY, DISPLAY_SIZE = 0x1A21C, 0x48  # dungeon + this: display_data (camera, minimap flags, touch-screen numbers)
ENTITY_SIZE, ANIM = 0xB8, (0x2C, 0xA8)
MONSTERS, MONSTER_SIZE, SCREEN_POS = 0x7F4, 0x240, (0x182, 0x186)  # dungeon::monsters[20]; monster::pixel_pos (on screen)
FRAMES = [9100, 9400, 9700, 9800, 9900]


def run(a, out, slot):
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "data"))
    src = os.path.join(ROOT, "scenarios", "eos-drenched-bluff", "start")
    for f in ("game.sav", "game.wfc"):
        if os.path.exists(os.path.join(src, f)):
            shutil.copy(os.path.join(src, f), out)
    cmd = [a.skypc, a.rom, "--data-dir", os.path.join(out, "data"), "--save-file", os.path.join(out, "game.sav"),
           "--read-only-save", "--input-script", os.path.join(ROOT, "tests", "coop_camera_walk.txt"), "--unpaced",
           "--no-settings", "--exit-after-frames", str(FRAMES[-1] + 1)]
    for f in FRAMES:
        cmd += ["--dump-ram-at-frame", str(f), os.path.join(out, f"ram-{f}.bin")]
    env = dict(os.environ, SDL_AUDIO_DRIVER="dummy", FFCC_NO_CRASH_DIALOG="1", EOS_COOP_CAMERA_SLOT=str(slot))
    env.setdefault("SDL_VIDEODRIVER", "offscreen")
    with open(os.path.join(out, "run.log"), "w") as log:
        code = subprocess.call(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=ROOT)
    if code != 0:
        print(f"FAIL: run with camera slot {slot} exited {code} (see {out}/run.log)")
        return False
    return True


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--skypc", required=True)
    p.add_argument("--rom", required=True)
    p.add_argument("--out", default=os.path.join(ROOT, "build", "scenario_out", "coop_camera"))
    a = p.parse_args()
    if not os.path.exists(a.rom) or not os.path.exists(os.path.join(ROOT, "scenarios", "eos-drenched-bluff", "start", "game.sav")):
        print("SKIP: no ROM or no Drenched Bluff test save")
        return SKIP
    if not (run(a, os.path.join(a.out, "game"), 0) and run(a, os.path.join(a.out, "between"), "mid")):
        return 1
    ok = True
    for f in FRAMES:
        r0 = open(os.path.join(a.out, "game", f"ram-{f}.bin"), "rb").read()
        r1 = open(os.path.join(a.out, "between", f"ram-{f}.bin"), "rb").read()
        d = struct.unpack_from("<I", r0, DUNGEON_PTR - BASE)[0]
        if not d or d != struct.unpack_from("<I", r1, DUNGEON_PTR - BASE)[0]:
            print(f"FAIL: frame {f}: not in the dungeon, or the dungeon is elsewhere")
            ok = False
            continue
        first = struct.unpack_from("<I", r0, d - BASE + TEAM)[0]
        partner = struct.unpack_from("<I", r1, d - BASE + TEAM + 4)[0]
        other = []
        for i in range(d - BASE, d - BASE + 0x2D000):
            if r0[i] == r1[i]:
                continue
            off = i + BASE - d
            if DISPLAY <= off < DISPLAY + DISPLAY_SIZE:
                continue
            if MONSTERS <= off < MONSTERS + 20 * MONSTER_SIZE and SCREEN_POS[0] <= (off - MONSTERS) % MONSTER_SIZE < SCREEN_POS[1]:
                continue
            rel = (i + BASE - first) % ENTITY_SIZE
            if abs(i + BASE - first) < 0x4000 and ANIM[0] <= rel < ANIM[1]:
                continue
            other.append(off)
        if other:
            print(f"FAIL: frame {f}: the game differs at dungeon+" + " ".join(f"{o:#x}" for o in other[:20]))
            ok = False
        # The camera's pixel position (display_data +8) is halfway between leader and partner (entity +0xC >> 8, minus
        # half the screen); C division rounds toward zero.
        cam = struct.unpack_from("<hh", r1, d - BASE + DISPLAY + 8)
        leader = struct.unpack_from("<I", r1, d - BASE + TEAM)[0]
        lx, ly = struct.unpack_from("<ii", r1, leader - BASE + 0xC)
        px, py = struct.unpack_from("<ii", r1, partner - BASE + 0xC)
        half = lambda u, v: int((u + v) / 2)
        want = ((half(lx, px) >> 8) - 0x80, (half(ly, py) >> 8) - 0x6C)
        if cam != want:
            print(f"FAIL: frame {f}: camera at {cam}, between the two is {want}")
            ok = False
        else:
            print(f"frame {f}: same game, camera between the players {cam} (leader {(lx >> 8) - 0x80}, partner {(px >> 8) - 0x80})")
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
