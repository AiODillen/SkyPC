#!/usr/bin/env python3
"""SkyPC online service (docs/superpowers/specs/2026-12-02-soft-online-design.md, 1c): accounts and item histories over
HTTP+JSON, kept in SQLite. Standard library only. It stores numbers and player-chosen names, no game code or data. It
speaks plain HTTP: put a TLS reverse proxy in front of it (README.md).

  skypc_online.py serve --db PATH --port N [--bind 127.0.0.1] [--trust-forwarded] [--max-items 200000]
  skypc_online.py backup DB DEST
"""
import argparse
import collections
import hashlib
import json
import os
import re
import secrets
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
STATES = ("held", "used", "lost", "sold", "given", "lost_track")
ID = re.compile(r"[0-9a-f]{32}")
SECRET = re.compile(r"[0-9a-f]{64}")
TYPE = re.compile(r"[a-z_]{1,32}")

SCHEMA = """
CREATE TABLE IF NOT EXISTS accounts(id TEXT PRIMARY KEY, secret_hash TEXT NOT NULL UNIQUE, name TEXT NOT NULL,
                                    created INTEGER NOT NULL);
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
"""


class Refuse(Exception):
    def __init__(self, status, word):
        super().__init__(word)
        self.status, self.word = status, word


class Limiter:
    """At most `count` calls per `seconds` for each key."""

    def __init__(self, count, seconds):
        self.count, self.seconds = count, seconds
        self.calls = {}
        self.lock = threading.Lock()

    def allow(self, key):
        now = time.monotonic()
        with self.lock:
            if len(self.calls) > 10000:  # (forget addresses that have been quiet)
                self.calls = {k: v for k, v in self.calls.items() if now - v[-1] < self.seconds}
            q = self.calls.setdefault(key, collections.deque())
            while q and now - q[0] >= self.seconds:
                q.popleft()
            if len(q) >= self.count:
                return False
            q.append(now)
            return True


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
    db.execute("INSERT OR IGNORE INTO accounts VALUES(?,?,?,?)", (secrets.token_hex(16), hashed, name, int(time.time())))
    return {"account": db.execute("SELECT id FROM accounts WHERE secret_hash = ?", (hashed,)).fetchone()[0]}


def account_of(db, authorization):
    parts = (authorization or "").split(" ")
    if len(parts) == 2 and parts[0] == "Bearer" and matches(SECRET, parts[1]):
        row = db.execute("SELECT id FROM accounts WHERE secret_hash = ?",
                         (hashlib.sha256(parts[1].encode()).hexdigest(),)).fetchone()
        if row:
            return row[0]
    raise Refuse(401, "unknown_account")


def records(db, account, body, max_items):
    events, items = body.get("events"), body.get("items")
    if not isinstance(events, list) or not isinstance(items, list):
        raise Refuse(400, "bad_request")
    if len(events) + len(items) > MAX_RECORDS:
        raise Refuse(413, "too_many")
    refused = []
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
    for table in ("events", "items"):
        if db.execute(f"SELECT COUNT(*) FROM {table} WHERE account = ?", (account,)).fetchone()[0] > max_items:
            raise Refuse(413, "full")  # (the transaction is rolled back: nothing of this request is kept)
    return {"refused": refused}


def delete_account(db, account):
    db.execute("DELETE FROM history WHERE item IN (SELECT id FROM items WHERE account = ?)", (account,))
    for table in ("items", "events"):
        db.execute(f"DELETE FROM {table} WHERE account = ?", (account,))
    db.execute("DELETE FROM accounts WHERE id = ?", (account,))
    return {"deleted": True}


class Handler(BaseHTTPRequestHandler):
    timeout = 10  # seconds a connection may stall
    server_version = "skypc-online"
    sys_version = ""

    def do_GET(self):
        self.answer("GET")

    def do_POST(self):
        self.answer("POST")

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
        address = self.address()
        if not self.server.requests.allow(address):
            raise Refuse(429, "slow_down")
        route = (method, self.path)
        if route == ("GET", "/v1/health"):
            return {"ok": True, "api": API}
        if route not in (("POST", "/v1/join"), ("POST", "/v1/records"), ("DELETE", "/v1/account")):
            raise Refuse(404, "not_found")
        body = self.body() if method == "POST" else None
        if self.path == "/v1/join" and not self.server.joins.allow(address):
            raise Refuse(429, "slow_down")
        db = connect(self.server.db)
        try:
            db.execute("BEGIN IMMEDIATE")
            if self.path == "/v1/join":
                out = join(db, body)
            else:
                account = account_of(db, self.headers.get("Authorization"))
                if method == "DELETE":
                    out = delete_account(db, account)
                else:
                    out = records(db, account, body, self.server.max_items)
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
    server.requests, server.joins = Limiter(REQUESTS_PER_MINUTE, 60), Limiter(JOINS_PER_HOUR, 3600)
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
    s.set_defaults(run=serve)
    b = sub.add_parser("backup")
    b.add_argument("db")
    b.add_argument("dest")
    b.set_defaults(run=backup)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
