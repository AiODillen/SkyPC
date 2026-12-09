#!/usr/bin/env python3
"""SkyPC online service (docs/superpowers/specs/2026-12-02-soft-online-design.md, 1c and 1d): accounts, item histories,
shared teams and invasions over HTTP+JSON, kept in SQLite. Standard library only. It stores numbers and player-chosen names, no game code or data. It
speaks plain HTTP: put a TLS reverse proxy in front of it (README.md).

  skypc_online.py serve --db PATH --port N [--bind 127.0.0.1] [--trust-forwarded] [--max-items 200000]
                        [--max-history 600000] [--daily-records 500000] [--max-db-mb 2048] [--invasion-chance 15]
  skypc_online.py backup DB DEST
"""
import argparse
import collections
import hashlib
import ipaddress
import json
import os
import re
import secrets
import signal
import sqlite3
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

API = 1
MAX_BODY = 1 << 20
MAX_RECORDS = 2000       # events and items in one request
MAX_ITEMS = 200000       # per account (and as many events)
REQUESTS_PER_MINUTE = 60  # per address
JOINS_PER_HOUR = 5
MAX_HISTORY = 600000     # state changes per account (three for every item it may have)
DAILY_RECORDS = 500000   # per address: one first upload of the largest account fits
MAX_DB_MB = 2048         # the whole database: above this nothing more is stored
MAX_ADDRESSES = 10000    # remembered by each limit; the longest quiet one is forgotten first
STATES = ("held", "used", "lost", "sold", "given", "lost_track")
ID = re.compile(r"[0-9a-f]{32}")
SECRET = re.compile(r"[0-9a-f]{64}")
TYPE = re.compile(r"[a-z_]{1,32}")
INVASION_CHANCE = 15       # percent per floor
OPEN_TOKENS = 20           # encounters an account may have without a result
TOKEN_DAYS = 7             # an encounter without a result lasts this long
BOUNTY_DAYS = 30           # a bounty waits on a job list for longer
OPEN_BOUNTIES = 40         # over a month of one a day: a job taken weeks ago still reports
TOLD_DAYS = 30             # a decided and told one is forgotten after this long
CANDIDATES = 3
MAX_TEAM = 2048
REWARDS = ((73, 30), (99, 30), (88, 15), (77, 15), (89, 10))  # (item id, weight): Reviver Seed, Max Elixir, Ginseng,
                                                              # Life Seed, Joy Seed
NUMBER = re.compile(r"[0-9]{1,6}")
HEX_BYTES = re.compile(r"(?:[0-9a-f]{2}){0,10}")
SKILLS = re.compile(r"[0-9a-f]{18}")

SCHEMA = """
CREATE TABLE IF NOT EXISTS accounts(id TEXT PRIMARY KEY, secret_hash TEXT NOT NULL UNIQUE, name TEXT NOT NULL,
                                    created INTEGER NOT NULL, history INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS events(id TEXT PRIMARY KEY, account TEXT NOT NULL, type TEXT NOT NULL, detail TEXT NOT NULL,
                                  dungeon INTEGER NOT NULL, floor INTEGER NOT NULL, run TEXT NOT NULL,
                                  time INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS items(id TEXT PRIMARY KEY, account TEXT NOT NULL, kind INTEGER NOT NULL, event TEXT NOT NULL,
                                 state TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS history(seq INTEGER PRIMARY KEY AUTOINCREMENT, item TEXT NOT NULL, state TEXT NOT NULL,
                                   received INTEGER NOT NULL);
CREATE INDEX IF NOT EXISTS events_account ON events(account);
CREATE INDEX IF NOT EXISTS items_account ON items(account);
CREATE INDEX IF NOT EXISTS history_item ON history(item);
CREATE TABLE IF NOT EXISTS teams(account TEXT PRIMARY KEY, team TEXT NOT NULL, score INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS encounters(token TEXT PRIMARY KEY, asker TEXT NOT NULL, owner TEXT NOT NULL,
                                      result TEXT NOT NULL DEFAULT '', reward INTEGER NOT NULL DEFAULT 0,
                                      created INTEGER NOT NULL, told INTEGER NOT NULL DEFAULT 0, kind TEXT NOT NULL DEFAULT 'invasion');
CREATE INDEX IF NOT EXISTS teams_score ON teams(score);
CREATE INDEX IF NOT EXISTS encounters_asker ON encounters(asker);
CREATE INDEX IF NOT EXISTS encounters_owner ON encounters(owner);
"""


