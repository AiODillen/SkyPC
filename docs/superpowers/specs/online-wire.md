# SkyPC online: wire protocol (version 1)

This is the **normative client-facing document** of the SkyPC online server (`server-rs/`): the HTTP API, the UDP relay,
and the end-to-end encryption the clients run between them. The game client is written against this document; the Rust
test client (`server-rs/tests/testclient/mod.rs`) implements all of it and is the executable reference. The test
`wire_doc_vectors_match_implementation` (`server-rs/tests/client.rs`) checks every test vector in the last section
against the server code, so the vectors here cannot drift. Where the module docs in `server-rs/src` and this document
disagree, the code and its tests win and this document is a bug.

Conventions: "hex" is lowercase hexadecimal. `u64be` is an unsigned 64-bit integer, big-endian. `||` is byte
concatenation. All integers on the relay wire are big-endian. Times are milliseconds since the Unix epoch unless the
name ends in `_s`. Every limit below is the default of the server's config (`server-rs/src/config.rs`); an operator can
change it.

Contents:

1. [Identity and keys](#1-identity-and-keys)
2. [HTTP API](#2-http-api)
3. [UDP relay](#3-udp-relay)
4. [Resume after a server restart](#4-resume-after-a-server-restart)
5. [Server drain (restart)](#5-server-drain-restart)
6. [End-to-end encryption between clients](#6-end-to-end-encryption-between-clients)
7. [Client timing rules](#7-client-timing-rules)
8. [Test vectors](#8-test-vectors)

---

## 1. Identity and keys

- A player is an **Ed25519 key pair** (RFC 8032), made by the client and kept in its key file. The 32-byte public key is
  the identity; the server never sees the secret key.
- **Key id** = the first 8 bytes of SHA-256(public key). It names the key in signed requests.
- **Key hash** = SHA-256(public key), 32 bytes. Tickets, room members and relay PEER messages carry it instead of the key.
- **Tag** = `Name#1234`: the display name and a four-digit number the server assigns. Clients **pin the Ed25519 key per
  tag** on first contact and warn when it changes (the server could otherwise swap keys).
- The server verifies every signature with `verify_strict` (no small-order keys, canonical signatures only). Clients
  should do the same.

## 2. HTTP API

### 2.1 Transport

- HTTPS through the operator's reverse proxy; the server itself speaks plain HTTP/1.1 (no HTTP/2, no upgrade).
- Request and response bodies are JSON (`Content-Type: application/json`), UTF-8. Unknown fields in a request body are
  refused (`400 invalid`).
- Body limit: 64 KiB (`413 too_large`).
- The headers must arrive within 10 s; a request is answered within 15 s (`408 {"error":"timeout"}`), except
  `GET /v1/events`, which gets `events_wait_max_s + 10` = 35 s.
- At most 8192 connections; more are closed at accept. Clients reuse one keep-alive connection.

### 2.2 Signed requests

Every route except `GET /v1/register/challenge` is signed by the player's key (`POST /v1/register` by the key being
registered: proof of possession). Four headers, each exactly once:

| Header | Value |
| --- | --- |
| `X-Skypc-Key-Id` | key id, 16 hex chars |
| `X-Skypc-Ts` | the client's time, ms, decimal digits only |
| `X-Skypc-Nonce` | 16 random bytes, 32 hex chars; never reuse one |
| `X-Skypc-Sig` | Ed25519 signature over the canonical bytes below, 128 hex chars |

The signed bytes ("canonical string") are binary:

```text
"SKYPC-REQ\0"                      (10 bytes, the domain)
|| 0x01                            (version)
|| u64be(len) || audience          (the server's public host name, e.g. "online.skypc.example")
|| u64be(len) || method            (upper case: "GET", "POST", "DELETE")
|| u64be(len) || path_and_query    (exactly as sent on the request line, e.g. "/v1/events?wait=25")
|| SHA-256(body)                   (32 bytes; the body as sent, SHA-256 of nothing for no body)
|| u64be(ts_ms) || nonce (16) || key_id (8)
```

The audience is the host name the client connects to (the operator publishes it with the build). A byte-level example
with real keys is in [section 8](#8-test-vectors) (`http.*`).

Checks, in this order (a client sees only the first failure):

1. Per-address buckets (IPv4 address or IPv6 /64, plus a per-/48 bucket for IPv6): `429 rate_limited`.
2. Header syntax: `401 unauthorized`. Time: `ts` must be within 60 s (`clock_skew_s`) of the server's clock, else
   `401 clock`.
3. A declared `Content-Length` over the body limit: `413 too_large`. Then the source's allowance of unproven
   attempts (each request counts until its signature verifies; a few per second per address, more per /48 and /32
   while the server is busy): `429 rate_limited`.
4. Global verify bucket: `429 rate_limited` (also for an unknown key id). Key lookup and `verify_strict`: `401
   unauthorized` (an unknown key, a bad signature, a ban and a replayed nonce all answer the same). A body over the
   limit while reading: `413 too_large`. A client that gets `401 unauthorized` must not retry in a tight loop: its
   address would be limited.
5. Per-key bucket (`auth_key_per_s` 10/s, burst 40): `429 rate_limited`. Live nonces per key are capped (`429`).

**Clock correction.** Every error answer carries `X-Server-Time` (decimal ms) and `server_ms` in the body. On
`401 clock` **without** `Retry-After` the client sets `offset = X-Server-Time - local time`, adds it to every later
`ts`, and retries once with a new nonce.

**Warm-up after a server start.** For one skew (about 60 s) after every start, every signed request (`POST
/v1/register` included) answers `401 clock` **with** `Retry-After: <seconds>`. This is deliberate (the old process's
nonce memory is gone). The client waits `Retry-After` and retries; it does not change its clock offset.

### 2.3 Errors

Every error the API makes is `{"error": <code>, "server_ms": <ms>}` with an `X-Server-Time` header, with two
exceptions: `408` is `{"error": "timeout"}` without `server_ms` or the header (the request was cut off), and a path the
API does not have answers `404`, a method a path does not take `405`, both with an **empty body** (the router's
defaults). Clients treat any error without a JSON `error` as generic. Answers are deliberately generic: an unknown tag,
a block in either direction and a banned key all look the same. Do not try to tell them apart.

| Status | `error` | Meaning |
| --- | --- | --- |
| 400 | `invalid` | malformed body, query, id or tag |
| 400 | `invalid_name` | name refused (character set, deny list) |
| 401 | `unauthorized` | signature, unknown key, ban, replay |
| 401 | `clock` | timestamp outside the skew, or the start-up warm-up (`Retry-After`) |
| 403 | `pow` | registration challenge forged, expired, from another process, or wrong proof: fetch a new challenge |
| 404 | `not_found` | not there, not yours, blocked, banned, or not allowed: one answer for all |
| 408 | `timeout` | the request took longer than its limit (body `{"error": "timeout"}` only) |
| 409 | `conflict` | `register`: the key already has a tag, or another key has the same key id (first 8 bytes of its hash): make a new key |
| 409 | `name_full` | every number of that name is taken |
| 409 | `name_taken` | rename: name and number taken |
| 409 | `already_joined` | finder: you already hold a ticket or a place in that room |
| 409 | `full` | finder: no free slot |
| 409 | `busy` | finder: the listing's pending joins are at their cap |
| 409 | `limit` | your own cap (friends 200, requests sent 50, blocks 500, pending joins 4, rooms 2) |
| 409 | `no_room` | answering a join before `POST /v1/rooms` |
| 413 | `too_large` | body over 64 KiB |
| 426 | `upgrade_required` | the build is older than `min_build`; also `message` (readable) and `min_build` |
| 429 | `rate_limited` | a bucket is empty: back off (section 7) |
| 429 | `too_soon` | the key is younger than 30 minutes (friend requests, public listings, joining strangers), or a rename within 30 days |
| 503 | `unavailable` | a global cap or the store is busy: back off |

### 2.4 Registration and the account

| Route | Body | Answer |
| --- | --- | --- |
| `GET /v1/register/challenge` (not signed) | - | `200 {"server_ms", "difficulty", "mac"}` |
| `POST /v1/register` | `{"public_key": hex32, "name", "region": "eu"\|"us"\|"jp", "challenge": {..as received..}, "pow": u64}` | `200 {"tag": "Name#1234", "name", "number"}` |
| `POST /v1/me/rename` | `{"display_name", "region"}` | `200 {"tag"}`; once per 30 days |
| `DELETE /v1/me` | - | `204`: removes the account, friends, requests, blocks, the reports it made |

Proof of work: find `pow` (u64) such that `SHA-256(mac (32 bytes, from hex) || public key (32) || u64be(pow))` starts
with `difficulty` zero bits (16 normally, up to 24 under load). A challenge lives 5 minutes and only in the process that
made it (`403 pow` after a restart: fetch a new one). Per address: 1 registration per second, burst 5.

Names: EU/US allow ASCII letters and digits, `.`, `-`, `'`, single spaces and the game's Western accented letters; JP
names are ASCII only for now. Look-alike spellings share one number pool. A new key waits **30 minutes**
(`new_key_wait_s`) before it may send friend requests, publish public listings or join strangers' public listings.

### 2.5 Friends and blocks

All signed; `tag` is `Name#1234`.

| Route | Answer |
| --- | --- |
| `POST /v1/friends/request {tag}` | `200 {"status": "pending" \| "friends"}` (`friends` when the other side had asked you) |
| `POST /v1/friends/accept {tag}` | `200 {"ok": true}` |
| `POST /v1/friends/remove {tag}` | `200 {"ok": true}`, always; also cancels or declines a request |
| `POST /v1/friends/block {tag}` | `200 {"ok": true}`; removes friendship and requests; kicks from shared rooms |
| `POST /v1/friends/unblock {tag}` | `200 {"ok": true}`, always |
| `POST /v1/friends/requests/clear` | `200 {"cleared": n}` |
| `POST /v1/friends/hide {tag, hidden}` | `200 {"ok": true}`: appear offline to that friend only |
| `GET /v1/friends` | `200 [{"tag", "status", "last_seen_s", "dungeon"?}]` |
| `GET /v1/friends/requests` | `200 {"incoming": [tag], "outgoing": [tag]}` |

`status` is `"offline"`, `"online"`, `"in_town"`, `"in_dungeon"` (with `"dungeon": n`) or `"joinable"`. `request` and
`accept` answer `404 not_found` for every reason (unknown tag, your own, blocked either way, cooldown, full inbox).
A decline, removal, block or clear starts a 30-day cooldown for that sender. Buckets per key: requests 10/min, other
writes 30/min (burst 10), reads 60/min.

### 2.5a Reports

| Route | Body | Answer |
| --- | --- | --- |
| `POST /v1/reports` (signed) | `{"tag": "Name#1234", "reason": u8}` or `{"listing_id": hex32, "reason": u8}` | `200 {"ok": true}` |

Exactly one of `tag` and `listing_id`. Report a room member by the tag you know for the key hash the relay's PEER
message gave (2.7, "Guest key hash" and "Host key hash"); report an anonymous host (a listing without a tag) by its `listing_id`. `reason` is a preset: 1 harassment, 2 cheating, 3
inappropriate name, 4 spam, 5 other. There is no free text, address or chat content in a report: the server keeps the
reported key, your key, the codes (for a listing, its preset id) and the time for 30 days (also if the reported player
deletes their account; reports you made go with your own account). Every well-formed report answers the same `200`, and
costs one of your 20 reports a day, whether it was stored or not: unknown tag, unknown or expired listing, your own, a
banned player, a repeat about the same player within 30 days, a key younger than 30 minutes and a full table all look
alike. `400 invalid` is a malformed body, tag, id or reason, or both or neither of `tag` and `listing_id`; `429
rate_limited` is your own bucket (6/min, burst 3) or your daily cap. Three reports from established players (keys at least 3 days old; younger keys may make 5 report calls a day, older ones 20) hide
a listing for a day and flag it for a moderator; reports from younger keys are kept for the moderator but never hide anything; reports never ban. The menu should say so, and that deleting your account
does not lift a ban.

### 2.6 Presence and events

- `POST /v1/presence {"status": S, "hidden": bool}`, `S` = `"offline"`, `"online"`, `"town"`, `{"dungeon": 0..255}` or
  `"joinable"`: `200 {"ok": true}`. An entry lives 45 s after the last heartbeat; `"offline"` removes it at once.
  `hidden: true` is "appear offline" to everybody. Bucket: 12/min, burst 3.
- `GET /v1/events?wait=W` (`W` seconds, clamped to 1..25): `200 [event]` at once if events are queued, else after up
  to `W` seconds (`[]` on timeout). An event is delivered once. `400 invalid` for a non-numeric `wait`; `503
  unavailable` when the server holds its maximum of waiting polls.

Events (`type` field, snake case):

| `type` | Fields | When |
| --- | --- | --- |
| `friend_request` | `tag` | someone asked to be your friend |
| `friend_accepted` | `tag` | your request was accepted (or both asked) |
| `friend_online` | `tag` | a friend came online (at most once per 30 s per friend) |
| `join_request` | `id`, `tag`, `key_hash` (64 hex) | someone wants to join your listing: answer with `POST /v1/joins/{id}/answer`; `key_hash` is the asker's key hash (see "Guest key hash" in 2.7) |
| `join_accepted` | `id` (32 hex), `ticket` (32 hex), `host_key_hash` (64 hex), `tag` | the host accepted the request whose `pending_id` is `id` (a client takes the ticket only for a request of its own that is still waiting): redeem the ticket at the relay within 30 s; `host_key_hash` is the host's key hash (see "Host key hash" in 2.7); `tag` is the host's tag as registered, what the guest pins that key to (sent also when the listing did not show it) |
| `join_declined` | `id` | refused, lapsed, or the listing went away (one event for every reason) |
| `invite` | `room`, `tag` | a friend invites you: `POST /v1/rooms/{room}/invite/accept` |

Clients ignore unknown event types (new ones may be added). A queue holds 64 events (oldest dropped) for 5 minutes.

### 2.7 Party finder

With `min_build` above 0 every finder route needs `X-Skypc-Build: <number>` or `<number>-<hex>` (not signed; a
compatibility gate). Below the minimum, or missing: `426 upgrade_required` with `message` and `min_build`.

| Route | Body | Answer |
| --- | --- | --- |
| `POST /v1/listings` | `{preset, tags, place, slots, build, rom, show_tag, friends_only}` | `201 {"id", "expires_s": 60, "muted_until_ms"?}`; replaces your listing. `muted_until_ms` (ms, server clock) is present only while your own key is muted from public listings (reports from established players): strangers do not see your public listings, friends still do. Tell the player; the appeal is to contact the operator |
| `GET /v1/listings?build=&place=` | - | `200 [listing]`, at most 50, friends first |
| `DELETE /v1/listings/{id}` | - | `204`, always |
| `POST /v1/listings/{id}/heartbeat` | - | `200 {"ok": true, "free": n}`; `404` once it is gone |
| `POST /v1/listings/{id}/join` | - | `202 {"pending_id"}`; the host gets `join_request` |
| `POST /v1/joins/{pending_id}/answer` | `{accept}` | `200 {"ok": true}` (host only); the joiner gets `join_accepted` or `join_declined` |
| `POST /v1/rooms` | `{"listing_id"}` or `{"invite_tag"}` | `201 {"room", "ticket", "slot": 0}`: the host's own ticket (again for its live room); with `invite_tag` also `"tag"` and `"key_hash"` (the invitee's) |
| `POST /v1/rooms/{id}/invite` | `{tag}` | `200 {"ok": true, "tag", "key_hash"}` (the invitee's) |
| `POST /v1/rooms/{id}/invite/accept` | - | `200 {"room", "ticket", "slot", "host_key_hash"}` |

- `preset` indexes the server's preset phrase table, `tags` up to 3 distinct indices into its tag table (no free text;
  clients translate the tables, which only ever grow). `slots` is 1..3 guest slots. `rom` is
  `<eu|us|jp>-<SHA-1 of the .nds>`; an unknown dump is `400 invalid`.
- A listing in `GET`: `{"id", "preset", "tags", "place", "slots", "free", "build", "rom", "friends_only", "friend",
  "age_s", "tag"?}` (`tag` only with `show_tag`). Ids and tickets are 128-bit random values in hex.
- **Host key hash.** `host_key_hash` (exactly 64 lowercase hex digits; it is in every answer by which a guest learns it will
  join a room: the `join_accepted` event and the `invite/accept` answer; the host's own `POST /v1/rooms` answer has none) is
  the **key hash** of section 1, SHA-256 over the 32 raw bytes of the host's Ed25519 public key: the very value the relay
  announces for slot 0 in its PEER message (the server's `finder::key_hash`, the client's `key_hash_of`). The server
  takes it from the key it verified for the room's host account when the answer is made, never from a client. A
  guest **must** compare it with the key hash PEER announces for slot 0 (and with the pinned key of the host's tag, when
  there is a pin) and join the room only if they are equal; **the relay is not trusted for the host's identity**, only this
  answer is (it comes over the signed API, from the server that authenticated the account at registration), which is what
  makes a first join of an unpinned host safe against a relay that announces another key. The field is present in both
  answers or the answer is malformed: a client treats a missing or malformed `host_key_hash` as a bad response (no join).
  A host who deleted its account cannot answer, and its undelivered events are dropped (a queued `join_accepted`
  from it is never delivered); an invitation to its room answers `404 not_found`. The field is never sent for a room that
  no longer has a host; the hash stays valid for the key it names, so it needs no refresh while the guest joins.
  Examples: `{"type":"join_accepted","ticket":"9f0c…(32 hex)","host_key_hash":"7a1d…(64 hex)","tag":"Mew#0042"}` and `{"room":"…","ticket":"…","slot":2,"host_key_hash":"7a1d…"}`.
- **Guest key hash.** The relay's PEER message names a guest by its key hash only; the host learns which tag that is from
  this API. `key_hash` (exactly 64 lowercase hex digits, never all zero) is in the answers by which a host learns who may
  join its room: the `join_request` event (the asker's, to the listing's host alone; so a listing host learns an asker's
  `key_hash` even if it then declines) and the answers of a successful invitation, `POST /v1/rooms {invite_tag}` and `POST
  /v1/rooms/{id}/invite` (the invitee's: the caller's own room and an unblocked friend; no error carries it). It is the
  **key hash** of section 1 over the key the server verified, never a value from a client. The two invite answers also
  carry `tag`, the invitee's tag **as registered**: tags resolve by look-alike spelling, so a client names the invitee
  with this `tag`, never with what was typed (pins are kept per exact tag string). The host keeps the pairs `key_hash` ->
  tag of the requests it accepts and the invitations it sends, and takes the tag of a PEER from them: a PEER whose hash it
  cannot name gets no SESS. A client treats a missing or malformed `tag` or `key_hash` as a bad response (so a server
  that sends these fields must be deployed before a client that requires them). The `invite` event carries no key hash.
- Consent: a join request reserves nothing; only the host's accept makes a **ticket**: single use, bound to the joiner's
  key hash, valid 30 s, holding one slot. The host must have made the room (`POST /v1/rooms`) before accepting. An
  "auto-accept" setting is the client's: it answers every request itself.
- **Host = slot 0.** Guests get slots 1..3. **At most 4 players** per room (`relay_players_per_room`).
- Rooms live 120 s after the last relay activity and outlive their listing; a host who publishes again gets its live
  room back (also a room resumed after a restart, section 4). Per key 2 rooms (1 while the key is younger than 30
  minutes), per address 4.

## 3. UDP relay

The relay's address and port are published with the build (not behind the proxy). Every datagram is at most 1200 bytes
and starts with `version u8 = 0x01` (offset 0) and `type u8` (offset 1). Lengths are exact (DATA and DELIVER are at least
their overhead). A datagram with a wrong length, version, type, padding or a counter at or above 2^40 is dropped without
an answer.

### 3.1 Client to relay

| Type | Name | Fields (offset: length) | Total |
| --- | --- | --- | --- |
| 0x01 | HELLO | 2: zero 62 | 64 |
| 0x03 | JOIN | 2: cookie 16; 18: ticket 16; 34: Ed25519 key 32; 66: X25519 eph 32; 98: Ed25519 sig 64; 162: zero 86 | 248 |
| 0x12 | RESUME | 2: cookie 16; 18: credential 48; 66: Ed25519 key 32; 98: X25519 eph 32; 130: Ed25519 sig 64; 194: roster 100; 294: kicked 257 | 551 |
| 0x06 | DATA | 2: conn 16; 18: counter u64; 26: to u8; 27: body n; 27+n: mac 16 | 43 + n (n <= 1157) |
| 0x08 | KEEP | 2: conn 16; 18: counter u64; 26: mac 16 | 42 |
| 0x0A | LEAVE | 2: conn 16; 18: counter u64; 26: mac 16 | 42 |
| 0x0B | KICK | 2: conn 16; 18: counter u64; 26: slot u8; 27: mac 16 | 43 |
| 0x10 | TRANSFER | 2: conn 16; 18: counter u64; 26: mac 16 | 42 |
| 0x0F | REBIND | 2: conn 16; 18: counter u64; 26: cookie 16; 42: mac 16 | 58 |

Member messages (DATA, KEEP, LEAVE, KICK, TRANSFER, REBIND): the last 16 bytes are
`HMAC-SHA256(up key, every byte before them)` truncated to 16 bytes (the DATA body included).

### 3.2 Relay to client

| Type | Name | Fields | Total | Authenticated |
| --- | --- | --- | --- | --- |
| 0x02 | COOKIE | 2: cookie 16 | 18 | no |
| 0x05 | REFUSED | - | 2 | no |
| 0x04 | WELCOME | 2: conn 16; 18: slot u8; 19: relay X25519 eph 32; 51: mac 16 | 67 | down key over 0..51 (key confirmation) |
| 0x07 | DELIVER | 2: relay counter u64; 10: from slot u8; 11: sender counter u64; 19: body n; 19+n: mac 16 | 35 + n | sealed |
| 0x09 | KEEP_ACK | 2: relay counter u64; 10: mac 16 | 26 | sealed |
| 0x0C | PEER | 2: relay counter u64; 10: slot u8; 11: event u8; 12: key hash 32; 44: mac 16 | 60 | sealed |
| 0x0E | GONE | 2: relay counter u64; 10: reason u8; 11: mac 16 | 27 | sealed |
| 0x11 | REBOUND | 2: relay counter u64; 10: conn 16; 26: mac 16 | 42 | sealed |
| 0x13 | CREDENTIAL | 2: relay counter u64; 10: credential 48; 58: roster 100; 158: mac 16 | 174 | sealed |
| 0x14 | DRAIN | 2: relay counter u64; 10: seconds u16; 12: mac 16 | 28 | sealed |

PEER events: 1 joined, 2 left, 3 kicked (host, block or ban), 4 idle, 5 replaced (same key joined again).
GONE reasons: 2 left, 3 kicked, 4 idle, 5 replaced, 6 closed (host left, room closed or lapsed), **7 restart** (the
relay is stopping: resume, section 4).

**Sealed** = the last 16 bytes are `HMAC-SHA256(down key, every byte before them)` truncated to 16. The client checks
a sealed message in this order and **acts on nothing before all three pass**: exact length for the type, MAC (constant
time), then the relay counter (replay window, 3.5). This applies to every sealed type, in particular GONE (never end a
session on an unchecked GONE), REBOUND (never move on an unchecked one), PEER and CREDENTIAL. COOKIE and REFUSED are
unauthenticated by design (there is no session yet): **REFUSED is a hint only**, never the end of a session.

### 3.3 Keys

- **JOIN signature**: Ed25519 by the key the ticket is bound to, over
  `"SKYPC-RELAY\0" || 0x01 || 0x03 || cookie || ticket || client_eph` (the key itself is not in the signed bytes).
- **RESUME signature**: over `"SKYPC-RELAY\0" || 0x01 || 0x12 || cookie || credential || client_eph || roster || kicked`.
- **X25519** (RFC 7748, scalars clamped): `s = X25519(own eph secret, other eph public)`. A fresh ephemeral key per
  handshake. An all-zero `s` is refused.
- **KDF** (HKDF-SHA256 with one output block):
  - `prk = HMAC-SHA256(key = "SKYPC-RELAY-KDF\0", s)`
  - `key(label) = HMAC-SHA256(prk, 0x01 || cookie || ticket || client_eph || relay_eph || conn || slot || label)`
    (the leading 0x01 is the version byte)
  - **up key** = label 0x01 (the client's MACs); **down key** = label 0x02 (WELCOME and every sealed message).
  - For a RESUME, `ticket` is the credential's MAC (its last 16 bytes).
- **The relay has no long-term key.** A client cannot authenticate the relay: an on-path attacker can answer the
  handshake itself. The MACs protect a session against third parties that did not see the handshake (forged GONE, KICK,
  junk), not against a man in the middle. Game data stays safe either way through the end-to-end AEAD (section 6).

### 3.4 Handshake (client behaviour)

1. **HELLO.** Send HELLO; wait for COOKIE from the relay's address. No answer: send again after 250 ms, 500 ms, 1 s,
   2 s, 4 s (5 tries), then report "relay unreachable". A cookie is bound to your address and port and lives 60 to
   120 s; a relay restart voids all cookies (send HELLO again).
2. **JOIN.** Send JOIN with the cookie and the ticket, signed with your identity key, a fresh ephemeral X25519 key.
   Wait up to 2 s for WELCOME. Accept WELCOME only after X25519 with the relay's ephemeral key, deriving both keys and
   checking its MAC under the down key (constant time). A WELCOME that fails the check is ignored (keep waiting): it is
   forged or blind.
3. **Tickets are single use.** A JOIN whose WELCOME was lost has already spent the ticket: **sending the same JOIN
   again gets REFUSED.** On a lost or forged WELCOME (no valid WELCOME within 2 s) or on REFUSED the client starts over:
   HELLO for a fresh cookie, then a **new ticket** from the finder (the host: `POST /v1/rooms` again gives a new host
   ticket for its live room; a guest asks to join again), then JOIN.
4. WELCOME gives the connection id and your slot. PEER(joined) messages for the other members follow (they can arrive
   before or after WELCOME; keep early ones until WELCOME is accepted). The relay checks the ticket's key hash; the
   client checks each PEER key hash against the key it pinned for that tag.

Refusals: REFUSED (2 bytes) answers a JOIN/RESUME/REBIND that passed the cookie and the rate limits and then failed for
any reason (signature, ticket, caps, room gone, credential, drain). Anything else wrong is dropped silently: malformed,
a cookie not valid for the source, over the per-source or global limits.

### 3.5 Counters and replay

- Client counters start at 1 and count every member message of the connection (one space for all types).
- The relay accepts each counter once: fewer than 1024 below the highest seen (a 1024-wide window counting the highest)
  and at most 2^20 above it (also for the first packet). Clients send counters in order.
- The relay's counter for sealed messages to a connection also starts at 1; the client applies the same window.
- Counters must stay below 2^40; a session that gets near reconnects (new connection, counters from 1).
- REBIND keeps the connection, its keys and both counters.

### 3.6 Routing and operations

- **DATA**: a guest may only send `to = 0` (the host); the host sends to one guest slot or `to = 0xFF` (all guests).
  Host `to = 0`, guest to guest and empty slots are dropped. The relay delivers the body unchanged as DELIVER with the
  sender's slot and DATA counter. Topology is a **star** through the host.
- **KEEP**: when you have sent nothing else for about **10 s**, send KEEP (the relay drops a member after **30 s**
  without an accepted message: GONE(idle)). KEEP_ACK proves the path is alive.
- **LEAVE**: you get GONE(left), the others PEER(left). The host leaving closes the room: everyone gets GONE(closed).
- **KICK** (host only; slot 0 and empty slots are ignored): the guest gets GONE(kicked) and may not come back to that
  room.
- **TRANSFER** (host only): announces a save transfer; unlocks a one-time 512 KiB reserve, at most once per 30 s.
- **REBIND** (your address changed, e.g. NAT rebinding): HELLO from the new address for its cookie, then REBIND with that
  cookie, MAC'd under the old up key, from the new address. A sealed REBOUND (same conn) confirms; REFUSED means keep the
  old path or reconnect.
- **Rejoin**: a new JOIN of the same key replaces its old connection; the others see PEER(replaced) then PEER(joined).
- **Budgets**: 32 KiB/s per room (64 KiB bucket), a member's share 60 % while others are active, 200 packets/s per
  connection. Over budget is dropped silently. Real game traffic is a few KiB/s.
- No message carries an address. Control messages carry slots and key hashes only.

### 3.7 No amplification

An unproven address only ever gets COOKIE (18 <= HELLO 64) or REFUSED (2). The largest answer to a JOIN or RESUME
(WELCOME 67 + three PEERs 180 = 247) fits in the JOIN (248) and the RESUME (551). Answers to member messages are
smaller than the message, except CREDENTIAL (174), which only goes to a member that proved its session (MAC and source
address) at most once per refresh.

## 4. Resume after a server restart

While connected, every member holds a **resume credential**: the relay sends a sealed CREDENTIAL with its answer to the
first member message it takes from a new connection, again every 5 minutes, at the drain, and (for the host) after
every change of the room's members, in the same answer as the change (a KICK's own answer already carries the new
roster). Keep only the newest one (highest expiry, bytes 8..16) and its roster, together with your session state.

```text
credential (48 bytes) = 0x01 (version) || slot u8 || guests u8 || flags u8 || zero 4 || expiry u64be (ms)
                        || room id 16 || mac 16
flags                 = bit 0: the room is a listing's room; other bits zero
mac = HMAC-SHA256(server resume secret, "SKYPC-CRED\0" || credential[0..32] || key hash 32 || roster 100)[..16]
roster (100 bytes)    = n u8 (0..3) || n x (slot u8 || key hash 32) || zero padding
kicked (257 bytes)    = n u8 (0..8) || n x key hash 32 || zero padding
```

The host's credential (slot 0) binds the roster of the guests connected when it was made; a guest's binds an empty
roster (100 zero bytes). A credential is valid for 10 minutes after it was made (`resume_credential_ttl_s`); the relay
refuses one whose expiry is past or more than 10 minutes ahead. The server keeps nothing but its 32-byte secret: no room
state on disk.

**The kicked list.** The host keeps the key hashes of the guests it kicked from the room (its own KICKs and every
PEER(kicked) it saw), newest last, and sends the newest 8 in its RESUME (a guest sends 257 zero bytes). It is signed
with the RESUME but not under the MAC: it can only take guests out. Every listed key is kept out of the resumed room
(no kept slot, no new ticket), even if an older credential still lists it. A host that crashes right after a KICK
still has the key in its list; the relay also sends the host a credential without the kicked guest in the KICK's own
answer.

After a restart (GONE(restart), or the relay stopped answering KEEP), each member:

1. HELLO for a fresh cookie (the old one is void), a fresh ephemeral key.
2. RESUME with its newest credential, its roster and (host) its kicked list, signed with its identity key. WELCOME is
   checked as in 3.4 with `ticket` = the credential's MAC (bytes 32..48).
3. **The host resumes first.** Its RESUME re-makes the room (same room id, same guest slots) after re-checking
   everything a new room needs: the key is registered and not banned, the per-key and per-address room caps and the
   global room cap (counted for the RESUME's source address), and the host's blocks in the store. Each roster guest
   that is neither blocked nor on the kicked list gets its slot kept for 60 s. A listing's room (flag bit 0) is a
   listing's room again: linked to the host's live listing if it has no room yet, else to the next one the host
   publishes (`POST /v1/rooms` with that listing then gives this room, not a second one).
4. **A guest** RESUMEs into its kept slot. Before the host has resumed it gets REFUSED.

**Retries.** A REFUSED or a lost WELCOME is retried with a new HELLO and RESUME (the credential stays valid):

- host and guest alike after 0.5 s, 1 s, 2 s, 4 s, 8 s, 15 s, 15 s, 15 s (about 60 s, the time a guest's slot is
  kept), and only while the credential has not expired (bytes 8..16). REFUSED is not authenticated and can be
  temporary (the relay's lookup cap or timeout, a lost race): it is retryable until the credential expires. A refusal
  for good (ban, block, a credential that no longer verifies) only counts as final when REFUSED persists across the
  whole window; then the host makes a new room through the finder;
- each wait +-25 % random (jitter, so a restarted relay is not hit by every client at once). After the last try the
  guest gives up and asks the host to invite it again (or joins afresh).

What a credential cannot do: a guest's credential alone never makes a room; a guest's credential only re-attaches to a
slot the host's RESUME kept for its key, or reconnects its own live slot, so a kicked or departed guest replaying its
credential into the live room (no restart) is refused; a guest on the host's kicked list or blocked in the store
stays out (the block is checked again); a banned or deleted key is refused; a credential of another key is useless (the
MAC binds the key hash and RESUME must be signed by that key). Operators revoke every credential by replacing the
secret file.

What it does allow: the host's own credential re-makes its room for as long as it lives (10 minutes), also a room the
host closed itself (LEAVE): the host could make a new room as well. A host that uses an older credential (or leaves a
key off its kicked list) can let a kicked guest back: the host decides who plays, as it could invite them again.

**Replays.** A RESUME datagram can be replayed from its own source address while its cookie lives (60 to 120 s). The
effect is that of the member resuming again: the relay replaces the member's connection with a new one whose keys the
replayer does not have (the X25519 ephemeral secret is the member's), so the member is cut off and resumes once more.
An on-path attacker could do as much by dropping packets.

The end-to-end session (section 6) is the clients': the relay never had it. After a resume the host rekeys (section 6).

## 5. Server drain (restart)

On SIGTERM or SIGINT the server drains; a second signal exits at once.

1. The API stops accepting connections; requests in flight finish (within `drain_s`, 20 s); waiting
   `GET /v1/events` polls answer at once (usually `[]`). Clients reconnect with backoff (section 7) and get the
   warm-up `401 clock` with `Retry-After` from the new process.
2. The relay refuses new JOINs and RESUMEs (REFUSED) and sends every member a fresh **CREDENTIAL** and a sealed
   **DRAIN** (`seconds` = `drain_s`). The number is true: rooms keep relaying for exactly that long (a relay with no
   member left stops at once: nobody is waiting). A client keeps playing and keeps the credential (and may warn the
   players).
3. When the announced time is up, the relay sends every member a sealed **GONE(7, restart)** and stops. The game
   treats this as "pause and reconnect": resume (section 4) once the relay answers HELLO again.

DRAIN always comes before GONE(restart). The relay sends these bursts (one or two datagrams per member) paced, waiting
for its socket, so a full send buffer does not drop them; a member that still misses DRAIN sees GONE(restart), or its
KEEPs going unanswered, and resumes the same way.

## 6. End-to-end encryption between clients

These are **client-side requirements**. The server neither sees nor enforces any of this; it forwards DATA bodies as
opaque bytes. Every DATA body starts with a one-byte E2E type.

- **KEYX** (guest to host, first DATA after WELCOME): `0x01 || Ed25519 key 32 || X25519 key 32 || sig 64`, sig by the
  identity key over `"SKYPC-E2E-KEYX\0" || X25519 key`. The X25519 key pair is the guest's, made fresh for the
  visit (next item); the identity key **certifies** it. The host checks `SHA-256(Ed25519 key)` equals the key hash the
  relay announced for that slot (PEER) and the key it pinned for the guest's tag, then the signature.
- A **visit** is one JOIN and the REBINDs and RESUMEs that continue it. The guest makes a **fresh X25519 key pair for
  every JOIN** (every visit, also a second visit to the same room) and never uses it for another visit. Why: the SESS
  signature carries no room id and no visit id; the guest's X25519 key is what ties a SESS to this visit. A SESS of
  another room or an earlier visit is sealed to another key, so it can never be opened or accepted.
- **Persisted state, all or nothing.** A client that wants its session to survive its own restart stores the visit's
  X25519 key pair, the current epoch, the session key and its sender counter **together, atomically** (one write,
  with a checksum). If it cannot, or if any of them is lost or does not check out, it discards the X25519 key and
  starts a new visit: a fresh JOIN (or a RESUME, which re-attaches the relay slot) with a **new X25519 key pair and a
  new KEYX**; the host answers with SESS for a newer epoch. It never sends APP under a remembered (key, epoch) whose
  counter it does not also remember.
- **The counter is persisted ahead of use.** Before sending counter `c`, a sender makes sure the stored counter is at
  least `c`: when it is not, it first writes the state with the counter mark `c - 1 + 1024` (one write per 1024
  packets), then sends. On restore it continues from the stored mark, so the next packet's counter is above every
  counter sent before the crash, even if the crash came right after a send (skipped counters are harmless). The same
  holds for the host.
- **SESS** (host to one guest): `0x02 || epoch u32 || host Ed25519 key 32 || sealed 80 || sig 64`, where
  `sealed = crypto_box_seal(session key 32, guest X25519 key)` (libsodium sealed box: `epk || XSalsa20-Poly1305` with
  the key `HSalsa20(X25519(esk, pk), 0)` and the nonce `BLAKE2b-192(epk || pk)`) and the sig is by the host's identity
  key over `"SKYPC-E2E-SESS\0" || epoch || guest key hash || guest X25519 key || sealed`. The guest checks the host key
  against slot 0's key hash from PEER and its pin, then the signature, then opens the box, then **takes it only if
  `epoch` is strictly greater than its current epoch** (the first SESS: any epoch >= 1). An equal or older epoch is a
  replay (anyone holding the relay's down key can inject DELIVERs) and is dropped without any change.
- **APP** (game packets, both ways): `0x03 || epoch u32 || counter u64 || ciphertext`, with
  `crypto_aead_xchacha20poly1305_ietf` under the session key:
  - nonce (24 bytes) = `from slot u8 || epoch u32 || zero 11 || counter u64`
  - additional data = `0x01 (version) || 0x03 || from slot u8 || epoch u32 || counter u64`
  - `from slot` is the sender's own slot; the receiver uses the slot the relay reported in DELIVER, so a relay that
    rewrites the sender breaks the tag.
- **Counters**: each sender counts its APP packets from 1 per epoch, independent of the relay counter (that one starts
  again at 1 on every new relay connection, so it cannot be a nonce). Receivers keep a 1024-wide replay window per
  sender slot within the current epoch and drop repeats and packets of any other epoch. Before 2^40 packets the host
  makes a new session key.
- **No nonce is ever used twice.** A (session key, epoch) pair is never entered again: a member takes a SESS only for
  a strictly newer epoch, and a sender's counter goes back to 1 **only** together with a new epoch. A guest that lost
  any of its persisted state starts a new visit (above). A **host** that lost its state (it is the one that picks
  epochs) makes a new random session key and picks an epoch above every epoch the guests may hold: it reads the
  cleartext epoch of the APP packets it receives (`body[1..5]` of each DELIVER body with type 0x03), takes the
  highest seen over all guests, adds 1 (and at least 1 above its own last persisted epoch, if any), and sends SESS
  with that before it sends any APP. That epoch is cleartext and unauthenticated: a malicious guest can name any
  value, up to forcing the host to the last epoch (so it closes the room and makes a new one, below), which only hurts
  its own room. The host therefore takes a guest's epoch only if it is at most `2^16` above the highest epoch it has
  accepted from any other source (its own persisted one, or 0) and ignores larger ones. A guest that still holds a
  higher epoch than the restarted host's SESS drops that SESS (strictly newer only); it then hears nothing it can
  decrypt and, after about 10 s without a SESS it takes, leaves and joins again as a new visit (availability only,
  never a reused nonce). A host whose next epoch would pass `2^32 - 1` cannot rekey: it closes the room and
  makes a new one (new room, fresh visits, epochs from 1); clients must handle this without failing.
- **New session key (new epoch)**: the host makes a new random session key, increments the epoch and sends SESS to
  every guest whenever the membership changes: a guest joins, leaves or is kicked (a kicked guest must not read on),
  **and after any RESUME or reconnect** (its own, or a guest's re-attach, seen as PEER(joined)), and before the counter
  limit. So a resume never continues an old epoch with counters someone may have lost. Packets of an old epoch are
  dropped after the switch.
- The deviation from the design spec's "AD = version || from slot || sender counter": the AD also carries the APP type
  and the epoch, and the counter is the APP counter, for the reasons above.

## 7. Client timing rules

- **Presence**: `POST /v1/presence` every 30 s while online (the entry lives 45 s), and at once on a status change;
  `"offline"` when quitting. 12 per minute per key at most.
- **Events**: keep one `GET /v1/events?wait=25` open while online (at most two may wait per key; a third answers the
  oldest with `[]`, so a client that lost a connection can poll again at once). After an answer (events or `[]`) poll again at once. After an error or a dropped connection wait
  1 s, then double up to 30 s (with jitter); on `429`/`503` use `Retry-After` if present. Put the HTTP read timeout
  above 35 s.
- **Listings**: heartbeat every 20 to 30 s (a listing lives 60 s); after a server restart re-publish within 15 s.
- **Relay**: KEEP after 10 s of silence; reconnect (HELLO) when 3 KEEPs in a row went unanswered.
- **Backoff everywhere**: on `429 rate_limited`/`503 unavailable`, wait at least 1 s, double up to 60 s, add random
  jitter; never retry in a tight loop.

## 8. Test vectors

Generated from the server code; `wire_doc_vectors_match_implementation` recomputes every line of the form
`name = hex` below and fails if one differs. Inputs:

- Ed25519 seed `00 01 .. 1f` (32 bytes).
- `cred.credential_listing` is `cred.credential` with the listing flag; `cred.kicked` lists `bb` x32.
- Signed request: audience `online.skypc.test`, `POST /v1/friends/request`, body `{"tag":"Misty#1234"}`,
  `ts = 1800000000000`, nonce `00 01 .. 0f`.
- JOIN: cookie `11` x16, ticket `22` x16, client X25519 secret `33` x32, relay X25519 secret `44` x32, conn `55` x16,
  slot 1. `relay.keep` is KEEP counter 1, `relay.data` DATA counter 2 to slot 0 with body `ct` (`63 74`);
  `relay.keep_ack` sealed counter 1; `relay.deliver` sealed counter 2 from slot 1, sender counter 2, body `ct`.
- Credential: secret `66` x32, room `77` x16, slot 0, 3 guests, the key hash of the key above, roster
  `[(1, 88 x32)]`, expiry 1800000600000. `relay.resume_signed` uses the JOIN cookie and client key and `cred.kicked`.
- APP: key `99` x32, from slot 1, epoch 1, counter 1, plaintext `hello`. `e2e.box_key` is `crypto_box_beforenm` of
  RFC 7748's Alice secret and Bob public key (NaCl's `firstkey`); `e2e.sealed` seals the 32 bytes
  `session key here 32 bytes long!!` to Bob's public key with the ephemeral secret `aa` x32. The sealed box code is in
  the test client only (the server never seals or opens anything end to end); `sealed_box_matches_nacl` also opens a
  box sealed by libsodium itself.

```text
ed25519.seed = 000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f
ed25519.public = 03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8
key_id = 56475aa75463474c
key_hash = 56475aa75463474c0285df5dbf2bcab73da651358839e9b77481b2eab107708c
http.body_sha256 = 4554ac9c0ad7dcb783d976426b6685540cf392ab67f036893218617cd6b2d355
http.canonical = 534b5950432d524551000100000000000000116f6e6c696e652e736b7970632e746573740000000000000004504f535400000000000000132f76312f667269656e64732f726571756573744554ac9c0ad7dcb783d976426b6685540cf392ab67f036893218617cd6b2d355000001a3185c5000000102030405060708090a0b0c0d0e0f56475aa75463474c
http.sig = 96833d3ac1ce60291b74f4df9a8e46fceeecd18c450b9d5399e51fdbfc506d3ea02deef67329eb1ec9c702299e9c7966f62a1c6ab66eef3d3840d847b46fce0e
relay.client_eph = 7b0d47d93427f8311160781c7c733fd89f88970aef490d8aa0ee19a4cb8a1b14
relay.join_signed = 534b5950432d52454c415900010311111111111111111111111111111111222222222222222222222222222222227b0d47d93427f8311160781c7c733fd89f88970aef490d8aa0ee19a4cb8a1b14
relay.join = 0103111111111111111111111111111111112222222222222222222222222222222203a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b87b0d47d93427f8311160781c7c733fd89f88970aef490d8aa0ee19a4cb8a1b143b2880754d895dfb97b502fa8bd8a6a9304192b891c17e42ddcbb9719d7c0f59211116a1899ca495ce29691ce89c4d28ec23f8b5fb52875861109110e8e07d030000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
relay.relay_eph = ff2ee45601ec1b67310c7790404585ae697331eee1c1f8cf2419731c1fff3e6b
relay.shared = 3c528e9fd39731b15d10de8feb5f71d3f65b73c993581dedb03315a9ed177730
relay.up_key = 9926e1d44f3cf5edcf26403596f35705fd7e2fd2e3d9bf4dae6d202d4bac2e62
relay.down_key = 9d6cfa631c4547813a815b40da8397ed4d5b629c3a0da995974316befc2cc69c
relay.welcome = 01045555555555555555555555555555555501ff2ee45601ec1b67310c7790404585ae697331eee1c1f8cf2419731c1fff3e6be2a86cb04b750d5f34d359821e57627d
relay.keep = 0108555555555555555555555555555555550000000000000001ad238534b20993bb4c328ea6b3c8d308
relay.data = 01065555555555555555555555555555555500000000000000020063741d8a6251705632317f72dac2db44d138
relay.keep_ack = 01090000000000000001ab246555fa2cdd8ba5a3ea877241eb68
relay.deliver = 0107000000000000000201000000000000000263747032186a76fdcdf1ea0f91cd28fc4776
cred.roster = 01018888888888888888888888888888888888888888888888888888888888888888000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
cred.credential = 0100030000000000000001a3186577c07777777777777777777777777777777703143b225f861981e583388240f5dde8
cred.credential_listing = 0100030100000000000001a3186577c077777777777777777777777777777777a9079075f730e323a035a5d8cf0f2f48
cred.kicked = 01bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
relay.resume_signed = 534b5950432d52454c4159000112111111111111111111111111111111110100030000000000000001a3186577c07777777777777777777777777777777703143b225f861981e583388240f5dde87b0d47d93427f8311160781c7c733fd89f88970aef490d8aa0ee19a4cb8a1b140101888888888888888888888888888888888888888888888888888888888888888800000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
relay.resume_ticket = 03143b225f861981e583388240f5dde8
e2e.app = 03000000010000000000000001958d6c9f4911027a1eb9684d3654178436d802e979
e2e.box_key = 1b27556473e985d462cd51197a9a46c76009549eac6474f206c4ee0844f68389
e2e.sealed = 14ca9e4d387bccf35746e0407daaacc6b28a4f8445ef5a5158894db983e24070dfdeccef2a7729f239606bdd0fc10c3e54451542fe9fe23f6344544a455e934d336d47de8af16ea809bdd4dba3ddaabd
```

Reading `http.canonical`: `534b5950432d52455100` is `"SKYPC-REQ\0"`, `01` the version, `0000000000000011` the
audience length (17) and `6f6e...74` the audience, `0000000000000004 504f5354` = `POST`, `0000000000000013` and the
path, then the body hash `4554...d355`, `000001a3185c5000` = 1800000000000, the nonce and the key id `56475aa75463474c`.
`http.sig` is the Ed25519 signature of those bytes; send it as `X-Skypc-Sig` with `X-Skypc-Key-Id: 56475aa75463474c`,
`X-Skypc-Ts: 1800000000000` and `X-Skypc-Nonce: 000102030405060708090a0b0c0d0e0f`.
