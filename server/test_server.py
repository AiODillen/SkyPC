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


class Service(unittest.TestCase):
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


class ServiceTest(Service):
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


SKILLS = "0" * 18
THIRD, FOURTH, FIFTH, SIXTH = "c3" * 32, "d4" * 32, "e5" * 32, "f6" * 32


def member(**over):
    m = dict(species=25, level=30, hp=150, atk=40, spa=41, df=42, spd=43, iq=500, skills=SKILLS, item=0, nick="41",
             moves="53-7-90-100_127-0-80-95")
    m.update(over)
    return ".".join(str(m[k]) for k in ("species", "level", "hp", "atk", "spa", "df", "spd", "iq", "skills", "item", "nick", "moves"))


def team(*members, name="4142"):
    return "/".join(["1", name, *(members or [member()])])


def plain(points):
    """A one-member team whose score is exactly `points` (points >= 15, a multiple of nothing in particular)."""
    level = max(1, min(100, (points - 5) // 10))
    hp = points - level * 10
    assert 1 <= hp <= 999, points
    return team(member(level=level, hp=hp, atk=0, spa=0, df=0, spd=0, iq=1, moves="1-0-0-0"))


class InvasionTest(Service):
    def share(self, t, secret=SECRET):
        return self.call("PUT", "/v1/team", {"team": t}, secret)

    def ask(self, t, secret=SECRET):
        status, out = self.call("POST", "/v1/candidates", {"team": t}, secret)
        self.assertEqual(status, 200, out)
        return out["chance"], [line.split(" ") for line in out["candidates"].splitlines()]

    def result(self, token, result="won", secret=SECRET):
        return self.call("POST", "/v1/results", {"token": token, "result": result}, secret)

    def news(self, secret):
        status, out = self.call("POST", "/v1/news", {}, secret)
        self.assertEqual(status, 200, out)
        return out["news"]

    def pair(self):
        """OTHER shares a team of 300; SECRET (name Asker) has an encounter with it: its token."""
        self.join(name="Asker")
        self.join(OTHER, name="Owner")
        self.assertEqual(self.share(plain(300), OTHER)[0], 200)
        return self.ask(plain(300))[1][0][0]  # (each line: token, reward, team)

    def test_team_stored_with_score(self):
        self.join()
        # 30*10 + 150 + 40+41+42+43 + 500//20 + ((90*100//100 + 7) + (80*95//100 + 0))//4
        self.assertEqual(self.share(team()), (200, {"score": 300 + 150 + 166 + 25 + (97 + 76) // 4}))
        # (accuracy above 100 counts as 100; two members add up)
        two = team(member(moves="1-0-100-125"), member(moves="1-0-100-100"))
        self.assertEqual(self.share(two), (200, {"score": 2 * (300 + 150 + 166 + 25 + 25)}))
        self.assertEqual(self.rows("SELECT team, score FROM teams"), [(two, 1332)])
        self.assertEqual(self.call("PUT", "/v1/team", {"team": two})[0], 401)

    def test_team_checked(self):
        self.stop()
        self.start(self.db, "--trust-forwarded")
        self.join()
        good = [team(member(species=1)), team(member(species=1152)), team(member(species=383)), team(member(level=100, hp=999)),
                team(member(item=1399, nick="", moves="558-99-999-125")), team(*[member(species=n) for n in (1, 2, 3, 4)])]
        bad = [team(member(**over)) for over in (
            {"species": 0}, {"species": 600}, {"species": 555}, {"species": 1155}, {"species": 9999}, {"species": 553},
            {"species": 1137}, {"species": 65561}, {"level": 0}, {"level": 101}, {"level": 286}, {"hp": 0}, {"hp": 1000},
            {"atk": 256}, {"iq": 0}, {"iq": 1000}, {"item": 1400}, {"level": "+30"}, {"level": "-30"}, {"level": " 30"},
            {"level": "\u0663\u0660"}, {"skills": "0" * 16}, {"skills": "0" * 17 + "g"}, {"nick": "41" * 11}, {"nick": "5b"},
            {"nick": "0a"}, {"nick": "80"}, {"nick": "4"}, {"nick": "4A"}, {"moves": "0-0-0-0"}, {"moves": "559-0-0-0"},
            {"moves": "1-100-0-0"}, {"moves": "1-0-1000-0"}, {"moves": "1-0-0-126"}, {"moves": "1-0-0-0_1-0-0-0"},
            {"moves": "_".join("%d-0-0-0" % n for n in range(1, 6))}, {"moves": ""}, {"moves": "1-0-0"})]
        bad += [team(name=""), team(name="5b"), team(name="41" * 11), "1/41", "1/41/", team() + "/", team() + "\n",
                "2" + team()[1:], "1/41/" + member() + ".0", team(*[member()] * 5), team() + "0" * 2048, "", 7, None, [team()]]
        for n, (t, want) in enumerate([(t, 200) for t in good] + [(t, 400) for t in bad]):
            got = self.call("PUT", "/v1/team", {"team": t}, SECRET, headers={"X-Forwarded-For": "192.0.2.%d" % n})[0]
            self.assertEqual(got, want, t)
        self.assertEqual(self.rows("SELECT team FROM teams"), [(good[-1],)])
        self.assertEqual(self.call("POST", "/v1/candidates", {"team": "1/41"}, SECRET)[0], 400)

    def test_candidates_by_score(self):
        self.stop()
        self.start(self.db, "--trust-forwarded", "--invasion-chance", "40")
        accounts = {SECRET: 1000, OTHER: 800, THIRD: 1200, FOURTH: 799, FIFTH: 1201}
        for n, (secret, points) in enumerate(accounts.items()):
            where = {"X-Forwarded-For": "192.0.2.%d" % n}
            self.assertEqual(self.call("POST", "/v1/join", {"secret": secret, "name": "A"}, headers=where)[0], 200)
            self.assertEqual(self.call("PUT", "/v1/team", {"team": plain(points)}, secret, headers=where),
                             (200, {"score": points}))
        chance, found = self.ask(plain(1000))
        self.assertEqual(chance, 40)
        self.assertEqual(sorted(t for _, _, t in found), sorted([plain(800), plain(1200)]))
        for token, reward, _ in found:
            self.assertRegex(token, "^[0-9a-f]{32}$")
            self.assertIn(int(reward), (73, 99, 88, 77, 89))
        self.call("POST", "/v1/join", {"secret": SIXTH, "name": "A"}, headers={"X-Forwarded-For": "192.0.2.9"})
        for secret, points in ((FOURTH, 1000), (FIFTH, 1001), (SIXTH, 999)):
            self.call("PUT", "/v1/team", {"team": plain(points)}, secret, headers={"X-Forwarded-For": "192.0.2.9"})
        self.assertEqual(len(self.ask(plain(1000))[1]), 3)

    def test_no_candidates(self):
        self.join()
        self.share(plain(300))  # (one's own team is never offered)
        self.assertEqual(self.call("POST", "/v1/candidates", {"team": plain(300)}, SECRET),
                         (200, {"chance": 15, "candidates": ""}))
        self.assertEqual(self.call("POST", "/v1/candidates", {"team": plain(300)})[0], 401)

    def test_result_pays_once_and_repeats(self):
        self.join(name="Asker")
        self.join(OTHER, name="Owner")
        self.assertEqual(self.share(plain(300), OTHER)[0], 200)
        token, offered, _ = self.ask(plain(300))[1][0]
        self.assertEqual(self.rows("SELECT result, reward FROM encounters"), [("", int(offered))])
        status, out = self.result(token)
        self.assertEqual((status, out), (200, {"reward": int(offered)}))
        for _ in range(5):
            self.assertEqual(self.result(token), (200, out))
        self.assertEqual(self.rows("SELECT result, reward FROM encounters"), [("won", out["reward"])])

    def test_result_needs_own_token(self):
        token = self.pair()
        for bad, secret in ((token, OTHER), (hx(5), SECRET), ("zz", SECRET), (None, SECRET)):
            self.assertEqual(self.result(bad, secret=secret)[0], 400, bad)
        self.assertEqual(self.result(token, "draw")[0], 400)
        self.assertEqual(self.rows("SELECT result FROM encounters"), [("",)])

    def test_changed_result_refused(self):
        token = self.pair()
        self.assertEqual(self.result(token, "lost")[0], 200)
        self.assertEqual(self.result(token, "won"), (400, {"error": "changed"}))

    def test_a_second_result_is_refused_and_not_repeated(self):
        token = self.pair()
        self.assertEqual(self.result(token, "lost"), (200, {"reward": 0}))
        self.assertEqual(self.result(token, "won"), (400, {"error": "changed"}))
        self.assertEqual(self.news(OTHER), "lost 41736b6572\n")  # (one line, the first result)
        self.assertEqual(self.news(OTHER), "")
        self.assertEqual(self.rows("SELECT result, reward FROM encounters"), [("lost", 0)])

    def test_lost_pays_nothing(self):
        self.assertEqual(self.result(self.pair(), "lost"), (200, {"reward": 0}))

    def test_news_once_to_owner(self):
        token = self.pair()
        self.assertEqual(self.news(OTHER), "")  # (nothing decided yet)
        self.result(token, "won")
        self.assertEqual(self.news(SECRET), "")
        self.assertEqual(self.news(OTHER), "won 41736b6572\n")  # (the asker's name)
        self.assertEqual(self.news(OTHER), "")
        self.result(token, "won")
        self.assertEqual(self.news(OTHER), "")

    def test_unshare_and_delete_account_remove_everything(self):
        token = self.pair()
        self.assertEqual(self.call("DELETE", "/v1/team", secret=OTHER), (200, {"deleted": True}))
        self.assertEqual(self.rows("SELECT COUNT(*) FROM teams"), [(0,)])
        self.assertEqual(self.ask(plain(300))[1], [])
        self.assertEqual(self.rows("SELECT owner FROM encounters"), [("",)])
        self.assertEqual(self.result(token)[0], 200)  # (the asker still gets what was won)
        self.assertEqual(self.news(OTHER), "")
        self.share(plain(300), OTHER)
        self.share(plain(300))
        self.ask(plain(300))
        self.assertEqual(self.call("DELETE", "/v1/account", secret=OTHER)[0], 200)
        self.assertEqual(self.rows("SELECT COUNT(*) FROM teams"), [(1,)])
        self.assertEqual(self.rows("SELECT DISTINCT owner FROM encounters"), [("",)])
        self.assertEqual(self.call("DELETE", "/v1/account", secret=SECRET)[0], 200)
        for table in ("teams", "encounters", "accounts"):
            self.assertEqual(self.rows("SELECT COUNT(*) FROM " + table), [(0,)], table)

    def test_open_tokens_bounded(self):
        first = self.pair()
        for _ in range(25):
            self.ask(plain(300))
        self.assertEqual(self.rows("SELECT COUNT(*) FROM encounters WHERE result = ''"), [(20,)])
        self.assertEqual(self.result(first)[0], 400)
        # (an open token older than seven days is no more)
        newest = self.ask(plain(300))[1][0][0]
        self.stop()
        c = sqlite3.connect(self.db)
        c.execute("UPDATE encounters SET created = created - 8 * 86400")
        c.commit()
        c.close()
        self.start(self.db)
        self.assertEqual(self.result(newest)[0], 400)

    def test_daily_and_size_limits_apply_to_new_routes(self):
        self.stop()
        self.start(self.db, "--daily-records", "3")
        self.join()
        self.assertEqual(self.share(team())[0], 200)
        self.assertEqual(self.ask(team())[1], [])
        self.assertEqual(self.call("POST", "/v1/news", {}, SECRET)[0], 200)
        self.assertEqual(self.share(team()), (429, {"error": "slow_down"}))
        self.assertEqual(self.call("DELETE", "/v1/team", secret=SECRET)[0], 200)
        self.stop()
        self.start(self.db, "--max-db-mb", "0")
        self.assertEqual(self.share(team()), (503, {"error": "server_full"}))
        self.assertEqual(self.call("DELETE", "/v1/team", secret=SECRET)[0], 200)


class BountyTest(Service):
    def hunt(self, t, secret=SECRET):
        status, out = self.call("POST", "/v1/bounties", {"team": t}, secret)
        self.assertEqual(status, 200, out)
        return [line.split(" ") for line in out["bounties"].splitlines()]  # (token, bonus item, team)

    def result(self, token, result="won", secret=SECRET):
        return self.call("POST", "/v1/results", {"token": token, "result": result}, secret)

    def owners(self, accounts):
        for n, (secret, points) in enumerate(accounts.items()):
            where = {"X-Forwarded-For": "192.0.2.%d" % n}
            self.assertEqual(self.call("POST", "/v1/join", {"secret": secret, "name": "A"}, headers=where)[0], 200)
            self.assertEqual(self.call("PUT", "/v1/team", {"team": plain(points)}, secret, headers=where)[0], 200)

    def age(self, token, days):
        c = sqlite3.connect(self.db)
        c.execute("UPDATE encounters SET created = created - ? * 86400 WHERE token = ?", (days, token))
        c.commit()
        c.close()

    def pair(self, points=330):
        """OTHER shares a team; SECRET (name Asker, team of 300) hunts it: its token and bonus item."""
        self.join(name="Asker")
        self.join(OTHER, name="Owner")
        self.assertEqual(self.call("PUT", "/v1/team", {"team": plain(points)}, OTHER)[0], 200)
        token, item, _ = self.hunt(plain(300))[0]
        return token, int(item)

    def test_bounties_by_score(self):
        self.stop()
        self.start(self.db, "--trust-forwarded")
        self.owners({SECRET: 1000, OTHER: 800, THIRD: 1200, FOURTH: 799, FIFTH: 1201})
        found = self.hunt(plain(1000))
        self.assertEqual(sorted(t for _, _, t in found), sorted([plain(800), plain(1200)]))
        for token, _, _ in found:
            self.assertRegex(token, "^[0-9a-f]{32}$")
        self.assertEqual(self.rows("SELECT DISTINCT kind FROM encounters"), [("bounty",)])
        self.call("POST", "/v1/join", {"secret": SIXTH, "name": "A"}, headers={"X-Forwarded-For": "192.0.2.9"})
        for secret, points in ((FOURTH, 1000), (FIFTH, 1001), (SIXTH, 999)):
            self.call("PUT", "/v1/team", {"team": plain(points)}, secret, headers={"X-Forwarded-For": "192.0.2.9"})
        self.assertEqual(len(self.hunt(plain(1000))), 3)
        self.assertEqual(self.call("POST", "/v1/bounties", {"team": "1/41"}, SECRET)[0], 400)

    def test_item_only_for_stronger_team(self):
        self.stop()
        self.start(self.db, "--trust-forwarded")
        self.owners({SECRET: 1000, OTHER: 1000, THIRD: 1001, FOURTH: 900})
        items = {t: int(item) for _, item, t in self.hunt(plain(1000))}
        self.assertEqual((items[plain(1000)], items[plain(900)]), (0, 0))
        self.assertIn(items[plain(1001)], (73, 99, 88, 77, 89))

    def test_result_pays_once(self):
        token, item = self.pair()
        self.assertIn(item, (73, 99, 88, 77, 89))
        for _ in range(3):
            self.assertEqual(self.result(token), (200, {"reward": item}))
        self.assertEqual(self.result(token, "lost"), (400, {"error": "changed"}))

    def test_bounty_token_lasts_30_days(self):
        self.pair()
        tokens = [self.hunt(plain(300))[0][0] for _ in range(3)]
        for token, days in zip(tokens, (8, 29, 31)):
            self.age(token, days)
        self.assertEqual(self.call("POST", "/v1/candidates", {"team": plain(300)}, SECRET)[0], 200)
        self.assertEqual([self.result(t)[0] for t in tokens], [200, 200, 400])

    def test_bounties_only_as_many_as_asked_for(self):
        self.stop()
        self.start(self.db, "--trust-forwarded")
        self.owners({SECRET: 1000, OTHER: 1000, THIRD: 1000, FOURTH: 1000})
        for count, got in ((1, 1), (2, 2), (3, 3), (9, 3), (0, 3), ("1", 3), (None, 3)):
            body = {"team": plain(1000)} if count is None else {"team": plain(1000), "count": count}
            status, out = self.call("POST", "/v1/bounties", body, SECRET)
            self.assertEqual((status, len(out["bounties"].splitlines())), (200, got), count)

    def test_a_taken_bounty_outlasts_later_questions(self):
        first, _ = self.pair()
        for _ in range(30):  # (a month of one a day)
            self.hunt(plain(300))
        self.assertEqual(self.result(first)[0], 200)

    def test_open_bounties_bounded_apart_from_invasions(self):
        first, _ = self.pair()
        for _ in range(25):
            self.call("POST", "/v1/candidates", {"team": plain(300)}, SECRET)
        count = "SELECT COUNT(*) FROM encounters WHERE result = '' AND kind = "
        self.assertEqual(self.rows(count + "'bounty'"), [(1,)])
        self.stop()
        self.start(self.db, "--trust-forwarded")
        for n in range(45):  # (from many addresses: not what the request limit is about)
            self.call("POST", "/v1/bounties", {"team": plain(300)}, SECRET, headers={"X-Forwarded-For": "198.51.100.%d" % n})
        self.assertEqual(self.rows(count + "'bounty'"), [(40,)])
        self.assertEqual(self.rows(count + "'invasion'"), [(20,)])
        self.assertEqual(self.result(first)[0], 400)

    def test_news_says_bounty(self):
        token, _ = self.pair()
        self.result(token, "lost")
        self.assertEqual(self.call("POST", "/v1/news", {}, OTHER), (200, {"news": "lost 41736b6572 bounty\n"}))

    def test_limits_apply(self):
        self.assertEqual(self.call("POST", "/v1/bounties", {"team": team()})[0], 401)
        self.stop()
        self.start(self.db, "--daily-records", "1")
        self.join()
        self.assertEqual(self.hunt(team()), [])
        self.assertEqual(self.call("POST", "/v1/bounties", {"team": team()}, SECRET), (429, {"error": "slow_down"}))
        self.stop()
        self.start(self.db, "--max-db-mb", "0")
        self.assertEqual(self.call("POST", "/v1/bounties", {"team": team()}, SECRET), (503, {"error": "server_full"}))


if __name__ == "__main__":
    unittest.main()
