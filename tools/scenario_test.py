#!/usr/bin/env python3
"""Scenario tests: play the game headless from a test save with scripted input, then check the log, the pictures and
(optionally) the graphics memory. One test per file in tests/scenarios/*.txt; ctest runs each as scenario_<name>.

  python3 tools/scenario_test.py --skypc build/game/skypc --rom ROM --image-diff build/tests/image_diff tests/scenarios/X.txt
      [--update]   write the reference pictures from this run (scenarios/goldens/<name>/<label>.png) instead of comparing
      [--out DIR]  where the run's files go (default build/scenario_out/<name>); kept, so a failure can be looked at

Scenario file (one command per line, # comments):
  save NAME | save fresh         scenarios/NAME/start/game.sav (+ game.wfc), copied; fresh: a new game (no save)
  dump NAME                      instead of a save: replay the F1 bug dump in scenarios/NAME (state.sky; its last
                                 settings-N.ini unless `setting` lines are given) to its checkpoint; the steps and pictures
                                 then run from there (frames are the dump's absolute frames). The dump's save is never written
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
  pair FRAME LABEL [PERCENT]     a native picture at FRAME (as shot) and LABEL_original: the same frame from a second run with the
                                 game's own rendering from the start (F4 "show original"; switching later leaves the original windows
                                 empty: the native UI kept the game from printing into them). Native rendering is presentation
                                 only, so the same input reaches the same moment
  again FRAMES                   after the run, a second one on the same save and data folder (what the first one wrote), with
                                 the same steps below FRAMES and without the `arg` lines; its log is run2.log
  replay LABEL                   the first run is recorded (--record-input), then played again from the same save and
                                 settings with the recording as its input (the `arg` lines kept): its picture LABEL (a
                                 `shot` label) must equal the first run's; expect_again / forbid_again read its log
  again FRAMES UPTO              the same, taking the first run's steps before UPTO only
  then step|repeat|shot|arg ...  for the second run only: the same as without `then`
  expect_again REGEX             the second run's log must have a line matching it
  forbid_again REGEX             no line of the second run's log may match it (and the ones always forbidden)
  shot FRAME LABEL [PERCENT]     a picture at FRAME, compared with the reference; at most PERCENT of the pixels (default 1)
                                 may differ (scripted runs repeat exactly; the margin is for GPU rounding)
  ui FILE [PERCENT]              drive the menus with a UI script from tests/ (--ui-script); each picture it saves (shot:NAME)
                                 is compared with the reference ui_NAME.png like `shot`
  launcher                       a fake RecompLauncher: RL_SESSION points the game at a local socket; the launcher answers
                                 "quiet" and keeps every line the game sends (launcher.log). Not on Windows
  expect_launcher REGEX          the game sent the launcher a line matching it
  server [rubbish|down|slow|bounty]     a fake online service on this machine, put into the settings (online.server); every
                                 request is a line "METHOD path [items=N] auth=yes|no" in server.log. rubbish: it
                                 answers HTML; down: nothing listens there; slow: DELETE is answered after 1.5 s
  expect_server REGEX / forbid_server REGEX      a line / no line of server.log matches
  expect_server_count N REGEX    exactly N lines of server.log match
  file PATH REGEX                after the run, PATH (relative to the run's folder) has a line matching REGEX
  absent PATH                    after the run there is no file PATH
  vram_growth MB [WARMUP [REGEX]] the game's graphics memory (Linux drm fdinfo) may grow at most MB after the WARMUP-th
                                 (default 1st) log line matching REGEX (default: dungeon or ground mode); skipped where not
                                 readable. The warm-up skips first-use allocations (driver caches) that are not a leak

Exit code 0 pass, 1 fail, 77 skipped (the save or the ROM is not here: scenarios/ is git-ignored, game data never in git).
No game data is in a scenario file; the reference pictures are game art and stay in scenarios/goldens/ (git-ignored).
"""
import filecmp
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
ALWAYS_FORBID = [r"=== CRASH", r"^fatal:", r"layout: Controls chart shown", r"^native check: FAIL", r"^VANISH "]  # (user: the game's Controls charts are never shown)