class Refuse(Exception):
    def __init__(self, status, word):
        super().__init__(word)
        self.status, self.word = status, word


def recall(table, key, new):
    """The entry of `key` in an address table that stays at most MAX_ADDRESSES long."""
    entry = table.get(key)
    if entry is None:
        entry = table[key] = new()
        while len(table) > MAX_ADDRESSES:
            table.popitem(last=False)
    else:
        table.move_to_end(key)
    return entry


class Limiter:
    """At most `count` calls per `seconds` for each key."""

    def __init__(self, count, seconds):
        self.count, self.seconds = count, seconds
        self.calls = collections.OrderedDict()
        self.lock = threading.Lock()

    def allow(self, key):
        now = time.monotonic()
        with self.lock:
            q = recall(self.calls, key, collections.deque)
            while q and now - q[0] >= self.seconds:
                q.popleft()
            if len(q) >= self.count:
                return False
            q.append(now)
            return True


class Budget:
    """At most `total` units in each window of `seconds` for each key."""

    def __init__(self, total, seconds):
        self.total, self.seconds = total, seconds
        self.spent = collections.OrderedDict()
        self.lock = threading.Lock()

    def take(self, key, units):
        now = time.monotonic()
        with self.lock:
            window = recall(self.spent, key, lambda: [now, 0])  # [began, used]
            if now - window[0] >= self.seconds:
                window[:] = [now, 0]
            if window[1] + units > self.total:
                return False
            window[1] += units
            return True


def limit_key(address):
    """What an address counts as: an IPv6 host is given a whole /64, so all of it counts as one."""
    try:
        ip = ipaddress.ip_address(address)
    except ValueError:
        return address[:64]
    if ip.version == 4:
        return str(ip)
    return str(ip.ipv4_mapped) if ip.ipv4_mapped else "%x/64" % (int(ip) >> 64)


def connect(path):
    db = sqlite3.connect(path, timeout=10, isolation_level=None)  # (transactions are begun by hand)
    db.execute("PRAGMA secure_delete = ON")
    return db


def matches(pattern, value):
    return isinstance(value, str) and pattern.fullmatch(value) is not None


def number(value, low, high):
    return type(value) is int and low <= value <= high


def text(value, low, high):
    return isinstance(value, str) and low <= len(value) <= high and value.isprintable()


def event_row(e):
    """(id, type, detail, dungeon, floor, run, time) of a well-formed event, else None."""
    if not isinstance(e, dict):
        return None
    row = tuple(e.get(k) for k in ("id", "type", "detail", "dungeon", "floor", "run", "time"))
    i, kind, detail, dungeon, floor, run, at = row
    good = (matches(ID, i) and matches(TYPE, kind) and text(detail, 0, 120) and number(dungeon, 0, 65535)
            and number(floor, 0, 255) and (run == "" or matches(ID, run)) and number(at, 0, 1 << 53))
    return row if good else None


def item_row(i):
    """(id, kind, event, state) of a well-formed item, else None."""
    if not isinstance(i, dict):
        return None
    row = tuple(i.get(k) for k in ("id", "kind", "event", "state"))
    good = matches(ID, row[0]) and number(row[1], 1, 1399) and matches(ID, row[2]) and row[3] in STATES
    return row if good else None


def refused_id(record):
    i = record.get("id") if isinstance(record, dict) else None
    return i if text(i, 0, 32) else ""


def join(db, body):
    secret, name = body.get("secret"), body.get("name")
    if not matches(SECRET, secret) or not text(name, 1, 20):
        raise Refuse(400, "bad_request")
    hashed = hashlib.sha256(secret.encode()).hexdigest()
    db.execute("INSERT OR IGNORE INTO accounts(id, secret_hash, name, created) VALUES(?,?,?,?)", (secrets.token_hex(16), hashed, name, int(time.time())))
    return {"account": db.execute("SELECT id FROM accounts WHERE secret_hash = ?", (hashed,)).fetchone()[0]}


