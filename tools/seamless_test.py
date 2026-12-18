#!/usr/bin/env python3
"""Seamless play over loopback (docs/COOP.md "Seamless design"): two games, each with its own save, in town. Each walks
its own hero; each must show the other where it says it is. Paced (real time), because the two are not in lockstep.

  python3 tools/seamless_test.py --skypc build/game/skypc --rom ROM --out DIR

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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--skypc", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--save", default=os.path.join(ROOT, "scenarios", "eos-guild", "start", "game.sav"))
    ap.add_argument("--save2", help="the second player's save (default: the same)")
    ap.add_argument("--run", action="store_true", help="player one goes to a dungeon, player two joins (another save)")
    ap.add_argument("--leave", action="store_true", help="with --run: the dungeon is cleared and both come home")
    ap.add_argument("--lost", action="store_true", help="with --run: player one quits mid-dungeon; player two goes on alone")
    ap.add_argument("--menu", action="store_true", help="with --run: player two answers in the real vote window")
    ap.add_argument("--story", action="store_true", help="with --leave: player two is at the same story point")
    ap.add_argument("--on", action="store_true", help="with --leave: the starter goes straight on into another dungeon")
    ap.add_argument("--recruit", action="store_true", help="with --run: defeated enemies ask to join; one player answers for all")
    ap.add_argument("--learn", action="store_true", help="with --run: levels bring new moves; the menu is answered once for all")
    ap.add_argument("--stairs", action="store_true", help="with --run: the stairs are taken and the next floor is played")
    ap.add_argument("--defeat", action="store_true", help="with --run: the dungeon is lost")
    ap.add_argument("--players", type=int, default=2, help="with --run: how many (2-4)")
    ap.add_argument("--stay", action="store_true", help="with --run: player two stays")
    ap.add_argument("--online", action="store_true", help="meet through a local skypc-server, joining while both games run")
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


def run(a, server):
    out = os.path.abspath(a.out)
    shutil.rmtree(out, ignore_errors=True)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    resume = [f"{f} press A 2" for f in range(600, 870, 45)]
    scripts = {"one": resume + ["1600 press Left 60"], "two": resume + ["1900 press Right 20", "1920 press Down 30"]}
    if a.on:
        end = 14000
    env = dict(os.environ, SDL_AUDIO_DRIVER="dummy", FFCC_NO_CRASH_DIALOG="1", EOS_COOP_TRACE="1")
    env.setdefault("SDL_VIDEODRIVER", "offscreen")
    end = 3000
    extra = {"one": [], "two": []}
    if a.run:
        end = 6000
        scripts["one"] = resume + ["1300 acting story:s:D03P11A/M03A0601"] + [f"{f} press A 2" for f in range(1400, 3600, 45)] \
            + [f"{f} press Right 20" for f in range(4800, 5800, 200)]
        scripts["two"] = resume + [f"{f} press Up 20" for f in range(4500, 5800, 200)]
        extra["one"] = ["--story-point", "4"]
        if a.story:
            extra["two"] = ["--story-point", "4"]
            scripts["two"] += [f"{f} shot {os.path.join(out, 'two', f'scene{f}.png')}" for f in (8100, 8500, 8900)]
        if a.lost:
            scripts["two"] = resume + [f"{f} press Up 20" for f in range(3600, 7800, 200)]
        if a.leave:
            end = 11000
            scripts["one"] = [l for l in scripts["one"] if " press Right " not in l]
            scripts["two"] = [l for l in scripts["two"] if " press Up " not in l]
            scripts["one"] += ["4400 levelup 5"]  # (more levels offer new moves: that menu is not synced yet)
            scripts["one"] += [f"{f} press A 2" for f in range(4500, 6900, 60)] + ["7000 skipfloors"] \
                + [f"{f} press A 2" for f in range(7100, 7900, 60)] + ["8000 skipfloors"] + [f"{f} press A 2" for f in range(8200, 10800, 45)]
            scripts["two"] += [f"{f} press A 2" for f in range(4500, 10200, 60)] + ["10400 press Left 60", "10500 press Down 40", "10560 press Right 40"]
        if a.defeat:
            end = 11000
            scripts["one"] = [l for l in scripts["one"] if " press Right " not in l] \
                + ["7000 faint"] + [f"{f} press A 2" for f in range(7100, 9800, 45)]
            scripts["two"] = [l for l in scripts["two"] if " press Up " not in l] \
                + [f"{f} press A 2" for f in range(4500, 9800, 60)] + ["10400 press Left 60", "10500 press Down 40", "10560 press Right 40"]
    if a.run:
        for side in ("one", "two"):
            keys = ["Right 4", "Down 4", "A 2", "Left 4", "Up 4"]  # (walking is a turn; A facing a teammate only talks)
            scripts[side] += [f"{f} press {keys[(f // 50) % 5]}" for f in range(3600, end - 400, 50)
                              if not any(l.startswith(f"{f} ") for l in scripts[side])]
    if a.run:  # (B closes the message log, which A does not; late presses only, so walking home is not disturbed)
        for side in ("one", "two"):
            scripts[side] += [f"{f} press B 2" for f in range(4430, end - 900, 170) if not any(l.startswith(f"{f} ") for l in scripts[side])]
    if a.stairs:  # (warped onto the stairs; A answers "Proceed")
        scripts["one"] = ["4400 stairs" if l.startswith("4400 ") else l for l in scripts["one"]]
        if "4400 stairs" not in scripts["one"]:
            scripts["one"].append("4400 stairs")
    if a.recruit:  # (the recruiting messages take many presses)
        for side in ("one", "two"):
            scripts[side] += [f"{f} press {'A' if f // 5 % 2 else 'B'} 2" for f in range(4600, end - 700, 55)
                              if not any(l.startswith(f"{f} ") for l in scripts[side])]
        for side in ("one", "two"):  # (the name keyboard: Start picks "END", then A)
            scripts[side] += [f"{f} press Start 2" for f in range(6000, end - 700, 220)
                              if not any(l.startswith(f"{f} ") for l in scripts[side])]
        env["EOS_TEST_RECRUIT"] = "1"
        env["EOS_TEST_ANSWERS"] = "1,1,1"  # (whoever is asked: yes, give it a name, "Tester")
        end = max(end, 12000)
    if a.learn:
        end = max(end, 17000)  # (four Pokemon level up one message at a time)
    if a.learn:  # (15 levels: more moves than fit)
        scripts["one"] += ["4400 levelup 15"]
        for side in ("one", "two"):
            scripts[side] = [l for l in scripts[side] if int(l.split()[0]) < 4400 or " press " not in l]
            keys = ["A 2", "A 2", "Up 2", "A 2"]  # (a move, "Forget", then "Yes" above the default "No")
            scripts[side] += [f"{f} press {keys[(f - 4520) // 40 % 4]}" for f in range(4520, 14500, 40)]
            walk = ["Right 4", "Down 4", "B 2", "Left 4", "Up 4"]
            scripts[side] += [f"{f} press {walk[f // 50 % 5]}" for f in range(14550, 16500, 50)]
    others = ["two", "three", "four"][:a.players - 1]
    for side in others[1:]:
        scripts[side], extra[side] = list(scripts["two"]), list(extra["two"])
    procs, logs = {}, {}
    for side, lines in scripts.items():
        d = os.path.join(out, side)
        os.makedirs(os.path.join(d, "data"))
        with open(os.path.join(d, "data", "settings.ini"), "w") as f:
            f.write("interface.achievement_toasts=false\n")
            if server:  # (the first opens its game once it runs, the others ask to join theirs)
                f.write(server.settings() + ("net.join_policy=anyone\nnet.auto_accept=true\n" if side == "one" else ""))
        if a.on:
            if side == "one":
                lines = lines + ["8100 acting story:s:D03P11A/M03A0601"] + [f"{f} press A 2" for f in range(10800, 13800, 45)]
            else:
                lines = [l for l in lines if " press Left " not in l and " press Down " not in l and " press Right " not in l] + [f"{f} press A 2" for f in range(10230, 13800, 60)]
        lines = lines + [f"{f} shot {os.path.join(d, f'at{f}.png')}" for f in os.environ.get("SEAMLESS_SHOTS", "").split()]
        with open(os.path.join(d, "script.txt"), "w") as f:
            f.write("".join(line + "\n" for line in sorted(lines, key=lambda l: int(l.split()[0]))) + f"{end - 200} shot {os.path.join(d, 'town.png')}\n")
        shutil.copy(a.save2 if side != "one" and a.save2 else a.save, os.path.join(d, "game.sav"))
        cmd = [a.skypc, a.rom, "--data-dir", os.path.join(d, "data"), "--input-script", os.path.join(d, "script.txt"),
               "--save-file", os.path.join(d, "game.sav"), "--renderer", "software", "--no-interpolate",
               "--window-size", "512x384", "--exit-after-frames",
               str(end + (2000 if a.lost else 0) if side != "one" else 4200 if a.lost else end + 300), "--seamless"]
        cmd += extra[side]
        if side == "one":  # (joiners write their copies: a read-only game brings no character along)
            cmd += ["--read-only-save"]
        env.setdefault("EOS_TEST_RUN_SEED", "7")
        side_env = dict(env, EOS_SEAMLESS_VOTE="stay" if a.stay else "join") if side != "one" else env
        if a.leave:
            side_env = dict(side_env, EOS_TEST_FOUND_MONEY="600")
        if a.leave and not a.story and side != "one":
            side_env = dict(side_env, EOS_SEAMLESS_ELSEWHERE="1")
        if a.menu and side == "two":
            del side_env["EOS_SEAMLESS_VOTE"]
            side_env["EOS_SEAMLESS_SHOT"] = os.path.join(d, "vote.png")
        if os.environ.get("SEAMLESS_DUMP"):
            side_env = dict(side_env, EOS_HASH_DUMP=d)
        if server:  # (the save is resumed by frame 900; the meeting happens in play)
            side_env = dict(side_env, EOS_ONLINE_TEST="host" if side == "one" else "join", EOS_ONLINE_TEST_AT="1000")
        else:
            cmd += ["--coop-host", str(port)] if side == "one" else ["--coop-join", f"127.0.0.1:{port}"]
        logs[side] = os.path.join(d, "run.log")
        procs[side] = subprocess.Popen(cmd, stdout=open(logs[side], "w"), stderr=subprocess.STDOUT, env=side_env, cwd=ROOT)
        time.sleep(3 if side == "one" else 0)  # (the second joins a game already running)
    fails = []
    for side, p in procs.items():
        try:
            if p.wait(timeout=600) != 0:
                fails.append(f"{side}: exit code {p.returncode}")
        except subprocess.TimeoutExpired:
            p.kill()
            fails.append(f"{side}: timed out")
    text = {side: open(path, errors="replace").read() for side, path in logs.items()}
    if a.run:
        want = ["seamless: 0 join"] if a.stay else ["seamless: in step"]
        for side, t in text.items():
            if "coop: DESYNC" in t:
                fails.append(f"{side}: " + re.search(r"coop: DESYNC.*", t).group(0))
            if a.stay:
                continue
            fails += [f"{side}: no line {w!r}" for w in want if w not in t]
            least = 5 if a.learn or a.recruit else 10  # (--learn: the questions take most of the run)
            if not a.lost and len(re.findall(r"^seamless: turn \d+ ", t, re.M)) < least:
                fails.append(f"{side}: fewer than {least} turns taken")
            if not a.stay and not a.lost and t.count(" (a guest's)") < min(a.players - 1, 3):
                fails.append(f"{side}: not every joiner's own character is in the team")
            if "strayed" in t:
                fails.append(f"{side}: " + re.search(r"seamless: turn \d+: strayed.*", t).group(0))
        for side, t in text.items():  # (the turn pill, coop_turn.hpp: shown in every game of a run, a chip per player)
            if not a.stay and "coop: turn bar: " not in t:
                fails.append(f"{side}: no turn indicator state in the log")
            elif not a.stay and not a.lost and not re.search(r"^coop: turn bar: free roam \[" + ",".join(["free"] * a.players) + r"\]", t, re.M):
                fails.append(f"{side}: no free roam state with {a.players} chips")
        if a.recruit:  # (one player is asked: their game says "You are answering", the others "Player N is answering")
            for side, t in text.items():
                m = re.search(r"^seamless: question asked \(player (\d) answers\)", t, re.M)
                if not m:
                    continue
                you = "seamless: answered " in t
                if not re.search(r"^coop: turn bar: answering " + (r"\(you\) " if you else "") + "P" + m.group(1) + r" \[", t, re.M):
                    fails.append(f"{side}: the turn indicator does not show player {m.group(1)} answering{' (you)' if you else ''}")
        if a.recruit:
            asked = {side: len(re.findall(r"^seamless: question asked", t, re.M)) for side, t in text.items()}
            here = sum(t.count("seamless: answered ") for t in text.values())
            if min(asked.values()) < 1 or len(set(asked.values())) != 1:
                fails.append(f"no recruiting question, or not in every game: {asked}")
            elif here != asked["one"] or sum(len(re.findall(r"^seamless: player \d answered ", t, re.M)) for t in text.values()) != here * (a.players - 1):
                fails.append("a question was not answered once and taken by the others")
            lists = {side: re.findall(r"^seamless: question settled .*$", t, re.M) for side, t in text.items()}
            if len({tuple(v) for v in lists.values()}) != 1:
                fails.append("the answers differ between the games")
            done = {side: re.findall(r"^seamless: test: recruited (\d+)", t, re.M) for side, t in text.items()}
            if not re.search(r"sent to the assembly", text["two"] + text["one"]):
                fails.append("no recruit was sent to the assembly")
            sent = {side: len(re.findall(r"^seamless: recruit sent to the assembly", t, re.M)) for side, t in text.items()}
            if sorted(sent.values()) != [0, 1]:  # only the defeater's game gets the recruit, and in its roster
                fails.append(f"the recruit should go to one game's assembly only: {sent}")
            if len({tuple(v) for v in done.values()}) != 1 or not all(done.values()):
                fails.append(f"the recruit did not end the same everywhere: {done}")
        if a.learn:
            here = sum(t.count("seamless: answered ") for t in text.values())
            there = {side: len(re.findall(r"^seamless: player \d answered ", t, re.M)) for side, t in text.items()}
            if not here or sum(there.values()) != here * (a.players - 1):
                fails.append(f"questions answered {here} times, taken by the others {there}")
            lists = {side: re.findall(r"^seamless: question settled .*\) ?([0-9a-f]*)$", t, re.M) for side, t in text.items()}
            if len({tuple(v) for v in lists.values()}) != 1:
                fails.append("the move lists after the questions differ between the games")
        if a.stairs:  # (action 38: the stairs; turns after it prove both are on the next floor)
            for side, t in text.items():
                m = re.search(r"^seamless: turn (\d+) slot -?\d+ action 38 ", t, re.M)
                if not m:
                    fails.append(f"{side}: the stairs were not taken")
                elif len(re.findall(r"^seamless: turn \d+ ", t[m.end():], re.M)) < 5:
                    fails.append(f"{side}: fewer than 5 turns after the stairs")
        if a.leave:
            found = re.search(r"seamless: dungeon result 1, money (\d+)", text["one"])  # (600 given, plus coins picked up)
            share = f"seamless: your share of the money: {int(found.group(1)) // a.players if found else 600 // a.players}"
            fails += [f"{s}: no line {share!r}" for s in others if share not in text[s]]
        if a.defeat:
            for s in others:
                t = text[s]
                after = t[t.find("seamless: home to map"):] if "seamless: home to map" in t else ""
                if len(set(re.findall(r"^seamless: map \d+ own (\d+,\d+)", after, re.M))) < 2:
                    fails.append(f"{s}: not home and walking after the defeat")
                if "seamless: watching their story" in t or "your share" in t:
                    fails.append(f"{s}: treated as a win")
        if a.leave:
            fails += [f"two: no line {w!r}" for w in ["coop: team back", "seamless: run over (the dungeon ended", "seamless: the story goes on" if a.story else "seamless: watching their story",
                       "seamless: the scenes are over",
                       "coop: brought home"]
                      if w not in text["two"] and not (a.story and w in ("coop: brought home", "seamless: the scenes are over"))]
            if not a.story:
                after = text["two"][text["two"].find("seamless: home to map"):] if "seamless: home to map" in text["two"] else ""
                spots = set(re.findall(r"^seamless: map \d+ own (\d+,\d+)", after, re.M))
                if len(spots) < 2:
                    fails.append(f"two: not home and walking after watching: {spots}")
        if a.lost:
            t = text["two"]
            after = t[t.find("seamless: alone in the dungeon"):]
            if "seamless: alone in the dungeon" not in t:
                fails.append("two: did not go on alone")
            elif "coop: slot" not in after:
                fails.append("two: nobody took a turn after the other was gone")
        if a.on:
            for side, t in text.items():
                if t.count("seamless: in step") < 2:
                    fails.append(f"{side}: not in step a second time")
            if "seamless: going on with player 1" not in text["two"]:
                fails.append("two: was asked again instead of going on")
        if a.stay and "seamless: 0 join" not in text["one"]:
            fails.append("one: the vote did not end with nobody joining")
        states = {side: dict(re.findall(r"^seamless: turn (\d+) slot -?\d+ action \d+ state ([0-9a-f]+)", t, re.M)) for side, t in text.items()}
        if not a.stay and any(states["one"][f] != states[s][f] for s in others for f in set(states["one"]) & set(states[s])):
            fails.append(f"the states differ: {states}")
        if fails:
            print(f"FAIL seamless run (files in {out}):")
            for f in fails:
                print("  - " + f)
            return 1
        print("PASS seamless run")
        return 0
    own = {side: re.findall(r"^seamless: map (\d+) own (\d+),(\d+)", t, re.M) for side, t in text.items()}
    seen = {side: re.findall(r"^seamless: map (\d+) other \d at (\d+),(\d+)", t, re.M) for side, t in text.items()}
    for side, other in (("one", "two"), ("two", "one")):
        if "seamless: players 3" not in text[side]:
            fails.append(f"{side}: never saw the other player")
        if not own[side] or not seen[side]:
            fails.append(f"{side}: no walking: own {own[side][-1:]}, other {seen[side][-1:]}")
        elif own[other] and (seen[side][-1][0] != own[other][-1][0] or
                             max(abs(int(seen[side][-1][i]) - int(own[other][-1][i])) for i in (1, 2)) > 1):
            fails.append(f"{side}: shows the other at {seen[side][-1]}, which is at {own[other][-1]}")
    for side in ("one", "two"):  # (the partner is drawn while alone, hidden while the other is on the map; coop_ground.cpp)
        states = re.findall(r"^coop: partner (hidden|shown)$", text[side], re.M)
        if "hidden" not in states:
            fails.append(f"{side}: the partner is still drawn with the other player on the map: {states}")
    if re.findall(r"^coop: partner (hidden|shown)$", text["one"], re.M)[:2] != ["shown", "hidden"]:
        fails.append("one: the partner should be drawn while alone, then hidden when the other comes (and shown again when it goes)")
    if own["one"] and own["two"] and own["one"][-1] == own["two"][-1]:
        fails.append("both ended on the same spot: they did not walk as scripted")
    if fails:
        print(f"FAIL seamless (files in {out}):")
        for f in fails:
            print("  - " + f)
        return 1
    print("PASS seamless")
    return 0


if __name__ == "__main__":
    sys.exit(main())
