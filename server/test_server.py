#!/usr/bin/env python3
"""Tests of skypc_online.py against the real service on a local port (ctest online_server)."""
import hashlib
import http.client
import json
import os
import socket
import sqlite3
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SERVICE = os.path.join(HERE, "skypc_online.py")
SECRET, OTHER = "a1" * 32, "b2" * 32


def hx(n):
    return "%032x" % n


def event(n, **over):
    e = {"id": hx(n), "type": "floor_pickup", "detail": "", "dungeon": 1, "floor": 2, "run": hx(999), "time": 1800000000}
    e.update(over)
    return e


def item(n, ev, **over):
    i = {"id": hx(n), "kind": 70, "event": hx(ev), "state": "held"}
    i.update(over)
    return i


class ServiceTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.db = os.path.join(self.dir.name, "online.sqlite")
        self.log = open(os.path.join(self.dir.name, "server.log"), "w+", encoding="utf-8")
        self.start(self.db)

    def tearDown(self):
        self.stop()
        self.log.close()
        self.dir.cleanup()

    def start(self, db, *extra):
        self.proc = subprocess.Popen([sys.executable, SERVICE, "serve", "--db", db, "--port", "0", *extra],
                                     stdout=subprocess.PIPE, stderr=self.log, text=True)
        line = self.proc.stdout.readline()
        self.assertTrue(line.startswith("listening on "), line)
        self.port = int(line.split()[-1])

    def stop(self):
        self.proc.kill()
        self.proc.wait()
        self.proc.stdout.close()

    def call(self, method, path, body=None, secret=None, raw=None, headers=None):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=15)
        h = dict(headers or {})
        if secret:
            h["Authorization"] = "Bearer " + secret
        data = raw if raw is not None else (None if body is None else json.dumps(body).encode())
        c.request(method, path, data, h)
        r = c.getresponse()
        out = json.loads(r.read())
        c.close()
        return r.status, out

    def join(self, secret=SECRET, name="Poképals"):
        status, out = self.call("POST", "/v1/join", {"secret": secret, "name": name})
        self.assertEqual(status, 200, out)
        return out["account"]

    def send(self, events, items, secret=SECRET):
        return self.call("POST", "/v1/records", {"events": events, "items": items}, secret)

    def rows(self, sql, db=None):
        c = sqlite3.connect(db or self.db)
        out = c.execute(sql).fetchall()
        c.close()
        return out

    def test_health(self):
        self.assertEqual(self.call("GET", "/v1/health"), (200, {"ok": True, "api": 1}))
        self.assertEqual(self.call("GET", "/nothing")[0], 404)

    def test_join_is_stable_per_secret(self):
        a = self.join()
        self.assertRegex(a, "^[0-9a-f]{32}$")
        self.assertEqual(self.join(), a)
        self.assertNotEqual(self.join(OTHER), a)

    def test_records_need_account(self):
        self.assertEqual(self.send([], [])[0], 401)
        self.assertEqual(self.call("POST", "/v1/records", {"events": [], "items": []})[0], 401)

    def test_records_stored(self):
        self.join()
        self.assertEqual(self.send([event(1)], [item(10, 1), item(11, 1)]), (200, {"refused": []}))
        self.assertEqual(self.rows("SELECT id, kind, state FROM items ORDER BY id"),
                         [(hx(10), 70, "held"), (hx(11), 70, "held")])
        # (sent again, and an item of an event the server already has)
        self.assertEqual(self.send([event(1)], [item(10, 1)]), (200, {"refused": []}))
        self.assertEqual(self.send([], [item(12, 1)]), (200, {"refused": []}))
        self.assertEqual(self.rows("SELECT COUNT(*) FROM history"), [(3,)])

    def test_state_change_appends_history(self):
        self.join()
        self.send([event(1)], [item(10, 1)])
        first = self.rows("SELECT * FROM history")
        for state in ("used", "held"):
            self.assertEqual(self.send([], [item(10, 1, state=state)]), (200, {"refused": []}))
        history = self.rows("SELECT * FROM history ORDER BY seq")
        self.assertEqual([r[2] for r in history], ["held", "used", "held"])
        self.assertEqual(history[:1], first)

    def test_other_account_cannot_take_an_id(self):
        self.join()
        self.join(OTHER)
        self.send([event(1)], [item(10, 1)])
        status, out = self.send([event(2)], [item(10, 2, state="used")], OTHER)
        self.assertEqual((status, out), (200, {"refused": [{"id": hx(10), "why": "taken"}]}))
        status, out = self.send([event(1)], [item(20, 1)], OTHER)
        self.assertEqual(out["refused"], [{"id": hx(1), "why": "taken"}, {"id": hx(20), "why": "unknown_event"}])
        self.assertEqual(self.rows("SELECT id, event, state FROM items"), [(hx(10), hx(1), "held")])

    def test_kind_cannot_change(self):
        self.join()
        self.send([event(1), event(2)], [item(10, 1)])
        for changed in (item(10, 1, kind=71), item(10, 2)):
            self.assertEqual(self.send([], [changed])[1]["refused"], [{"id": hx(10), "why": "changed"}])
        self.assertEqual(self.send([event(1, floor=9)], [])[1]["refused"], [{"id": hx(1), "why": "changed"}])
        self.assertEqual(self.rows("SELECT kind, event FROM items"), [(70, hx(1))])

    def test_item_without_event(self):
        self.join()
        self.assertEqual(self.send([], [item(10, 1)])[1]["refused"], [{"id": hx(10), "why": "unknown_event"}])
        self.assertEqual(self.rows("SELECT COUNT(*) FROM items"), [(0,)])

    def test_hostile_input(self):
        self.join()
        bad = [event(1, id="zz"), event(2, type="Bad Type"), event(3, detail="x" * 121), event(4, run="12"),
               event(5, floor=256), event(6, time=-1), event(7, dungeon=True), event(8, detail="\ud800"),
               event(9, time=10 ** 30)]
        status, out = self.send(bad, [item(20, 30, kind=0), item(21, 30, kind=1400), item(22, 30, state="gone"),
                                      item(23, 30, kind="70"), 7, {"id": hx(24)}])
        self.assertEqual(status, 200, out)
        self.assertEqual([r["why"] for r in out["refused"]], ["bad"] * 15)
        self.assertEqual(self.rows("SELECT COUNT(*) FROM events"), [(0,)])
        self.assertEqual(self.send([], [item(n, 1) for n in range(2001)])[0], 413)
        for raw in (b"not json", b"[]", b'{"events":1,"items":[]}', b"[" * 100000, b"\xff\xfe", b""):
            self.assertEqual(self.call("POST", "/v1/records", raw=raw, secret=SECRET)[0], 400, raw[:20])
        # (joins are rate limited, bad ones too: only four here after the one above)
        for body in ({"secret": "short", "name": "a"}, {"secret": OTHER, "name": ""}, {"secret": OTHER, "name": "x" * 21},
                     {"secret": OTHER, "name": "a\nb"}):
            self.assertEqual(self.call("POST", "/v1/join", body)[0], 400, body)
        # a body over the limit is turned away before it is read
        s = socket.create_connection(("127.0.0.1", self.port), timeout=15)
        s.sendall(b"POST /v1/records HTTP/1.1\r\nHost: x\r\nContent-Length: 2097152\r\n\r\n")
        self.assertIn(b" 413 ", s.recv(200))
        s.close()
        self.assertEqual(self.call("GET", "/v1/health")[0], 200)

    def test_join_rate_limit(self):
        for _ in range(5):
            self.join()
        self.assertEqual(self.call("POST", "/v1/join", {"secret": SECRET, "name": "a"}), (429, {"error": "slow_down"}))

    def test_request_rate_limit_by_forwarded_address(self):
        self.stop()
        self.start(self.db, "--trust-forwarded")
        one = {"X-Forwarded-For": "203.0.113.9, 198.51.100.1"}
        codes = [self.call("GET", "/v1/health", headers=one)[0] for _ in range(61)]
        self.assertEqual(codes, [200] * 60 + [429])
        self.assertEqual(self.call("GET", "/v1/health", headers={"X-Forwarded-For": "198.51.100.2"})[0], 200)

    def test_account_is_full(self):
        self.stop()
        self.start(self.db, "--max-items", "2")
        self.join()
        self.assertEqual(self.send([event(1)], [item(10, 1), item(11, 1)])[0], 200)
        self.assertEqual(self.send([], [item(12, 1)]), (413, {"error": "full"}))
        self.assertEqual(self.send([], [item(10, 1, state="used")])[0], 200)

    def test_history_is_capped_per_account(self):
        self.stop()
        self.start(self.db, "--max-history", "5")
        self.join()
        self.assertEqual(self.send([event(1)], [item(2, 1), item(3, 1)])[0], 200)           # 2 rows
        self.assertEqual(self.send([], [item(2, 1, state="used")])[0], 200)                 # 3
        flips = [item(3, 1, state="used"), item(3, 1), item(3, 1, state="used")]            # would be 6
        self.assertEqual(self.send([], flips), (413, {"error": "full"}))
        self.assertEqual(self.rows("SELECT COUNT(*) FROM history"), [(3,)])
        self.assertEqual(self.rows("SELECT state FROM items WHERE id = '%s'" % hx(3)), [("held",)])
        self.assertEqual(self.send([], flips[:2])[0], 200)                                  # exactly 5
        self.join(OTHER)
        self.assertEqual(self.send([event(11)], [item(12, 11)], OTHER)[0], 200)

    def test_daily_record_budget_per_address(self):
        self.stop()
        self.start(self.db, "--daily-records", "10", "--trust-forwarded")
        self.join()
        def send(address, first):
            return self.call("POST", "/v1/records", {"events": [event(first + n) for n in range(6)], "items": []},
                             SECRET, headers={"X-Forwarded-For": address})
        self.assertEqual(send("192.0.2.1", 100)[0], 200)
        self.assertEqual(send("192.0.2.1", 200), (429, {"error": "slow_down"}))
        self.assertEqual(self.rows("SELECT COUNT(*) FROM events"), [(6,)])
        self.assertEqual(send("192.0.2.2", 300)[0], 200)

    def test_full_database_refuses_writes_but_not_deletion(self):
        self.stop()
        self.start(self.db, "--max-db-mb", "1")
        self.join()
        answers = []
        for batch in range(8):
            events = [event(1000 + batch * 1000 + n, detail="x" * 120) for n in range(1000)]
            answers.append(self.send(events, []))
        self.assertEqual(answers[0][0], 200)
        self.assertEqual(answers[-1], (503, {"error": "server_full"}))
        stored = sum(1 for a in answers if a[0] == 200)
        self.assertEqual(self.rows("SELECT COUNT(*) FROM events"), [(stored * 1000,)])
        self.assertEqual(self.call("DELETE", "/v1/account", secret=SECRET), (200, {"deleted": True}))
        self.join(OTHER)  # (the freed room is usable again)
        self.assertEqual(self.send([event(50000 + n, detail="x" * 120) for n in range(1000)], [], OTHER)[0], 200)

    def test_ipv6_addresses_count_by_their_64(self):
        self.stop()
        self.start(self.db, "--trust-forwarded")
        def join(address):
            return self.call("POST", "/v1/join", {"secret": SECRET, "name": "A"},
                             headers={"X-Forwarded-For": address})[0]
        self.assertEqual([join("2001:db8:1:2::%d" % n) for n in range(1, 6)], [200] * 5)
        self.assertEqual(join("2001:db8:1:2:ffff::9"), 429)
        self.assertEqual(join("2001:db8:1:3::1"), 200)

    def test_limiter_memory_is_bounded(self):
        sys.path.insert(0, HERE)
        import skypc_online
        limiter = skypc_online.Limiter(1, 3600)
        for n in range(25000):
            self.assertTrue(limiter.allow(str(n)))
        self.assertLessEqual(len(limiter.calls), skypc_online.MAX_ADDRESSES)
        self.assertFalse(limiter.allow("24999"))

    def test_delete_removes_everything(self):
        self.join()
        self.join(OTHER)
        self.send([event(1)], [item(10, 1)])
        self.send([event(2)], [item(20, 2)], OTHER)
        self.assertEqual(self.call("DELETE", "/v1/account"), (401, {"error": "unknown_account"}))
        self.assertEqual(self.call("DELETE", "/v1/account", secret=SECRET), (200, {"deleted": True}))
        self.assertEqual(self.send([], [])[0], 401)
        for table, left in (("accounts", 1), ("events", 1), ("items", 1), ("history", 1)):
            self.assertEqual(self.rows("SELECT COUNT(*) FROM " + table), [(left,)], table)

    def test_secret_not_stored(self):
        self.join()
        self.send([event(1)], [item(10, 1)])
        self.assertEqual(self.rows("SELECT secret_hash FROM accounts"),
                         [(hashlib.sha256(SECRET.encode()).hexdigest(),)])
        self.stop()
        for name in os.listdir(self.dir.name):
            with open(os.path.join(self.dir.name, name), "rb") as f:
                self.assertNotIn(SECRET.encode(), f.read(), name)
        self.start(self.db)

    def test_backup_restores(self):
        self.join()
        self.send([event(1)], [item(10, 1)])
        copy = os.path.join(self.dir.name, "copy.sqlite")
        subprocess.run([sys.executable, SERVICE, "backup", self.db, copy], check=True)
        self.stop()
        self.start(copy)
        self.assertEqual(self.send([], [item(10, 1, state="sold")]), (200, {"refused": []}))
        self.assertEqual(self.rows("SELECT state FROM items", copy), [("sold",)])
        missing = subprocess.run([sys.executable, SERVICE, "backup", copy + ".none", copy + ".2"], capture_output=True)
        self.assertNotEqual(missing.returncode, 0)
        self.assertFalse(os.path.exists(copy + ".2"))


if __name__ == "__main__":
    unittest.main()
