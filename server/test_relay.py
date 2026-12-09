#!/usr/bin/env python3
"""Tests of the co-op relay: the protocol on the Relay object with a made-up clock, then the real service over UDP."""
import os
import socket
import struct
import subprocess
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import skypc_relay as r  # noqa: E402

ID = b"v1:abcdef12"


def addr(n, port=5000):
    return (f"10.0.0.{n}", port)


def hello():
    return r.message(r.HELLO, bytes(r.HELLO_MIN - 5))


def host_message(cookie, game_id=ID):
    return r.message(r.HOST, cookie, bytes([len(game_id)]), game_id)


def join_message(cookie, code, game_id=ID):
    return r.message(r.JOIN, cookie, code.encode(), bytes([len(game_id)]), game_id)


def kinds(out):
    return [(a, d[4]) for a, d in out]


class Player:
    def __init__(self, relay, n, now=1000.0):
        self.relay, self.addr = relay, addr(n)
        self.cookie = relay.handle(hello(), self.addr, now)[0][1][5:]
        self.token = self.code = self.slot = None

    def take(self, out):
        for a, d in out:
            if a == self.addr and d[4] == r.ROOM:
                self.code, self.token, self.slot = d[5:11].decode(), d[11:19], d[19]
        return out

    def host(self, now=1000.0, game_id=ID):
        return self.take(self.relay.handle(host_message(self.cookie, game_id), self.addr, now))

    def join(self, code, now=1000.0, game_id=ID):
        return self.take(self.relay.handle(join_message(self.cookie, code, game_id), self.addr, now))

    def send(self, to, payload, now=1000.0):
        return self.relay.handle(r.message(r.DATA, self.token, bytes([to]), payload), self.addr, now)


def room_of(n, now=1000.0):
    relay = r.Relay()
    players = [Player(relay, i + 1, now) for i in range(n)]
    players[0].host(now)
    for p in players[1:]:
        p.join(players[0].code, now)
    return relay, players


def reason(out):
    return [d[5] for _, d in out if d[4] == r.ERROR]


