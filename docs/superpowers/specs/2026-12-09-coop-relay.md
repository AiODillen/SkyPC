# Co-op relay: protocol (2026-12-09)

Removed 2026-12-16 (never deployed): the game uses `server-rs/` (`online-wire.md`; `docs/COOP.md` "Online play"). Kept as history.

Status: **server built and tested (`server/skypc_relay.py`, `server/test_relay.py`); the game's client is `game/src/netplay_session.cpp` (relayed only, no hole punching yet), not deployed.**
It is the "one small service" of `docs/COOP.md`, Network: room codes (rendezvous) and a UDP relay fallback. It forwards
packets only. Lines marked **(call)** were decided by the writer while the owner was away, not by the owner.

## Wire format

Every datagram is `SKR1`, one type byte, then the body. Integers are in network byte order.

| Type | From | Body |
|---|---|---|
| 1 HELLO | client | zero padding to at least 32 bytes in all |
| 2 HOST | client | cookie 16, id length 1, game id 1-64 |
| 3 JOIN | client | cookie 16, room code 6, id length 1, game id |
| 4 DATA | client | token 8, to slot 1, payload up to 1200 |
| 5 KEEP | client | token 8 (answered with type 5, empty) |
| 6 LEAVE | client | token 8 |
| 0x81 COOKIE | relay | cookie 16 |
| 0x82 ROOM | relay | room code 6, token 8, your slot 1 |
| 0x83 PEER | relay | slot 1, state 1 (1 joined, 0 left), address length 1, address (text), port 2 |
| 0x84 FORWARD | relay | from slot 1, payload |
| 0x8F ERROR | relay | 1 bad request, 2 no such room, 3 full, 4 other build, 5 busy, 6 token unknown |

## A session

1. HELLO, get a cookie. It proves the client receives at the address it sends from; it lasts 60-120 s. A HOST or JOIN
   with a stale cookie is answered with a new one.
2. The host sends HOST and gets a room code (6 characters, no 0/O/1/I) and slot 0. A guest sends JOIN with the code and
   gets slot 1-3. Both sides get PEER with the other's public address.
3. The client first tries to reach the peer directly at that address (hole punching). If that fails it wraps its packets
   in DATA; the other side receives FORWARD. **(call)** The relay does not know which of the two a pair uses.
4. Send KEEP every 10 s when nothing else is sent. A member silent for 30 s has left; when the host leaves, the room
   closes. After a relay restart, DATA and KEEP are answered with ERROR 6: host or join again.

Datagrams can be lost: HOST and JOIN may be sent again and give the same seat. Order and reliability are the client's
transport's business (`docs/COOP.md` names ENet or SDL3_net).

## Choices

- Game id: an opaque string, to be the build id and ROM CRC32; a different one is refused (lockstep needs the same code).
  The peers still compare it themselves. **(call)**
- Star: guests send to the host only; the host's game orders all input. **(call)**
- Four players per room (owner, 2026-12-09).
- Peers learn each other's IP address: direct play needs it. The settings screen that offers online co-op has to say so. **(call)** (Superseded: online play is relay only, `2026-12-11-online-server-design.md`.)
- No encryption in the relay protocol. The payload (inputs, and the host's save at the start) travels in the clear unless
  the client's transport encrypts it; decide that with the client. **(call)**
- Python, standard library, one thread: 4 players at 60 packets a second each is far below what it can carry. **(call)**

## Limits

200 rooms (`--max-rooms`), 4 hosted per address, 20 HOST/JOIN a minute per address (IPv6: per /64), 256 KiB/s per room
with a 512 KiB burst for the save at the start; over it, packets are dropped. To an address that has not shown a cookie
or token the relay never sends more than it received.
