#!/usr/bin/env python3
"""Co-op netplay over loopback (docs/COOP.md step 4): a host and a guest process play one dungeon. The host's script walks
the leader right, the guest's own script walks the partner up. Both must stay in the same state (hashes, no DESYNC), end
with the same picture, and the partner must have walked by the guest's input. With --online, the two meet through a
local skypc-server (tools/online_server.py): accounts, an open game, a join request and the relay, as in real play.

  python3 tools/netplay_test.py --skypc build/game/skypc --rom ROM --image-diff build/tests/image_diff --out DIR [--save F]

Exit code 0 pass, 1 fail, 77 skipped (no test save or ROM here: scenarios/ is git-ignored).
"""
import argparse
import os
import re
import shutil
import socket
import subprocess
import sys
import time

import online_server

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
END = 4200  # (long enough for the two to walk apart and for the floor's monsters to act)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--skypc", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--image-diff", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--save", default=os.path.join(ROOT, "scenarios", "eos-drenched-bluff", "start", "game.sav"))
    ap.add_argument("--online-end", choices=["leave", "kick"], help="with --online: the guest leaves, or is removed, mid-game")
    ap.add_argument("--online", action="store_true", help="meet through a local skypc-server instead of by address")
    ap.add_argument("--host-steps", help="with --rooms: the host's script after resuming, lines split by '|'")
    ap.add_argument("--guest-steps", help="with --rooms: the guest's script, lines split by '|'")
    ap.add_argument("--shot-at", help="with --rooms: screenshot frames, comma-separated")
    ap.add_argument("--players", type=int, default=2, help="how many take part (extra ones are guest3, guest4)")
    ap.add_argument("--guest-card", help="every guest's own character (a .coopchar file)")
    ap.add_argument("--both-args", default="", help="more arguments for every game, split by '|'")
    ap.add_argument("--frames", type=int, default=END)
    ap.add_argument("--same-end", action="store_true", help="the run ends where both see the same (no own cameras in town)")
    ap.add_argument("--ready", action="store_true", help="with --rooms: keep the ready check and expect it to be passed")
    ap.add_argument("--expect", action="append", default=[], help="a pattern every game's log must have (repeatable)")
    ap.add_argument("--expect-host", action="append", default=[], help="a pattern the host's log must have (repeatable)")
    ap.add_argument("--expect-guest", action="append", default=[], help="a pattern the guest's log must have (repeatable)")
    ap.add_argument("--rooms", help="testing by eye: the partner is warped away (KEY=VALUE of an EOS_WARP_* variable, "
                    "pairs split by '|'), then screenshots of both sides")
    a = ap.parse_args()
    if not os.path.exists(a.rom) or not os.path.exists(a.save):
        print("skip: no ROM or no test save")
        return 77
    if not a.online:
        return run(a, None)
    server = online_server.binary()
    if not server:
        print("skip: no server binary (./dev server build --release)")
        return 77
    with online_server.Server(server) as s:
        return run(a, s)


END_AT = 1500  # --online-end: the frame at which the guest leaves, or the host removes it


def ended(a, out, fails, text, states, own):
    """The guest's game ends at once; the host plays on alone."""
    host, guest = text["host"], text["guest"]
    for side, t in text.items():
        if "coop: connected" not in t:
            fails.append(f"{side}: never connected")
        if "coop: DESYNC" in t:
            fails.append(f"{side}: " + re.search(r"coop: DESYNC.*", t).group(0))
        if open(os.path.join(out, side, "data", "settings.ini")).read() != own[side]:
            fails.append(f"{side}: the session rewrote the settings file")
    why = "You left the game" if a.online_end == "leave" else "The connection to the game"
    if not re.search(r"^coop: the session is over \(.*" + why, guest, re.M):
        fails.append(f"guest: the game did not end with {why!r}: {re.findall(r'^coop: the session.*', guest, re.M)}")
    if "does not answer" in guest:
        fails.append("guest: it waited until the netplay timeout")
    if any(states["host"].get(f) != h for f, h in states["guest"].items()):
        fails.append("the states differ")
    if "coop: player 2 left" not in host and "coop: the shared game is over" not in host:
        fails.append("host: never noticed that the guest is gone")
    if not os.path.exists(os.path.join(out, "host", "end.png")):
        fails.append("host: did not play to the end")
    if fails:
        print(f"FAIL netplay {a.online_end} (files in {out}):")
        for f in fails:
            print("  - " + f)
        return 1
    print(f"PASS netplay {a.online_end}")
    return 0