def account_of(db, authorization):
    parts = (authorization or "").split(" ")
    if len(parts) == 2 and parts[0] == "Bearer" and matches(SECRET, parts[1]):
        row = db.execute("SELECT id FROM accounts WHERE secret_hash = ?",
                         (hashlib.sha256(parts[1].encode()).hexdigest(),)).fetchone()
        if row:
            return row[0]
    raise Refuse(401, "unknown_account")


def records(db, account, body, max_items, max_history):
    events, items = body.get("events"), body.get("items")
    if not isinstance(events, list) or not isinstance(items, list):
        raise Refuse(400, "bad_request")
    if len(events) + len(items) > MAX_RECORDS:
        raise Refuse(413, "too_many")
    refused = []
    changes = 0
    now = int(time.time())
    for record in events:
        row = event_row(record)
        if row is None:
            refused.append({"id": refused_id(record), "why": "bad"})
            continue
        had = db.execute("SELECT account, id, type, detail, dungeon, floor, run, time FROM events WHERE id = ?",
                         (row[0],)).fetchone()
        if had is None:
            db.execute("INSERT INTO events VALUES(?,?,?,?,?,?,?,?)", (row[0], account, *row[1:]))
        elif had[0] != account:
            refused.append({"id": row[0], "why": "taken"})
        elif had[1:] != row:
            refused.append({"id": row[0], "why": "changed"})
    for record in items:
        row = item_row(record)
        if row is None:
            refused.append({"id": refused_id(record), "why": "bad"})
            continue
        i, kind, event, state = row
        had = db.execute("SELECT account, kind, event, state FROM items WHERE id = ?", (i,)).fetchone()
        if had is not None and had[0] != account:
            refused.append({"id": i, "why": "taken"})
        elif had is not None and had[1:3] != (kind, event):
            refused.append({"id": i, "why": "changed"})
        elif had is None and db.execute("SELECT 1 FROM events WHERE id = ? AND account = ?",
                                        (event, account)).fetchone() is None:
            refused.append({"id": i, "why": "unknown_event"})
        elif had is None or had[3] != state:
            if had is None:
                db.execute("INSERT INTO items VALUES(?,?,?,?,?)", (i, account, kind, event, state))
            else:
                db.execute("UPDATE items SET state = ? WHERE id = ?", (state, i))
            db.execute("INSERT INTO history(item, state, received) VALUES(?,?,?)", (i, state, now))
            changes += 1
    for table in ("events", "items"):
        if db.execute(f"SELECT COUNT(*) FROM {table} WHERE account = ?", (account,)).fetchone()[0] > max_items:
            raise Refuse(413, "full")  # (the transaction is rolled back: nothing of this request is kept)
    if changes:
        db.execute("UPDATE accounts SET history = history + ? WHERE id = ?", (changes, account))
        if db.execute("SELECT history FROM accounts WHERE id = ?", (account,)).fetchone()[0] > max_history:
            raise Refuse(413, "full")
    return {"refused": refused}


def numbers(fields, ranges):
    """The fields as numbers, each within its (low, high); else None."""
    if len(fields) != len(ranges) or not all(NUMBER.fullmatch(f) for f in fields):
        return None
    out = [int(f) for f in fields]
    return out if all(low <= v <= high for v, (low, high) in zip(out, ranges)) else None


def name_ok(text):
    """Hex of at most ten game bytes: printable in the game's set, and no text tags."""
    if not HEX_BYTES.fullmatch(text):
        return False
    return all((0x20 <= b <= 0x7e or b >= 0xa1) and b not in b"[]" for b in bytes.fromhex(text))


def pokemon(species):
    base = species - 600 if species >= 600 else species
    return 1 <= base <= 554 and not 537 <= base <= 551 and base not in (553, 554)


