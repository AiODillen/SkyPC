#!/usr/bin/env python3
"""SkyPC co-op relay (docs/superpowers/specs/2026-12-09-coop-relay.md): room codes so players find each other, and a UDP
relay for those who cannot connect directly. It forwards packets between the members of a room and never looks inside
them: no game state, no game data, nothing stored on disk. Standard library only.

  skypc_relay.py serve --port N [--bind 127.0.0.1] [--max-rooms 200]
"""
import argparse
import collections
import hashlib
import hmac
import ipaddress
import secrets
import select
import signal
import socket
import struct
import sys
import time

MAGIC = b"SKR1"
HELLO, HOST, JOIN, DATA, KEEP, LEAVE = 1, 2, 3, 4, 5, 6                  # client to relay
COOKIE, ROOM, PEER, FORWARD, ERROR = 0x81, 0x82, 0x83, 0x84, 0x8F        # relay to client
BAD, NO_ROOM, FULL, MISMATCH, BUSY, GONE = 1, 2, 3, 4, 5, 6              # ERROR's reason
JOINED, LEFT = 1, 0                                                      # PEER's state

CODE_ALPHABET = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ"  # no 0/O, 1/I
CODE_LEN = 6
COOKIE_LEN = 16
TOKEN_LEN = 8
HELLO_MIN = 32            # a HELLO is padded to this, so the answer to an unproven address is smaller than the question
MAX_GAME_ID = 64
MAX_PAYLOAD = 1200        # fits an unfragmented datagram with the header
MAX_PLAYERS = 4           # owner, 2026-12-09
COOKIE_SECONDS = 60       # a cookie is good for this long, at least
MEMBER_SECONDS = 30       # a member not heard from for this long has left
MAX_ROOMS = 200
ROOMS_PER_ADDRESS = 4
TRIES_PER_MINUTE = 20     # HOST and JOIN per address (guessing room codes)
ROOM_BYTES_PER_SECOND = 256 * 1024
ROOM_BURST = 512 * 1024   # a save sent at the session's start
MAX_ADDRESSES = 10000     # remembered by the attempt limit


def message(kind, *parts):
    return MAGIC + bytes([kind]) + b"".join(parts)


def address_key(addr):
    """What the per-address limits count: an IPv4 address, or an IPv6 /64."""
    ip = ipaddress.ip_address(addr[0].split("%")[0])
    if ip.version == 6:
        if ip.ipv4_mapped:
            return str(ip.ipv4_mapped)
        return str(ipaddress.ip_network((ip, 64), strict=False))
    return str(ip)


class Member:
    def __init__(self, addr, slot, now):
        self.addr, self.slot, self.seen = addr, slot, now
        self.token = secrets.token_bytes(TOKEN_LEN)


class Room:
    def __init__(self, code, game_id, now):
        self.code, self.game_id = code, game_id
        self.members = {}  # slot -> Member; slot 0 is the host
        self.budget, self.filled = float(ROOM_BURST), now

    def spend(self, size, now):
        self.budget = min(ROOM_BURST, self.budget + (now - self.filled) * ROOM_BYTES_PER_SECOND)
        self.filled = now
        if size > self.budget:
            return False
        self.budget -= size
        return True