def run(a, server):
    out = os.path.abspath(a.out)
    shutil.rmtree(out, ignore_errors=True)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    scripts = {
        # (the presses before frame 1000 resume the save, on the host only)
        "host": [f"{f} press A 2" for f in range(600, 870, 45)] + ["1000 press Right 300", "1700 press Right 300", "2400 press Down 300"],
        "guest": ["1000 press Up 300", "1700 press Left 300", "2400 press Up 300", "3000 press Left 300"],
    }
    env = dict(os.environ, SDL_AUDIO_DRIVER="dummy", FFCC_NO_CRASH_DIALOG="1", EOS_COOP_TRACE="1")
    shot_at = []
    if a.rooms is not None:
        env["EOS_WARP_WHO"] = "1"
        env.update(kv.split("=", 1) for kv in a.rooms.split("|") if kv)
        resume = scripts["host"][:-3]
        # (warp, then each takes a few steps so the game notices what is around them; both pass meanwhile in free roam)
        scripts = {"host": resume + ["1000 warp", "1400 press Right 60", "1700 press Left 60"],
                   "guest": ["1200 press Down 24", "1300 press Up 24", "1800 press Left 24", "1900 press Right 24"]}
        shot_at = [1150, 1380, 1600, 2000, 2600, 3200]
        if a.host_steps is not None:
            scripts["host"] = resume + a.host_steps.split("|")
        if a.guest_steps is not None:
            scripts["guest"] = a.guest_steps.split("|")
        if a.shot_at:
            shot_at = [int(n) for n in a.shot_at.split(",")]
    env.setdefault("SDL_VIDEODRIVER", "offscreen")
    if not a.ready:  # (the scripts walk at once; the dungeon's ready check has its own test)
        env["EOS_COOP_NO_READY"] = "1"
    for n in range(3, a.players + 1):  # (more guests, each walking a little)
        scripts[f"guest{n}"] = [f"{2400 + 300 * n} press Left 60"]
    procs, logs, own = {}, {}, {}
    for side, lines in scripts.items():
        d = os.path.join(out, side)
        os.makedirs(os.path.join(d, "data"))
        # (the guest starts with other settings: it must take the host's for the session and leave its own file alone)
        own[side] = (f"game.coop=true\ngame.coop_players={a.players}\ninterface.achievement_toasts=false\n" if side == "host" else
                     "game.coop=false\ngame.text_speed=3\ngame.dungeon_speed=2\ngame.no_tips=true\n")
        side_env = env
        if server:  # (the host's game is "story together"; it lets the guest in by itself)
            own[side] += server.settings()
            if side == "host":
                own[side] += "net.join_policy=anyone\nnet.auto_accept=true\n"
            own[side] += "coop.seamless=false\n"  # (both wait for their room before the game is made)
            side_env = dict(env, EOS_ONLINE_TEST="host" if side == "host" else "join")
            if a.online_end == "leave" and side != "host":
                side_env["EOS_ONLINE_TEST_LEAVE"] = str(END_AT)
            if a.online_end == "kick" and side == "host":
                side_env["EOS_ONLINE_TEST_KICK"] = str(END_AT)
        with open(os.path.join(d, "data", "settings.ini"), "w") as f:
            f.write(own[side])
        with open(os.path.join(d, "script.txt"), "w") as f:
            shots_lines = "".join(f"{n} shot {os.path.join(d, f'at{n}.png')}\n" for n in shot_at)
            f.write("".join(line + "\n" for line in lines) + shots_lines + f"{a.frames} shot {os.path.join(d, 'end.png')}\n")
        cmd = [a.skypc, a.rom, "--data-dir", os.path.join(d, "data"), "--input-script", os.path.join(d, "script.txt"),
               "--unpaced", "--renderer", "software", "--no-interpolate", "--window-size", "512x384",
               "--exit-after-frames", str(a.frames + 1)] + [x for x in a.both_args.split("|") if x]
        if side != "host" and a.guest_card:
            shutil.copy(a.guest_card, os.path.join(d, "none.sav.coopchar"))
        if side == "host":
            shutil.copy(a.save, os.path.join(d, "game.sav"))
            cmd += ["--save-file", os.path.join(d, "game.sav"), "--read-only-save"]
            cmd += [] if server else ["--coop-host", str(port)]
        else:  # (no save of its own: the host sends it)
            cmd += ["--save-file", os.path.join(d, "none.sav")]
            cmd += [] if server else ["--coop-join", f"127.0.0.1:{port}"]
        logs[side] = os.path.join(d, "run.log")
        procs[side] = subprocess.Popen(cmd, stdout=open(logs[side], "w"), stderr=subprocess.STDOUT, env=side_env, cwd=ROOT)
        time.sleep(2 if server else 1)  # (online: one registration a second from an address)
    fails = []
    for side, p in procs.items():
        try:
            if p.wait(timeout=600) != 0:
                fails.append(f"{side}: exit code {p.returncode}")
        except subprocess.TimeoutExpired:
            p.kill()
            fails.append(f"{side}: timed out")
    text = {side: open(path, errors="replace").read() for side, path in logs.items()}
    states = {side: dict(re.findall(r"^coop: frame (\d+) state ([0-9a-f]+)", t, re.M)) for side, t in text.items()}
    if a.online_end:
        return ended(a, out, fails, text, states, own)
    for side, t in text.items():
        if "coop: connected" not in t:
            fails.append(f"{side}: never connected")
        if "coop: DESYNC" in t:
            fails.append(f"{side}: " + re.search(r"coop: DESYNC.*", t).group(0))
    for side in scripts:
        if open(os.path.join(out, side, "data", "settings.ini")).read() != own[side]:
            fails.append(f"{side}: the session rewrote the settings file")
    if "achievement: unlocked" in text["guest"]:
        fails.append("guest: an achievement was unlocked")
    if not states["host"] or states["host"] != states["guest"]:
        fails.append(f"the states differ or are missing: host {states['host']}, guest {states['guest']}")
    for side, t in text.items():
        if a.rooms is not None:
            break
        # (in the game the partner moved up four tiles by the guest's presses, the leader right by the host's)
        if not re.search(r"^coop: slot 0 acts .*slot 0 at 10,26, slot 1 at 6,23", t, re.M):
            fails.append(f"{side}: the two did not walk as pressed")
    for side, t in text.items() if a.ready else []:
        # (nothing moves while one is still not ready; the guest presses A at frame 1900, after the host)
        done = re.search(r"^coop: all ready \(frame (\d+)\)", t, re.M)
        if "coop: ready check 1 of 2" not in t or not done or int(done.group(1)) < 1900:
            fails.append(f"{side}: no ready check that waited for both")
        elif re.search(r"^coop: slot 0 acts .*slot 0 at (?!7,26)", t[:done.start()], re.M):
            fails.append(f"{side}: the leader moved before everyone was ready")
        elif not re.search(r"^coop: slot . acts .*slot 0 at (?!7,26)", t[done.start():], re.M):
            fails.append(f"{side}: the leader never moved after the ready check")
    fails += [f"{side}: no line like {e!r}" for side, t in text.items() for e in a.expect if not re.search(e, t, re.M)]
    fails += [f"host: no line like {e!r}" for e in a.expect_host if not re.search(e, text["host"], re.M)]
    fails += [f"guest: no line like {e!r}" for e in a.expect_guest if not re.search(e, text["guest"], re.M)]
    shots = [os.path.join(out, side, "end.png") for side in scripts]
    if not all(os.path.exists(s_) for s_ in shots):
        fails.append("a screenshot is missing")
    elif not a.same_end and subprocess.run([a.image_diff, shots[0], shots[1], "0", "0"], capture_output=True).returncode == 0:
        fails.append("host and guest show the same picture: each should follow its own Pokemon " + " ".join(shots))
    if fails:
        print(f"FAIL netplay (files in {out}):")
        for f in fails:
            print("  - " + f)
        return 1
    print("PASS netplay")
    return 0


if __name__ == "__main__":
    sys.exit(main())
