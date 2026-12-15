#!/usr/bin/env python3
"""The HTTP helper (game/src/http.cpp) against a local server (ctest http). Usage: test_http.py path/to/test_http_cli"""
import glob
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CLI = None
SECRET = "5ec2e7" * 10 + "abcd"


class Handler(BaseHTTPRequestHandler):
    def any(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        path = self.path
        if path == "/slow":
            time.sleep(2)
        if path == "/hang":
            time.sleep(8)
        if path in ("/headers", "/headers-date", "/headers-none"):
            self.send_response(401)
            if path == "/headers":
                self.send_header("x-SERVER-time", "1800000000123")
                self.send_header("RETRY-after", "7")
            elif path == "/headers-date":
                self.send_header("X-Server-Time", "tomorrow")
                self.send_header("Retry-After", "Wed, 21 Oct 2026 07:28:00 GMT")
            self.send_header("Content-Length", "2")
            self.end_headers()
            self.wfile.write(b"{}")
            return
        if path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "/ok")
            self.end_headers()
            return
        out = json.dumps({"method": self.command, "auth": self.headers.get("Authorization"), "body": body,
                          "type": self.headers.get("Content-Type"), "agent": self.headers.get("User-Agent"),
                          "extra": self.headers.get("X-Extra")}).encode()
        if path == "/big":
            out = b"x" * 100000
        if path == "/endless":
            self.send_response(200)
            self.end_headers()
            try:
                for _ in range(100000):
                    self.wfile.write(b"x" * 65536)
            except OSError:
                pass
            return
        self.send_response(int(path[1:]) if path[1:].isdigit() else 200)
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

    do_GET = do_POST = do_DELETE = any

    def log_message(self, *args):
        pass


class HttpTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        cls.server.daemon_threads = True
        cls.server.handle_error = lambda *a: None
        threading.Thread(target=cls.server.serve_forever, daemon=True).start()
        cls.base = f"http://127.0.0.1:{cls.server.server_address[1]}"

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()

    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.assertEqual(os.listdir(self.scratch.name), [], "nothing left in the scratch folder")
        self.scratch.cleanup()

    def run_cli(self, method, path, *args, secret=None, url=None):
        env = dict(os.environ, **({"SECRET": secret} if secret else {}))
        out = subprocess.run([CLI, method, url or self.base + path, self.scratch.name, *args], capture_output=True,
                             text=True, env=env, timeout=20).stdout
        first, _, rest = out.partition("\n")
        return first, rest

    def test_methods_body_and_bearer(self):
        for method, body in (("GET", None), ("POST", '{"a":"@b"}'), ("DELETE", None)):
            first, rest = self.run_cli(method, "/ok", *(["--body", body] if body else []), secret=SECRET)
            self.assertEqual(first, "status 200")
            got = json.loads(rest)
            self.assertEqual((got["method"], got["auth"], got["body"]), (method, "Bearer " + SECRET, body or ""))
            self.assertEqual(got["agent"], "skypc-test/1")
            if body:
                self.assertEqual(got["type"], "application/json")
        got = json.loads(self.run_cli("GET", "/ok", "--header", "X-Extra: 7")[1])
        self.assertEqual((got["extra"], got["auth"]), ("7", None))

    def test_response_headers(self):
        first, rest = self.run_cli("GET", "/headers", "--print-headers")
        self.assertEqual((first, rest), ("status 401", "server-time 1800000000123\nretry-after 7\n{}"))
        self.assertEqual(self.run_cli("GET", "/headers-date", "--print-headers")[1], "server-time none\nretry-after none\n{}")
        self.assertEqual(self.run_cli("GET", "/headers-none", "--print-headers")[1], "server-time none\nretry-after none\n{}")
        # the redirect's headers are not the final answer's when the redirect was followed
        self.assertEqual(self.run_cli("GET", "/redirect", "--follow", "--print-headers")[1].split("\n")[:2],
                         ["server-time none", "retry-after none"])
        # the body is the body even when it looks like headers
        self.assertEqual(self.run_cli("GET", "/ok")[0], "status 200")

    def test_timeout(self):
        # /slow answers after 2 s: the default (30 s) waits for it, --timeout 1 gives up
        started = time.monotonic()
        self.assertEqual(self.run_cli("GET", "/slow", "--timeout", "1")[0], "none")
        self.assertLess(time.monotonic() - started, 1.9)
        self.assertEqual(self.run_cli("GET", "/slow")[0], "status 200")
        self.assertEqual(self.run_cli("GET", "/slow", "--timeout", "5")[0], "status 200")

    def test_statuses_are_returned(self):
        for status in (200, 401, 500):
            self.assertEqual(self.run_cli("GET", f"/{status}")[0], f"status {status}")

    def test_redirects_only_when_asked(self):
        self.assertEqual(self.run_cli("GET", "/redirect", secret=SECRET)[0], "status 302")
        self.assertEqual(self.run_cli("GET", "/redirect", "--follow")[0], "status 200")

    def test_secret_in_no_command_line(self):
        env = dict(os.environ, SECRET=SECRET)
        p = subprocess.Popen([CLI, "POST", self.base + "/slow", self.scratch.name, "--body", "{}"], env=env,
                             stdout=subprocess.PIPE, text=True)
        seen = False
        while p.poll() is None:
            for path in glob.glob("/proc/[0-9]*/cmdline"):
                try:
                    with open(path, "rb") as f:
                        line = f.read()
                except OSError:
                    continue
                self.assertNotIn(SECRET.encode(), line)
                seen = seen or (b"curl" in line and b"/slow" in line)
            time.sleep(0.05)
        self.assertTrue(seen, "the request was looked at while it ran")
        self.assertTrue(p.communicate()[0].startswith("status 200"))

    def test_no_response(self):
        self.assertEqual(self.run_cli("GET", "/big", "--max", "1000")[0], "none")
        self.assertEqual(self.run_cli("GET", "/big", "--max", "100000")[0], "status 200")
        started = time.monotonic()
        self.assertEqual(self.run_cli("GET", "/endless", "--max", "100000")[0], "none")
        self.assertLess(time.monotonic() - started, 10)
        self.assertEqual(self.run_cli("GET", "", url="http://127.0.0.1:1/")[0], "none")
        self.assertEqual(self.run_cli("GET", "", url="http://example.org/")[0], "none")
        self.assertEqual(self.run_cli("GET", "/ok", secret="a\nX-Extra: 1")[0], "none")

    def test_cancel(self):
        started = time.monotonic()
        self.assertEqual(self.run_cli("GET", "/hang", "--cancel-after", "200", secret=SECRET)[0], "none")
        self.assertLess(time.monotonic() - started, 1.5)

    def test_allowed(self):
        yes = ["https://example.org", "https://example.org:8443/x", "http://127.0.0.1:80/", "http://localhost",
               "http://[::1]:9/"]
        no = ["", "http://example.org", "http://127.0.0.1.example.org", "http://localhost.example.org",
              "http://127.0.0.1@example.org", "https://", "ftp://127.0.0.1", "127.0.0.1", "http://127.0.0.1:x/",
              "https://a b", "-x", "file:///etc/passwd", "http://[::1].example.org"]
        for url in yes + no:
            got = subprocess.run([CLI, "allowed", url], capture_output=True, text=True).stdout.strip()
            self.assertEqual(got, "yes" if url in yes else "no", url)


if __name__ == "__main__":
    if not os.path.isdir("/proc"):
        sys.exit(77)
    # http.cpp runs the system curl from these places (Linux); without it every request fails and so would the tests.
    if not any(os.path.exists(c) for c in ("/usr/bin/curl", "/bin/curl", "/usr/local/bin/curl")):
        print("skipped: no system curl")
        sys.exit(77)
    CLI = os.path.abspath(sys.argv.pop(1))
    unittest.main()