class Relay:
    """The whole service without its socket: handle() and expire() return the datagrams to send as (address, bytes)."""

    def __init__(self, max_rooms=MAX_ROOMS):
        self.max_rooms = max_rooms
        self.secret = secrets.token_bytes(32)
        self.rooms = {}    # code -> Room
        self.tokens = {}   # token -> (Room, Member)
        self.tries = collections.OrderedDict()  # address key -> times of HOST/JOIN

    # ---- helpers

    def cookie(self, addr, window):
        text = f"{addr[0]}|{addr[1]}|{window}".encode()
        return hmac.new(self.secret, text, hashlib.sha256).digest()[:COOKIE_LEN]

    def cookie_ok(self, cookie, addr, now):
        window = int(now // COOKIE_SECONDS)
        return any(hmac.compare_digest(cookie, self.cookie(addr, w)) for w in (window, window - 1))

    def allowed(self, addr, now):
        key = address_key(addr)
        times = self.tries.pop(key, None) or collections.deque()
        self.tries[key] = times
        while len(self.tries) > MAX_ADDRESSES:
            self.tries.popitem(last=False)
        while times and times[0] <= now - 60:
            times.popleft()
        if len(times) >= TRIES_PER_MINUTE:
            return False
        times.append(now)
        return True

    @staticmethod
    def peer(member, state):
        ip = member.addr[0].encode()
        return message(PEER, bytes([member.slot, state, len(ip)]), ip, struct.pack("!H", member.addr[1]))

    @staticmethod
    def welcome(room, member):
        return message(ROOM, room.code.encode(), member.token, bytes([member.slot]))

    def find(self, addr):
        return next(((r, m) for r, m in self.tokens.values() if m.addr == addr), None)

    def remove(self, room, member):
        """The member leaves; with the host the room goes."""
        out = []
        leaving = list(room.members.values()) if member.slot == 0 else [member]
        for m in leaving:
            self.tokens.pop(m.token, None)
            room.members.pop(m.slot, None)
        if member.slot == 0:
            del self.rooms[room.code]
            out += [(m.addr, self.peer(member, LEFT)) for m in leaving if m is not member]
        elif 0 in room.members:
            out.append((room.members[0].addr, self.peer(member, LEFT)))
        return out

    # ---- requests

    def handle(self, data, addr, now):
        if len(data) < 5 or data[:4] != MAGIC:
            return []
        kind, body = data[4], data[5:]
        if kind == HELLO:
            if len(data) < HELLO_MIN:
                return []
            return [(addr, message(COOKIE, self.cookie(addr, int(now // COOKIE_SECONDS))))]
        if kind in (HOST, JOIN):
            return self.enter(kind, body, addr, now)
        if kind in (DATA, KEEP, LEAVE):
            return self.member_message(kind, body, addr, now)
        return []

    def enter(self, kind, body, addr, now):
        code_len = CODE_LEN if kind == JOIN else 0
        head = COOKIE_LEN + code_len + 1
        # (anything not proven to come from `addr` gets no more than it sent: no reflection to a forged address)
        if len(body) < head or not self.cookie_ok(body[:COOKIE_LEN], addr, now):
            return [(addr, message(COOKIE, self.cookie(addr, int(now // COOKIE_SECONDS))))] if len(body) >= COOKIE_LEN else []
        id_len = body[head - 1]
        game_id = body[head:head + id_len]
        if not 0 < id_len <= MAX_GAME_ID or len(body) != head + id_len:
            return [(addr, message(ERROR, bytes([BAD])))]

        def error(reason):
            return [(addr, message(ERROR, bytes([reason])))]

        existing = self.find(addr)
        if existing:
            room, member = existing
            asked = body[COOKIE_LEN:COOKIE_LEN + code_len].decode("ascii", "replace").upper()
            again = room.game_id == game_id and (member.slot == 0 if kind == HOST else asked == room.code and member.slot != 0)
            if again:  # (the answer was lost and the request sent again)
                member.seen = now
                out = [(addr, self.welcome(room, member))]
                if member.slot:
                    out.append((addr, self.peer(room.members[0], JOINED)))
                return out
        if not self.allowed(addr, now):
            return error(BUSY)
        out = []
        if kind == HOST:
            mine = sum(1 for r in self.rooms.values() if address_key(r.members[0].addr) == address_key(addr))
            if len(self.rooms) >= self.max_rooms or mine >= ROOMS_PER_ADDRESS:
                return error(BUSY)
            if existing:
                out += self.remove(*existing)
            code = None
            while code is None or code in self.rooms:
                code = "".join(secrets.choice(CODE_ALPHABET) for _ in range(CODE_LEN))
            room = self.rooms[code] = Room(code, game_id, now)
            slot = 0
        else:
            code = body[COOKIE_LEN:COOKIE_LEN + CODE_LEN].decode("ascii", "replace").upper()
            room = self.rooms.get(code)
            if room is None:
                return error(NO_ROOM)
            if room.game_id != game_id:  # (lockstep needs the same build and ROM on every side)
                return error(MISMATCH)
            slot = next((s for s in range(1, MAX_PLAYERS) if s not in room.members), None)
            if slot is None:
                return error(FULL)
            if existing:
                out += self.remove(*existing)
                if room.code not in self.rooms:
                    return out + error(NO_ROOM)
        member = room.members[slot] = Member(addr, slot, now)
        self.tokens[member.token] = (room, member)
        out.append((addr, self.welcome(room, member)))
        if slot:
            host = room.members[0]
            out.append((addr, self.peer(host, JOINED)))
            out.append((host.addr, self.peer(member, JOINED)))
        return out

    def member_message(self, kind, body, addr, now):
        found = self.tokens.get(body[:TOKEN_LEN])
        if not found or found[1].addr != addr:
            return [(addr, message(ERROR, bytes([GONE])))] if len(body) >= TOKEN_LEN else []
        room, member = found
        member.seen = now
        if kind == LEAVE:
            return self.remove(room, member)
        if kind == KEEP:
            return [(addr, message(KEEP))]
        if len(body) < TOKEN_LEN + 1 or len(body) - TOKEN_LEN - 1 > MAX_PAYLOAD:
            return []
        to, payload = body[TOKEN_LEN], body[TOKEN_LEN + 1:]
        # A star: guests talk to the host only (the host's game is the authority and orders the input).
        target = room.members.get(to) if to != member.slot and (member.slot == 0 or to == 0) else None
        if target is None or not room.spend(len(payload), now):
            return []
        return [(target.addr, message(FORWARD, bytes([member.slot]), payload))]

    def expire(self, now):
        out = []
        for code in list(self.rooms):
            room = self.rooms.get(code)
            for member in list(room.members.values()):
                if member.slot in room.members and now - member.seen > MEMBER_SECONDS:
                    out += self.remove(room, member)
        return out


def serve(args):
    family = socket.AF_INET6 if ":" in args.bind else socket.AF_INET
    sock = socket.socket(family, socket.SOCK_DGRAM)
    sock.bind((args.bind, args.port))
    relay = Relay(args.max_rooms)
    print(f"listening on {sock.getsockname()[1]}", flush=True)
    next_expiry = time.monotonic() + 1
    while True:
        out = []
        if select.select([sock], [], [], 1.0)[0]:
            try:
                data, addr = sock.recvfrom(2048)
                out = relay.handle(data, addr[:2], time.monotonic())
            except OSError as error:  # (an ICMP answer to an earlier send, on some systems)
                print(f"receive: {error}", file=sys.stderr, flush=True)
        if time.monotonic() >= next_expiry:
            next_expiry = time.monotonic() + 1
            out += relay.expire(time.monotonic())
        for addr, data in out:
            try:
                sock.sendto(data, addr)
            except OSError as error:
                print(f"send: {error}", file=sys.stderr, flush=True)


def main():
    parser = argparse.ArgumentParser(description="SkyPC co-op relay")
    sub = parser.add_subparsers(dest="command", required=True)
    s = sub.add_parser("serve")
    s.add_argument("--port", type=int, required=True)
    s.add_argument("--bind", default="127.0.0.1")
    s.add_argument("--max-rooms", type=int, default=MAX_ROOMS)
    args = parser.parse_args()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))  # (in a container the service is process 1: no default action)
    try:
        serve(args)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
