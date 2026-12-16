"""A real skypc-server (server-rs/) on loopback for the two-game tests (netplay_test.py --online, seamless_test.py
--online): a private folder with its config, database and log, two free ports, and nothing left running afterwards.

The games reach it through the `net.*` lines of their settings.ini (settings()) and register, list and join by
themselves (EOS_ONLINE_TEST=host|join, main.cpp). Linux only; the binary is server-rs/target/release/skypc-server
(./dev server build --release) or $SKYPC_SERVER_BIN.
"""
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
AUDIENCE = "game.test"


def binary():
    """The server binary, or None where it cannot be run (the tests then skip)."""
    path = os.environ.get("SKYPC_SERVER_BIN") or os.path.join(ROOT, "server-rs", "target", "release", "skypc-server")
    return path if sys.platform.startswith("linux") and os.access(path, os.X_OK) else None


def _free_port(kind):
    with socket.socket(socket.AF_INET, kind) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def _die_with_parent():
    import ctypes
    ctypes.CDLL(None).prctl(1, signal.SIGTERM)  # PR_SET_PDEATHSIG: the server never outlives the test


class Server:
    def __init__(self, path):
        self.path = path
        self.proc = None
        self.dir = None

    def __enter__(self):
        self.dir = tempfile.mkdtemp(prefix="skypc-server-")
        self.http = _free_port(socket.SOCK_STREAM)
        self.relay = _free_port(socket.SOCK_DGRAM)
        # As server-rs/deploy/config.toml, except: one client address for everybody, a cheap proof of work, no waiting
        # for a new key, any build, a 2 s warm-up. The relay budgets stay the real ones: a game must fit in them.
        config = f"""store_path = "{self.dir}/skypc.db"
resume_secret_path = "{self.dir}/resume.key"
audience = "{AUDIENCE}"
http_bind = "127.0.0.1:{self.http}"
relay_bind = "127.0.0.1:{self.relay}"
relay_enabled = true
allow_shared_client_address = true
min_build = 0
new_key_wait_s = 0
pow_base_difficulty = 4
pow_max_difficulty = 8
clock_skew_s = 2
drain_s = 4
"""
        with open(os.path.join(self.dir, "config.toml"), "w") as f:
            f.write(config)
        log = os.path.join(self.dir, "server.log")
        try:
            self.proc = subprocess.Popen([self.path, "--config", os.path.join(self.dir, "config.toml")],
                                         stdout=open(log, "w"), stderr=subprocess.STDOUT, preexec_fn=_die_with_parent)
            until = time.monotonic() + 20
            while "API on http://" not in open(log, errors="replace").read():
                if self.proc.poll() is not None or time.monotonic() > until:
                    raise RuntimeError("the server did not start:\n" + open(log, errors="replace").read()[-2000:])
                time.sleep(0.05)
        except BaseException:
            self.__exit__()
            raise
        return self

    def settings(self):
        return (f"net.enabled=true\nnet.server=http://127.0.0.1:{self.http}\nnet.audience={AUDIENCE}\n"
                f"net.relay=127.0.0.1:{self.relay}\n")

    def __exit__(self, *exc):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=8)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        if self.dir:
            shutil.rmtree(self.dir, ignore_errors=True)
        return False
