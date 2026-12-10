#!/usr/bin/env python3
"""A co-op guest's own character, there and back (docs/COOP.md "Own characters"), in three runs:
 1. alone on the guild save: the game keeps the hero beside the save (.coopchar);
 2. netplay: the guest brings it into the host's Mt. Bristle, the team levels up (cheat) and is defeated; the guest keeps
    the result (.coopresult) and both games stay the same;
 3. alone again: the hero gets the level and experience, the partner is raised to match.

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

    def alone(name, card=None, result=None):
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
        log = subprocess.run(cmd, env=env, cwd=ROOT, capture_output=True, text=True, timeout=600)
        return save, log.stdout + log.stderr

    save, _ = alone("before")
    if not os.path.exists(save + ".coopchar"):
        print("FAIL: playing alone kept no character")
        return 1
    card = bytearray(open(save + ".coopchar", "rb").read())
    for i in (1, 2, 3):  # (free move slots: no "forget which move?" menu for the script to answer)
        card[0x1C + 8 * i:0x24 + 8 * i] = bytes(8)
    card_path = os.path.join(out, "card")
    with open(card_path, "wb") as f:
        f.write(card)

    host = RESUME[7:] + [f"{f} press A 2" for f in range(2500, 3201, 45)] + ["3400 levelup 5"]
    host += [f"{f} press A 2" for f in range(3500, 5000, 60)] + ["5200 faint"]
    host += [f"{f} press B 2" for f in range(5300, 12600, 90)] + [f"{f} press A 2" for f in range(5345, 12600, 90)]
    net = os.path.join(out, "together")
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "netplay_test.py"), "--skypc", a.skypc, "--rom", a.rom,
                        "--image-diff", a.image_diff, "--out", net, "--save", a.save, "--rooms", "", "--same-end",
                        "--guest-card", card_path, "--frames", "12600", "--host-steps", "|".join(host), "--guest-steps",
                        "3000 press Down 2",
                        "--both-args=--story-point|4|--acting-at-frame|2400|story:s:D03P11A/M03A0601"], env=env)
    if r.returncode:
        return r.returncode
    result = os.path.join(net, "guest", "none.sav.coopresult")
    if not os.path.exists(result):
        print("FAIL: the guest kept no result")
        return 1

    _, log = alone("after", result=result)
    want = "coop: brought home: hero level 10 exp 1634, partner level 10"
    if want not in log:
        print(f"FAIL: expected '{want}' (see {out})")
        print("\n".join(line for line in log.splitlines() if line.startswith("coop")))
        return 1
    print("PASS coop character")
    return 0


if __name__ == "__main__":
    sys.exit(main())