class Protocol(unittest.TestCase):
    def test_hello_gives_a_smaller_cookie(self):
        relay = r.Relay()
        out = relay.handle(hello(), addr(1), 0)
        self.assertEqual(kinds(out), [(addr(1), r.COOKIE)])
        self.assertLess(len(out[0][1]), len(hello()))
        self.assertEqual(relay.handle(r.message(r.HELLO), addr(1), 0), [])

    def test_rubbish_is_ignored(self):
        relay = r.Relay()
        for data in (b"", b"SKR1", b"nope" * 20, r.message(99, b"x" * 40), r.message(r.HOST), r.message(r.DATA)):
            self.assertEqual(relay.handle(data, addr(1), 0), [], data)

    def test_nothing_larger_than_the_request_goes_to_an_unproven_address(self):
        relay = r.Relay()
        for data in (host_message(bytes(16)), join_message(bytes(16), "ABCDEF"), r.message(r.DATA, bytes(8), b"\0x")):
            for a, answer in relay.handle(data, addr(9), 0):
                self.assertLessEqual(len(answer), len(data))
        self.assertEqual(relay.rooms, {})

    def test_a_cookie_of_another_address_or_an_old_one_is_not_taken(self):
        relay = r.Relay()
        mine = Player(relay, 1, 0)
        self.assertEqual(kinds(relay.handle(host_message(mine.cookie), addr(2), 0)), [(addr(2), r.COOKIE)])
        self.assertEqual(kinds(mine.host(3 * r.COOKIE_SECONDS)), [(addr(1), r.COOKIE)])
        self.assertEqual(relay.rooms, {})

    def test_host_and_join(self):
        relay, (host, guest) = room_of(2)
        self.assertEqual((host.slot, guest.slot), (0, 1))
        self.assertEqual(len(host.code), r.CODE_LEN)
        self.assertTrue(set(host.code) <= set(r.CODE_ALPHABET))

    def test_each_side_learns_the_others_address(self):
        relay = r.Relay()
        host, guest = Player(relay, 1), Player(relay, 2)
        host.host()
        out = guest.join(host.code)
        peers = {a: d for a, d in out if d[4] == r.PEER}
        for to, other in ((host.addr, guest), (guest.addr, host)):
            d = peers[to]
            ip = d[8:8 + d[7]].decode()
            self.assertEqual((d[5], d[6], ip, struct.unpack("!H", d[-2:])[0]),
                             (other.slot, r.JOINED, other.addr[0], other.addr[1]))

    def test_a_request_sent_again_gets_the_same_seat(self):
        relay, (host, guest) = room_of(2)
        code, token = host.code, guest.token
        host.host()
        guest.join(code)
        self.assertEqual((host.code, guest.token, len(relay.rooms), len(relay.rooms[code].members)), (code, token, 1, 2))

    def test_codes_may_be_typed_in_lower_case(self):
        relay = r.Relay()
        host, guest = Player(relay, 1), Player(relay, 2)
        host.host()
        guest.join(host.code.lower())
        self.assertEqual(guest.slot, 1)

    def test_four_players_and_no_fifth(self):
        relay, players = room_of(4)
        self.assertEqual([p.slot for p in players], [0, 1, 2, 3])
        self.assertEqual(reason(Player(relay, 5).join(players[0].code)), [r.FULL])

    def test_wrong_code_and_other_build(self):
        relay, (host,) = room_of(1)
        other = Player(relay, 2)
        self.assertEqual(reason(other.join("222222" if host.code != "222222" else "333333")), [r.NO_ROOM])
        self.assertEqual(reason(other.join(host.code, game_id=b"v2:abcdef12")), [r.MISMATCH])

    def test_bad_game_id(self):
        relay = r.Relay()
        p = Player(relay, 1)
        self.assertEqual(reason(p.host(game_id=b"")), [r.BAD])
        self.assertEqual(reason(p.host(game_id=b"x" * 65)), [r.BAD])

    def test_data_goes_through_unchanged(self):
        relay, (host, guest) = room_of(2)
        payload = bytes(range(256))
        self.assertEqual(guest.send(0, payload), [(host.addr, r.message(r.FORWARD, b"\x01", payload))])
        self.assertEqual(host.send(1, b"hi"), [(guest.addr, r.message(r.FORWARD, b"\x00", b"hi"))])

    def test_guests_talk_to_the_host_only(self):
        relay, (host, one, two) = room_of(3)
        self.assertEqual(one.send(2, b"x"), [])
        self.assertEqual(one.send(1, b"x"), [])
        self.assertEqual(host.send(3, b"x"), [])

    def test_a_token_works_from_its_own_address_only(self):
        relay, (host, guest) = room_of(2)
        out = relay.handle(r.message(r.DATA, guest.token, b"\0x"), addr(7), 1000)
        self.assertEqual((reason(out), len(out)), ([r.GONE], 1))

    def test_too_large_a_payload_is_dropped(self):
        relay, (host, guest) = room_of(2)
        self.assertEqual(len(guest.send(0, bytes(r.MAX_PAYLOAD))), 1)
        self.assertEqual(guest.send(0, bytes(r.MAX_PAYLOAD + 1)), [])

    def test_a_room_has_a_byte_budget(self):
        relay, (host, guest) = room_of(2)
        fits = r.ROOM_BURST // r.MAX_PAYLOAD
        sent = sum(len(guest.send(0, bytes(r.MAX_PAYLOAD))) for _ in range(fits + 10))
        self.assertEqual(sent, fits)
        self.assertEqual(len(guest.send(0, bytes(r.MAX_PAYLOAD), 1001.0)), 1)

    def test_a_guest_leaving_is_told_and_its_seat_is_free(self):
        relay, (host, guest) = room_of(2)
        out = relay.handle(r.message(r.LEAVE, guest.token), guest.addr, 1000)
        self.assertEqual(kinds(out), [(host.addr, r.PEER)])
        self.assertEqual(out[0][1][5:7], bytes([1, r.LEFT]))
        again = Player(relay, 3)
        again.join(host.code)
        self.assertEqual(again.slot, 1)

    def test_the_host_leaving_closes_the_room(self):
        relay, (host, one, two) = room_of(3)
        out = relay.handle(r.message(r.LEAVE, host.token), host.addr, 1000)
        self.assertEqual(sorted(kinds(out)), sorted([(one.addr, r.PEER), (two.addr, r.PEER)]))
        self.assertEqual((relay.rooms, relay.tokens), ({}, {}))

    def test_silent_members_expire(self):
        relay, (host, guest) = room_of(2)
        relay.handle(r.message(r.KEEP, host.token), host.addr, 1000 + r.MEMBER_SECONDS)
        self.assertEqual(kinds(relay.expire(1001 + r.MEMBER_SECONDS)), [(host.addr, r.PEER)])
        self.assertEqual(list(relay.rooms[host.code].members), [0])
        relay.expire(1000 + 3 * r.MEMBER_SECONDS)
        self.assertEqual((relay.rooms, relay.tokens), ({}, {}))

    def test_everyone_silent_at_once(self):
        relay, players = room_of(4)
        relay.expire(5000)
        self.assertEqual((relay.rooms, relay.tokens), ({}, {}))

    def test_attempts_are_limited_per_address(self):
        relay = r.Relay()
        p = Player(relay, 1)
        got = [reason(p.join("222222")) for _ in range(r.TRIES_PER_MINUTE + 1)]
        self.assertEqual((got[-2], got[-1]), ([r.NO_ROOM], [r.BUSY]))
        p.cookie = relay.handle(hello(), p.addr, 1061)[0][1][5:]
        self.assertEqual(reason(p.join("222222", 1061)), [r.NO_ROOM])

    def test_room_limits(self):
        relay = r.Relay(max_rooms=r.ROOMS_PER_ADDRESS + 1)
        for port in range(r.ROOMS_PER_ADDRESS):
            p = Player(relay, 1)
            p.addr = addr(1, 6000 + port)
            p.cookie = relay.handle(hello(), p.addr, 1000)[0][1][5:]
            p.host()
        self.assertEqual(len(relay.rooms), r.ROOMS_PER_ADDRESS)
        self.assertEqual(reason(Player(relay, 1).host()), [r.BUSY])
        Player(relay, 2).host()
        self.assertEqual(reason(Player(relay, 3).host()), [r.BUSY])

    def test_hosting_while_in_a_room_leaves_it(self):
        relay, (host, guest) = room_of(2)
        out = guest.host()
        self.assertIn((host.addr, r.PEER), kinds(out))
        self.assertEqual((len(relay.rooms), guest.slot), (2, 0))

    def test_ipv6_counts_by_the_64(self):
        self.assertEqual(r.address_key(("2001:db8::1", 1)), r.address_key(("2001:db8::ffff:2", 2)))
        self.assertEqual(r.address_key(("::ffff:10.0.0.1", 1)), "10.0.0.1")