def parse(path):
    s = {"save": None, "scripts": [], "steps": [], "args": [], "settings": [], "env": [], "frames": None, "window": "1280x720",
         "expect": [], "forbid": list(ALWAYS_FORBID), "gaps": [], "shots": [], "vram": None, "ui": None,
         "launcher": False, "expect_launcher": [], "dump": None,
         "server": None, "expect_server": [], "forbid_server": [], "server_counts": [], "files": [], "absent": [], "pairs": [],
         "seeds": [], "again": None, "again_upto": None, "then": [], "then_args": [], "then_shots": [], "replay": None, "expect_again": [], "forbid_again": list(ALWAYS_FORBID)}
    for n, raw in enumerate(open(path, encoding="utf-8"), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        cmd, _, rest = line.partition(" ")
        rest = rest.strip()
        w = rest.split()
        if cmd == "save":
            s["save"] = rest
        elif cmd == "dump":
            s["dump"] = rest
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
        elif cmd == "pair":
            f, pct = int(w[0]), float(w[2]) if len(w) > 2 else 1.0
            s["shots"].append((f, w[1], pct))
            s["pairs"].append((f, w[1] + "_original", pct))
        elif cmd == "replay":
            s["replay"] = rest
        elif cmd == "again":
            s["again"] = int(w[0])
            s["again_upto"] = int(w[1]) if len(w) > 1 else int(w[0])
        elif cmd == "then" and w[0] == "step":
            s["then"].append((int(w[1]), " ".join(w[2:])))
        elif cmd == "then" and w[0] == "repeat":
            s["then"] += [(f, " ".join(w[4:])) for f in range(int(w[1]), int(w[2]), int(w[3]))]
        elif cmd == "then" and w[0] == "shot":
            s["then_shots"].append((int(w[1]), w[2], float(w[3]) if len(w) > 3 else 1.0))
        elif cmd == "then" and w[0] == "arg":
            s["then_args"] += shlex.split(rest.partition(" ")[2])
        elif cmd == "expect_again":
            s["expect_again"].append(rest)
        elif cmd == "forbid_again":
            s["forbid_again"].append(rest)
        elif cmd == "ui":
            s["ui"] = (w[0], float(w[1]) if len(w) > 1 else 1.0)
        elif cmd == "launcher":
            s["launcher"] = True
        elif cmd == "expect_launcher":
            s["launcher"] = True
            s["expect_launcher"].append(rest)
        elif cmd == "server":
            s["server"] = rest or "normal"
        elif cmd == "expect_server":
            s["expect_server"].append(rest)
        elif cmd == "forbid_server":
            s["forbid_server"].append(rest)
        elif cmd == "expect_server_count":
            s["server_counts"].append((int(w[0]), " ".join(w[1:])))
        elif cmd == "seed":  # seed NAME TEXT: a file of the data folder before the run; \n, and {server} for its address
            s["seeds"].append((w[0], rest.partition(" ")[2]))
        elif cmd == "file":
            s["files"].append((w[0], rest.partition(" ")[2].strip()))
        elif cmd == "absent":
            s["absent"].append(rest)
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


def fake_launcher(path, log_path):
    """RecompLauncher's side of the achievement channel (Recomp Achievements SPEC.md): accepts the game, says "quiet",
    writes every line the game sends to log_path. Returns the thread (daemon) after the socket listens."""
    import socket
    if os.path.exists(path):
        os.unlink(path)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(path)
    srv.listen(4)

    def serve():
        with open(log_path, "w", encoding="utf-8") as log:
            while True:
                try:
                    conn, _ = srv.accept()
                except OSError:
                    return
                conn.sendall(b'{"t":"quiet"}\n')
                while True:
                    data = conn.recv(4096)
                    if not data:
                        break
                    log.write(data.decode("utf-8", errors="replace"))
                    log.flush()
                conn.close()

    t = threading.Thread(target=serve, daemon=True)
    t.start()
    return srv


# The one team the fake server offers: four members with 1 HP that only have Splash.
# A wanted team of two that a Heat Wave beats (1 HP, no defence, only Splash).
BOUNTY_TEAM = "1/5370696b65/" + "/".join(f"{m}.30.1.1.1.0.0.500.000000000000000000.0..254-0-0-100" for m in (94, 6))
INVADER_TEAM = "1/5370696b65/" + "/".join(f"{species}.30.1.0.0.255.255.500.000000000000000000.20..254-0-0-100" for species in (6, 94, 149, 248))


def fake_server(mode, log_path, run_log=None):
    """The online service as far as the client can tell (docs/superpowers/plans/2026-12-03-online-server-and-account.md),
    on a local port; each request is a line of log_path. Returns (url, server or None)."""
    import hashlib
    import json
    import socket
    from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
    open(log_path, "w").close()
    if mode == "down":
        with socket.socket() as s:  # (a port just freed: nothing listens there)
            s.bind(("127.0.0.1", 0))
            return f"http://127.0.0.1:{s.getsockname()[1]}", None

    held_back = []  # (invader-late: only the first question gets a team)

    class Handler(BaseHTTPRequestHandler):
        def any(self):
            raw = self.rfile.read(int(self.headers.get("Content-Length") or 0))
            try:
                body = json.loads(raw) if raw else {}
            except ValueError:
                body = None
            auth = self.headers.get("Authorization", "")
            items = f" items={len(body['items'])}" if body and "items" in body else ""
            named = ""
            if self.path in ("/v1/candidates", "/v1/bounties") and body and "team" in body:  # (numbers, not names)
                parts = body["team"].split("/")
                nameless = parts[1:2] == ["5465616d"] and all(m.split(".")[10] == "" for m in parts[2:])
                named = " nameless" if nameless else " named"
            with open(log_path, "a", encoding="utf-8") as log:
                log.write(f"{self.command} {self.path}{items}{' bad-json' if body is None else ''} "
                          f"auth={'yes' if auth.startswith('Bearer ') else 'no'}{named}\n")
            if mode == "slow" and self.command == "DELETE":
                time.sleep(1.5)
            late = mode == "invader-late" and self.path == "/v1/candidates"
            first = late and not held_back
            if first:  # (answers once the dungeon has been left)
                held_back.append(True)
                end = time.time() + 25
                while time.time() < end:
                    text = open(run_log, errors="replace").read() if os.path.exists(run_log) else ""
                    if "ledger: end " in text and " lost at bag:" in text:
                        time.sleep(4)  # (the defeat's way back to town)
                        break
                    time.sleep(0.2)
            if mode == "rubbish":
                out = b"<html>502 Bad Gateway</html>"
            elif self.path == "/v1/join":
                out = json.dumps({"account": hashlib.sha256(body["secret"].encode()).hexdigest()[:32]}).encode()
            elif self.command == "DELETE":
                out = b'{"deleted": true}'
            elif self.path == "/v1/team":
                out = b'{"score": 100}'
            elif late and not first:
                out = b'{"chance": 100, "candidates": ""}'
            elif mode == "bounty" and self.path == "/v1/bounties":
                out = json.dumps({"bounties": f"{'d' * 32} 73 {BOUNTY_TEAM}\n"}).encode()
            elif mode == "bounty" and self.path == "/v1/results":
                out = b'{"reward": 0}'
            elif mode == "bounty" and self.path == "/v1/news":
                out = b'{"news": "won 4142 bounty\\n"}'
            elif mode.startswith("invader") and self.path == "/v1/candidates":
                out = json.dumps({"chance": 100, "candidates": f"{'c' * 32} 73 {INVADER_TEAM}\n"}).encode()
            elif mode.startswith("invader") and self.path == "/v1/results":
                out = b'{"reward": 73}'
            elif mode.startswith("invader") and self.path == "/v1/news":
                out = b'{"news": "lost 4142\\n"}'
            else:
                out = b'{"refused": []}'
            self.send_response(200)
            self.send_header("Content-Length", str(len(out)))
            self.end_headers()
            self.wfile.write(out)

        do_GET = do_POST = do_DELETE = do_PUT = any

        def log_message(self, *args):
            pass

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return f"http://127.0.0.1:{server.server_address[1]}", server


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
    dump = os.path.join(ROOT, "scenarios", s["dump"]) if s["dump"] else None
    if dump and not os.path.exists(os.path.join(dump, "state.sky")):
        print(f"skip: no bug dump {dump} (scenarios/ is local, never in git)")
        return SKIP
    server_log = os.path.join(out, "server.log")
    if s["server"]:
        url, _ = fake_server(s["server"], server_log, os.path.join(out, "run.log"))
        s["settings"].append("online.server=" + url)
        for seed_name, text in s["seeds"]:
            with open(os.path.join(out, "data", seed_name), "w", encoding="utf-8") as f:
                f.write(text.replace("\\n", "\n").replace("{server}", url))
    if s["settings"]:
        with open(os.path.join(out, "data", "settings.ini"), "w") as f:
            f.write("\n".join(s["settings"]) + "\n")
    elif dump:
        inis = sorted((int(n[9:-4]), n) for n in os.listdir(dump) if re.fullmatch(r"settings-\d+\.ini", n))
        if inis:
            shutil.copy(os.path.join(dump, inis[-1][1]), os.path.join(out, "data", "settings.ini"))
    steps = script_steps(s["scripts"]) + s["steps"]
    for frame, label, _ in s["shots"]:
        steps.append((frame, "shot " + os.path.join(out, label + ".png")))
    steps.sort(key=lambda x: x[0])  # (stable: a file's own order is kept within a frame)
    with open(os.path.join(out, "script.txt"), "w") as f:
        f.write("".join(f"{fr} {c}\n" for fr, c in steps))
    if dump:  # (the post script starts at the checkpoint; the replay before it is the dump's own input)
        cmd = [a.skypc, a.rom, "--data-dir", os.path.join(out, "data"), "--load-bug-state", os.path.join(dump, "state.sky"),
               "--ignore-bug-state-version", "--mix-real-input", "--unpaced", "--window-size", s["window"],
               "--exit-after-frames", str(s["frames"])] + s["args"]
    else:
        cmd = [a.skypc, a.rom, "--data-dir", os.path.join(out, "data"), "--save-file", save, "--input-script",
               os.path.join(out, "script.txt"), "--unpaced", "--window-size", s["window"],
               "--exit-after-frames", str(s["frames"])] + s["args"]
    if s["vram"]:  # (measured over the whole run: every frame drawn, not only those near screenshots)
        cmd += ["--full-quality"]
    ui_dir = os.path.join(out, "ui")
    if s["ui"]:
        os.makedirs(ui_dir, exist_ok=True)
        cmd += ["--ui-script", os.path.join(ROOT, "tests", s["ui"][0]), "--ui-shots", ui_dir]
    env = dict(os.environ)
    launcher_log = os.path.join(out, "launcher.log")
    launcher = None
    if s["launcher"]:
        if os.name == "nt":
            print("SKIP: the fake launcher needs a Unix socket")
            return SKIP
        sock = os.path.join(out, "rl.sock")
        launcher = fake_launcher(sock, launcher_log)
        env["RL_SESSION"] = sock
    env.setdefault("SDL_VIDEODRIVER", "offscreen")
    env["SDL_AUDIO_DRIVER"] = "dummy"  # (silent: agent and test runs never play sound)
    env["FFCC_NO_CRASH_DIALOG"] = "1"
    env["EOS_UI_CHECK"] = "1"  # (native_ui_check: the native menus' selection against the game's, a FAIL line fails the test)
    env["EOS_UI_VANISH_TRACE"] = "1"  # (a window taken from the game and not drawn by the port: a "VANISH" line fails the test)
    for kv in s["env"]:
        k, _, v = kv.partition("=")
        env[k] = v
    if dump:
        env["EOS_RESTORE_AUTORESUME"] = "1"
        env["EOS_POST_SCRIPT"] = os.path.join(out, "script.txt")
    if s["pairs"]:  # (the original pass starts from the same save and settings: copied before the main run changes them)
        orig = os.path.join(out, "original")
        shutil.copytree(os.path.join(out, "data"), os.path.join(orig, "data"))
        for f in ("game.sav", "game.wfc"):
            if os.path.exists(os.path.join(out, f)):
                shutil.copy(os.path.join(out, f), os.path.join(orig, f))
    if s["replay"]:  # (the replay starts from the same save and settings: copied before the first run changes them)
        rep = os.path.join(out, "replay")
        shutil.copytree(os.path.join(out, "data"), os.path.join(rep, "data"))
        for f in ("game.sav", "game.wfc"):
            if os.path.exists(os.path.join(out, f)):
                shutil.copy(os.path.join(out, f), os.path.join(rep, f))
        recording = os.path.join(out, "recording.txt")
        cmd += ["--record-input", recording]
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
    if launcher:
        time.sleep(0.3)  # (the server thread writes what was still in flight)
        launcher.close()
    fails = []
    pair_pictures = []
    if s["pairs"]:
        osteps = script_steps(s["scripts"]) + s["steps"] + [(f, "shot " + os.path.join(orig, label + ".png")) for f, label, _ in s["pairs"]]
        osteps.sort(key=lambda x: x[0])
        with open(os.path.join(orig, "script.txt"), "w") as f:
            f.write("".join(f"{fr} {c}\n" for fr, c in osteps))
        ocmd = [orig if c == out else c for c in cmd]
        ocmd = [c.replace(out + os.sep, orig + os.sep) if c.startswith(out + os.sep) else c for c in ocmd]
        ocmd += ["--set-at-frame", "1", "debug.show_original=true"]
        oenv = dict(env)
        if dump:
            oenv["EOS_POST_SCRIPT"] = os.path.join(orig, "script.txt")
        print("original pass:", " ".join(shlex.quote(c) for c in ocmd), flush=True)
        with open(os.path.join(orig, "run.log"), "w") as log:
            orc = subprocess.run(ocmd, stdout=log, stderr=subprocess.STDOUT, env=oenv, cwd=ROOT).returncode
        if orc != 0:
            fails.append(f"original pass: exit code {orc}")
        pair_pictures = [(f, label, pct, os.path.join(orig, label + ".png")) for f, label, pct in s["pairs"]]
        shown = [(os.path.join(out, label + ".png"), got) for _, label, _, got in pair_pictures]
        if all(os.path.exists(a_) and os.path.exists(b_) and filecmp.cmp(a_, b_, shallow=False) for a_, b_ in shown):
            fails.append("the original pass drew the same pictures as the native one (debug.show_original did not apply)")
    text = open(log_path, encoding="utf-8", errors="replace").read()
    lines = text.splitlines()
    if s["launcher"]:
        sent = open(launcher_log, encoding="utf-8").read().splitlines() if os.path.exists(launcher_log) else []
        for rx in s["expect_launcher"]:
            if not any(re.search(rx, l) for l in sent):
                fails.append(f"the launcher got no line matching: {rx}")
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
    if s["replay"]:
        label = s["replay"]
        frame = next(f for f, l, _ in s["shots"] if l == label)
        again_picture = os.path.join(rep, label + ".png")
        with open(recording, encoding="utf-8") as f:
            recorded = f.read()
        script2 = os.path.join(rep, "script.txt")
        with open(script2, "w") as f:
            f.write(recorded + f"{frame} shot {again_picture}\n")
        rcmd = [rep if c == out else c for c in cmd[:cmd.index("--record-input")]]
        rcmd = [c.replace(out + os.sep, rep + os.sep) if c.startswith(out + os.sep) else c for c in rcmd]
        rcmd[rcmd.index("--input-script") + 1] = script2
        print("replay:", " ".join(shlex.quote(c) for c in rcmd), flush=True)
        log2 = os.path.join(rep, "run.log")
        with open(log2, "w") as log:
            rrc = subprocess.run(rcmd, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=ROOT).returncode
        if rrc != 0:
            fails.append(f"replay: exit code {rrc}")
        lines2 = open(log2, encoding="utf-8", errors="replace").read().splitlines()
        for rx in s["expect_again"]:
            if not any(re.search(rx, l) for l in lines2):
                fails.append(f"replay: no log line matches: {rx}")
        for rx in s["forbid_again"]:
            hit = next((l for l in lines2 if re.search(rx, l)), None)
            if hit:
                fails.append(f"replay: forbidden log line: {hit}")
        first = os.path.join(out, label + ".png")
        if not (os.path.exists(first) and os.path.exists(again_picture)):
            fails.append(f"replay: no picture {label}")
        elif subprocess.run([a.image_diff, first, again_picture, "9216", "255"], stdout=subprocess.DEVNULL).returncode != 0:
            fails.append(f"replay: its picture {label} differs ({again_picture})")
    if s["again"]:
        script2 = os.path.join(out, "script2.txt")
        with open(script2, "w") as f:
            second = [(fr, c) for fr, c in steps if fr < s["again_upto"] and not c.startswith("shot ")] + s["then"]
            second += [(fr, f"shot {os.path.join(out, label + '.png')}") for fr, label, _ in s["then_shots"]]
            f.write("".join(f"{fr} {c}\n" for fr, c in sorted(second, key=lambda x: x[0])))
        cmd2 = [a.skypc, a.rom, "--data-dir", os.path.join(out, "data"), "--save-file", save, "--input-script", script2,
                "--unpaced", "--window-size", s["window"], "--exit-after-frames", str(s["again"])] + s["then_args"]
        log2 = os.path.join(out, "run2.log")
        print("again:", " ".join(shlex.quote(c) for c in cmd2), flush=True)
        with open(log2, "w") as log:
            rc2 = subprocess.run(cmd2, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=ROOT).returncode
        if rc2 != 0:
            fails.append(f"second run: exit code {rc2}")
        lines2 = open(log2, encoding="utf-8", errors="replace").read().splitlines()
        for rx in s["expect_again"]:
            if not any(re.search(rx, l) for l in lines2):
                fails.append(f"second run: no log line matches: {rx}")
        for rx in s["forbid_again"]:
            hit = next((l for l in lines2 if re.search(rx, l)), None)
            if hit:
                fails.append(f"second run: forbidden log line: {hit}")
    if s["server"]:
        asked = open(server_log, encoding="utf-8").read().splitlines()
        for rx in s["expect_server"]:
            if not any(re.search(rx, l) for l in asked):
                fails.append(f"the server got no request matching: {rx}")
        for rx in s["forbid_server"]:
            hit = next((l for l in asked if re.search(rx, l)), None)
            if hit:
                fails.append(f"forbidden request: {hit}")
        for n, rx in s["server_counts"]:
            got_n = sum(bool(re.search(rx, l)) for l in asked)
            if got_n != n:
                fails.append(f"{got_n} requests match {rx}, expected {n}")
    for path, rx in s["files"]:
        full = os.path.join(out, path)
        got_lines = open(full, encoding="utf-8", errors="replace").read().splitlines() if os.path.exists(full) else None
        if got_lines is None:
            fails.append(f"no file {path}")
        elif not any(re.search(rx, l) for l in got_lines):
            fails.append(f"no line of {path} matches: {rx}")
    for path in s["absent"]:
        if os.path.exists(os.path.join(out, path)):
            fails.append(f"{path} is still there")
    goldens = os.path.join(ROOT, "scenarios", "goldens", name)
    pictures = [(frame, label, pct, os.path.join(out, label + ".png")) for frame, label, pct in s["shots"] + s["then_shots"]] + pair_pictures
    if s["ui"]:
        names = sorted(f[:-4] for f in os.listdir(ui_dir) if f.endswith(".png"))
        pictures += [("ui", "ui_" + n, s["ui"][1], os.path.join(ui_dir, n + ".png")) for n in names]
    for frame, label, pct, got in pictures:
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