def member_score(text):
    """The strength of one member of a team string, else None."""
    f = text.split(".")
    if len(f) != 12:
        return None
    head = numbers(f[:8], ((1, 1154), (1, 100), (1, 999), (0, 255), (0, 255), (0, 255), (0, 255), (1, 999)))
    if head is None or not pokemon(head[0]) or not SKILLS.fullmatch(f[8]) or numbers(f[9:10], ((0, 1399),)) is None:
        return None
    if not name_ok(f[10]):
        return None
    moves = [numbers(m.split("-"), ((1, 558), (0, 99), (0, 999), (0, 125))) for m in f[11].split("_")]
    if not 1 <= len(moves) <= 4 or None in moves or len({m[0] for m in moves}) != len(moves):
        return None
    _, level, hp, atk, spa, df, spd, iq = head
    strength = sum(power * min(accuracy, 100) // 100 + boost for _, boost, power, accuracy in moves)
    return level * 10 + hp + atk + spa + df + spd + iq // 20 + strength // 4


def team_score(team):
    """The strength of a team string (the client's invasion_model.hpp, checked again here); 400 if it is not one."""
    if isinstance(team, str) and len(team) <= MAX_TEAM:
        parts = team.split("/")
        if 3 <= len(parts) <= 6 and parts[0] == "1" and parts[1] and name_ok(parts[1]):
            scores = [member_score(m) for m in parts[2:]]
            if None not in scores:
                return sum(scores)
    raise Refuse(400, "bad_team")


def share_team(db, account, body):
    score = team_score(body.get("team"))
    db.execute("INSERT OR REPLACE INTO teams(account, team, score) VALUES(?,?,?)", (account, body["team"], score))
    return {"score": score}


def forget_owner(db, account):
    """Takes `account` out of the encounters as the one invading; the invaded keep their token and what they won."""
    db.execute("UPDATE encounters SET owner = '', told = 1 WHERE owner = ?", (account,))


def unshare_team(db, account):
    db.execute("DELETE FROM teams WHERE account = ?", (account,))
    forget_owner(db, account)
    return {"deleted": True}


def lifetime(kind):
    return (BOUNTY_DAYS if kind == "bounty" else TOKEN_DAYS) * 86400


def encounters(db, account, body, kind, reward_for, open_most, most=CANDIDATES):
    """Up to CANDIDATES teams near the asker's strength, each under a token of its own: "<token> <reward> <team>" lines.
    `reward_for` (asker score, owner score) is the item beating that team pays."""
    score = team_score(body.get("team"))
    now = int(time.time())
    db.execute("DELETE FROM encounters WHERE result = '' AND kind = ? AND created < ?", (kind, now - lifetime(kind)))
    db.execute("DELETE FROM encounters WHERE told = 1 AND result != '' AND created < ?", (now - TOLD_DAYS * 86400,))
    found = db.execute("SELECT account, team, score FROM teams WHERE account != ? AND score * 5 BETWEEN ? AND ? "
                       "ORDER BY RANDOM() LIMIT ?", (account, score * 4, score * 6, most)).fetchall()
    lines = []
    for owner, team, theirs in found:
        token, reward = secrets.token_hex(16), reward_for(score, theirs)
        db.execute("INSERT INTO encounters(token, asker, owner, created, reward, kind) VALUES(?,?,?,?,?,?)",
                   (token, account, owner, now, reward, kind))
        lines.append(f"{token} {reward} {team}\n")
    db.execute("DELETE FROM encounters WHERE asker = ?1 AND kind = ?2 AND result = '' AND token NOT IN (SELECT token "
               "FROM encounters WHERE asker = ?1 AND kind = ?2 AND result = '' ORDER BY rowid DESC LIMIT ?3)",
               (account, kind, open_most))
    return "".join(lines)


def candidates(db, account, body, chance):
    # (the game hands the reward over the moment the team is beaten)
    return {"chance": chance,
            "candidates": encounters(db, account, body, "invasion", lambda mine, theirs: draw_reward(), OPEN_TOKENS)}


def bounties(db, account, body):
    # (the game's own job reward is paid anyway: only a stronger team adds an item)
    count = body.get("count")  # how many the asker still has room for
    most = count if type(count) is int and 1 <= count <= CANDIDATES else CANDIDATES
    return {"bounties": encounters(db, account, body, "bounty",
                                   lambda mine, theirs: draw_reward() if theirs > mine else 0, OPEN_BOUNTIES, most)}


def draw_reward():
    left = secrets.randbelow(sum(weight for _, weight in REWARDS))
    for item, weight in REWARDS:
        left -= weight
        if left < 0:
            return item


def results(db, account, body):
    token, result = body.get("token"), body.get("result")
    if not matches(ID, token) or result not in ("won", "lost"):
        raise Refuse(400, "bad_request")
    had = db.execute("SELECT result, reward, created, kind FROM encounters WHERE token = ? AND asker = ?",
                     (token, account)).fetchone()
    if had is None or (not had[0] and had[2] < time.time() - lifetime(had[3])):
        raise Refuse(400, "unknown_token")
    if had[0]:
        if had[0] != result:
            raise Refuse(400, "changed")
        return {"reward": had[1]}
    reward = had[1] if result == "won" else 0
    db.execute("UPDATE encounters SET result = ?, reward = ? WHERE token = ?", (result, reward, token))
    return {"reward": reward}


def news(db, account):
    """What happened to the invasions and bounties with one's team since last asked; the result is the other player's."""
    found = db.execute("SELECT e.token, e.result, a.name, e.kind FROM encounters e LEFT JOIN accounts a ON a.id = e.asker "
                       "WHERE e.owner = ? AND e.result != '' AND e.told = 0 ORDER BY e.rowid LIMIT 20",
                       (account,)).fetchall()
    for token, _, _, _ in found:
        db.execute("UPDATE encounters SET told = 1 WHERE token = ?", (token,))
    return {"news": "".join(f"{result} {(name or '').encode('latin-1', 'replace').hex()}{' bounty' if kind == 'bounty' else ''}\n"
                            for _, result, name, kind in found)}


def used_bytes(db):
    pages, free, size = (db.execute("PRAGMA " + n).fetchone()[0] for n in ("page_count", "freelist_count", "page_size"))
    return (pages - free) * size


def delete_account(db, account):
    db.execute("DELETE FROM history WHERE item IN (SELECT id FROM items WHERE account = ?)", (account,))
    for table in ("items", "events"):
        db.execute(f"DELETE FROM {table} WHERE account = ?", (account,))
    forget_owner(db, account)
    db.execute("DELETE FROM encounters WHERE asker = ?", (account,))
    db.execute("DELETE FROM teams WHERE account = ?", (account,))
    db.execute("DELETE FROM accounts WHERE id = ?", (account,))
    return {"deleted": True}


ROUTES = (("POST", "/v1/join"), ("POST", "/v1/records"), ("DELETE", "/v1/account"), ("PUT", "/v1/team"),
          ("DELETE", "/v1/team"), ("POST", "/v1/candidates"), ("POST", "/v1/bounties"), ("POST", "/v1/results"),
          ("POST", "/v1/news"))


class Handler(BaseHTTPRequestHandler):
    timeout = 10  # seconds a connection may stall
    server_version = "skypc-online"
    sys_version = ""

    def do_GET(self):
        self.answer("GET")

    def do_POST(self):
        self.answer("POST")

    def do_PUT(self):
        self.answer("PUT")

    def do_DELETE(self):
        self.answer("DELETE")

    def answer(self, method):
        try:
            status, out = 200, self.handle_api(method)
        except Refuse as r:
            status, out = r.status, {"error": r.word}
        except Exception as e:  # (a fault in one request must not take the service down)
            print(f"error: {type(e).__name__}: {e}", file=sys.stderr, flush=True)
            status, out = 500, {"error": "server"}
        data = json.dumps(out).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def address(self):
        forwarded = self.headers.get("X-Forwarded-For") if self.server.trust_forwarded else None
        # (the last entry is the one our own proxy added; earlier ones are whatever the client claimed)
        return forwarded.split(",")[-1].strip() if forwarded else self.client_address[0]

    def body(self):
        length = self.headers.get("Content-Length", "")
        if not re.fullmatch("[0-9]{1,12}", length):
            raise Refuse(400, "bad_request")
        if int(length) > MAX_BODY:
            raise Refuse(413, "too_big")
        try:
            body = json.loads(self.rfile.read(int(length)).decode("utf-8"))
        except (ValueError, RecursionError):
            raise Refuse(400, "bad_request") from None
        if not isinstance(body, dict):
            raise Refuse(400, "bad_request")
        return body

    def handle_api(self, method):
        address = limit_key(self.address())
        if not self.server.requests.allow(address):
            raise Refuse(429, "slow_down")
        route = (method, self.path)
        if route == ("GET", "/v1/health"):
            return {"ok": True, "api": API}
        if route not in ROUTES:
            raise Refuse(404, "not_found")
        body = None if method == "DELETE" else self.body()
        if self.path == "/v1/join" and not self.server.joins.allow(address):
            raise Refuse(429, "slow_down")
        if method != "DELETE" and self.path != "/v1/join":
            sent = 1  # (a team, a question or a result)
            if self.path == "/v1/records":
                sent = sum(len(v) for v in (body.get("events"), body.get("items")) if isinstance(v, list))
            if not self.server.daily.take(address, sent):
                raise Refuse(429, "slow_down")
        db = connect(self.server.db)
        try:
            db.execute("BEGIN IMMEDIATE")
            if self.path == "/v1/join":
                out = join(db, body)
            else:
                account = account_of(db, self.headers.get("Authorization"))
                if route == ("DELETE", "/v1/account"):
                    out = delete_account(db, account)
                elif route == ("DELETE", "/v1/team"):
                    out = unshare_team(db, account)
                elif self.path == "/v1/team":
                    out = share_team(db, account, body)
                elif self.path == "/v1/candidates":
                    out = candidates(db, account, body, self.server.chance)
                elif self.path == "/v1/bounties":
                    out = bounties(db, account, body)
                elif self.path == "/v1/results":
                    out = results(db, account, body)
                elif self.path == "/v1/news":
                    out = news(db, account)
                else:
                    out = records(db, account, body, self.server.max_items, self.server.max_history)
            # (deleting is always possible; anything else that leaves the database too large is rolled back)
            if method != "DELETE" and used_bytes(db) > self.server.max_bytes:
                raise Refuse(503, "server_full")
            db.execute("COMMIT")
            return out
        finally:
            db.close()  # (an uncommitted transaction is rolled back)

    def log_message(self, fmt, *args):  # method, path and status; never headers (they carry secrets)
        print(f"{self.address() if hasattr(self, 'headers') else '-'} {fmt % args}", file=sys.stderr, flush=True)


def serve(args):
    db = connect(args.db)
    db.execute("PRAGMA journal_mode = WAL")
    db.executescript(SCHEMA)
    db.close()
    server = ThreadingHTTPServer((args.bind, args.port), Handler)
    server.daemon_threads = True
    server.db, server.trust_forwarded, server.max_items = args.db, args.trust_forwarded, args.max_items
    server.max_history, server.max_bytes = args.max_history, args.max_db_mb << 20
    server.requests, server.joins = Limiter(REQUESTS_PER_MINUTE, 60), Limiter(JOINS_PER_HOUR, 3600)
    server.daily = Budget(args.daily_records, 86400)
    server.chance = min(max(args.invasion_chance, 0), 100)
    print(f"listening on {server.server_address[1]}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


def backup(args):
    if not os.path.isfile(args.db):
        sys.exit(f"no database at {args.db}")
    source, dest = sqlite3.connect(args.db), sqlite3.connect(args.dest)
    with dest:
        source.backup(dest)
    source.close()
    dest.close()


def main():
    parser = argparse.ArgumentParser(description="SkyPC online service")
    sub = parser.add_subparsers(required=True)
    s = sub.add_parser("serve")
    s.add_argument("--db", required=True)
    s.add_argument("--port", type=int, required=True)
    s.add_argument("--bind", default="127.0.0.1")
    s.add_argument("--trust-forwarded", action="store_true", help="count addresses by X-Forwarded-For (behind a proxy)")
    s.add_argument("--max-items", type=int, default=MAX_ITEMS, help="items per account")
    s.add_argument("--max-history", type=int, default=MAX_HISTORY, help="item state changes per account")
    s.add_argument("--daily-records", type=int, default=DAILY_RECORDS, help="records per address and day")
    s.add_argument("--max-db-mb", type=int, default=MAX_DB_MB, help="size at which nothing more is stored")
    s.add_argument("--invasion-chance", type=int, default=INVASION_CHANCE, help="percent per floor, as told to clients")
    s.set_defaults(run=serve)
    b = sub.add_parser("backup")
    b.add_argument("db")
    b.add_argument("dest")
    b.set_defaults(run=backup)
    args = parser.parse_args()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))  # (in a container the service is process 1: no default action)
    args.run(args)


if __name__ == "__main__":
    main()