class Service(unittest.TestCase):
    def test_two_sockets_through_the_real_service(self):
        server = subprocess.Popen([sys.executable, "-u", os.path.join(os.path.dirname(os.path.abspath(__file__)), "skypc_relay.py"),
                                   "serve", "--port", "0"], stdout=subprocess.PIPE, text=True)
        socks = []
        try:
            target = ("127.0.0.1", int(server.stdout.readline().split()[-1]))
            for _ in range(2):
                s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                s.settimeout(5)
                s.bind(("127.0.0.1", 0))
                socks.append(s)

            def ask(s, data):
                s.sendto(data, target)
                return s.recvfrom(2048)[0]

            host, guest = socks
            cookies = [ask(s, hello())[5:] for s in socks]
            room = ask(host, host_message(cookies[0]))
            code, host_token = room[5:11].decode(), room[11:19]
            room = ask(guest, join_message(cookies[1], code))
            guest_token = room[11:19]
            self.assertEqual(guest.recvfrom(2048)[0][4], r.PEER)
            self.assertEqual(host.recvfrom(2048)[0][4], r.PEER)
            guest.sendto(r.message(r.DATA, guest_token, b"\0input"), target)
            self.assertEqual(host.recvfrom(2048)[0], r.message(r.FORWARD, b"\1input"))
            host.sendto(r.message(r.DATA, host_token, b"\1state"), target)
            self.assertEqual(guest.recvfrom(2048)[0], r.message(r.FORWARD, b"\0state"))
        finally:
            for s in socks:
                s.close()
            server.kill()
            server.wait()
            server.stdout.close()


if __name__ == "__main__":
    unittest.main()
