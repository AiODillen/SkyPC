#!/usr/bin/env python3
"""A co-op guest's own character, there and back (docs/COOP.md "Own characters"), in three runs:
 1. alone on the guild save: the game keeps the hero beside the save (.coopchar);
 2. netplay: the guest brings it into the host's Mt. Bristle, the team levels up and clears it (cheats); the guest keeps
    the result (.coopresult), already while inside, and both games stay the same;
 3. alone again: the hero gets level, experience and new moves, the partner is raised to match, the item is in the bag.

  python3 tools/coop_character_test.py --skypc build/game/skypc --rom ROM --image-diff build/tests/image_diff --out DIR

Exit code 0 pass, 1 fail, 77 skipped (no test save or ROM here).
"""
import argparse
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RESUME = [f"{f} press A 2" for f in range(600, 2400, 45)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--skypc", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--image-diff", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--save", default=os.path.join(ROOT, "scenarios", "eos-guild", "start", "game.sav"))
    a = ap.parse_args()
    if not os.path.exists(a.rom) or not os.path.exists(a.save):
        print("skip: no ROM or no test save")
        return 77
    out = os.path.abspath(a.out)
    shutil.rmtree(out, ignore_errors=True)
    env = dict(os.environ, SDL_AUDIO_DRIVER="dummy", FFCC_NO_CRASH_DIALOG="1", EOS_COOP_TRACE="1")
    env.setdefault("SDL_VIDEODRIVER", "offscreen")

    def alone(name, result=None, extra={}):
        d = os.path.join(out, name)
        os.makedirs(os.path.join(d, "data"))
        save = os.path.join(d, "game.sav")
        shutil.copy(a.save, save)
        if result:
            shutil.copy(result, save + ".coopresult")
        with open(os.path.join(d, "script.txt"), "w") as f:
            f.write("".join(line + "\n" for line in RESUME))
        cmd = [a.skypc, a.rom, "--data-dir", os.path.join(d, "data"), "--save-file", save, "--input-script",
               os.path.join(d, "script.txt"), "--unpaced", "--renderer", "software", "--no-interpolate", "--window-size",
               "64x48", "--exit-after-frames", "3601"]
        log = subprocess.run(cmd, env=dict(env, **extra), cwd=ROOT, capture_output=True, text=True, timeout=600)
        return save, log.stdout + log.stderr

    save, _ = alone("before")
    if not os.path.exists(save + ".coopchar"):
        print("FAIL: playing alone kept no character")
        return 1
    card_path = os.path.join(out, "card")  # (three moves: the one learned on the way fits, no "forget which?" menu)
    shutil.copy(save + ".coopchar", card_path)

    host = RESUME[7:] + [f"{f} press A 2" for f in range(2500, 3201, 45)] + ["3400 levelup 5"]
    host += [f"{f} press A 2" for f in range(3500, 5000, 60)]
    host += ["5200 skipfloors"] + [f"{f} press A 2" for f in range(5300, 6100, 60)] + ["6100 skipfloors"]  # cleared
    host += [f"{f} press A 2" for f in range(6200, 12600, 60)]
    net = os.path.join(out, "together")
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "netplay_test.py"), "--skypc", a.skypc, "--rom", a.rom,
                        "--image-diff", a.image_diff, "--out", net, "--save", a.save, "--rooms", "", "--same-end",
                        "--guest-card", card_path, "--frames", "12600", "--host-steps", "|".join(host), "--guest-steps",
                        "3000 press Down 2",
                        "--both-args=--story-point|4|--acting-at-frame|2400|story:s:D03P11A/M03A0601"],
                       env=dict(env, EOS_TEST_GUEST_ITEM="1"))  # (an Oran Berry in the guest's bag)
    if r.returncode:
        return r.returncode
    result = os.path.join(net, "guest", "none.sav.coopresult")
    if not os.path.exists(result):
        print("FAIL: the guest kept no result")
        return 1

    guest = open(os.path.join(net, "guest", "run.log"), errors="replace").read()
    if "kept your character's progress (level 10, 0 items)" not in guest:
        print("FAIL: nothing was kept while still in the dungeon")
        return 1
    save, log = alone("after", result=result, extra={"EOS_TEST_SAVE_AFTER_HOME": "1"})
    want = ["coop: brought home: hero level 10 exp 1634, partner level 10, new moves, 1 items",
            "coop: item 70 delivered to the bag"]
    for line in want:
        if line not in log:
            print(f"FAIL: expected '{line}' (see {out})")
            print("\n".join(x for x in log.splitlines() if x.startswith("coop")))
            return 1
    if os.path.exists(save + ".coopresult"):
        print("FAIL: the record stayed after the save was written: the items would come again")
        return 1
    print("PASS coop character")
    return 0


if __name__ == "__main__":
    sys.exit(main())
