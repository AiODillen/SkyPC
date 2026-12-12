# SkyPC online server (Rust): design (2026-12-11)

Status: **design, reviewed by an Opus security/design reviewer on 2026-12-11 (see the last section, which supersedes earlier text); **approved by the owner on 2026-12-11** (deployment: option 2, below).** Approach A was chosen by the owner on 2026-12-11. Lines marked **(call)** were decided
by the writer; everything else was said by the owner.

## Intent

Players open SkyPC, talk to the well at the Crossroads in Treasure Town and get an online menu: open their own game, find
someone else's open game, see which friends are online and join them. One public server makes this work. It must be safe to
put on the open internet, and DDoS and abuse protection come before features. The server is a Rust binary, no Python.
It replaces `server/skypc_relay.py` (UDP relay, room codes) and adds identity, friends, presence and a party finder.

The co-op itself needs little from the server: each game runs its own dungeon and only small decision messages travel
(`docs/COOP.md`, turn sync). The server never needs to understand the game, so it only forwards encrypted packets and keeps a
board of open games.

## Goals

- One static Rust binary `skypc-server`, built by `./dev`, runs in a locked-down container.
- **Identity without accounts:** a secret key made by the game on first use; the public half is the player's identity. No
  e-mail, no password. Display tag `Name#1234`: the main character's name plus a number the server hands out, unique per name.
- **Friends:** add by tag, both sides accept, online status (offline / online / in town / in a dungeon / joinable) shown only
  to accepted friends. Block list.
- **Party finder:** a host publishes a listing (title, place, free slots, build id, optional name); others list, filter and
  join without typing a code. Friends can join a friend's game from the friend menu.
- **Relay:** end-to-end encrypted UDP forwarding for the players' game packets, up to four per room. Players never see each
  other's IP addresses.
- **Abuse and DDoS resistance** as described below, with numbers in the config, and tests that show them.
- The game side: an Online menu at the well (open game, find game, friends, settings), a friend menu, libsodium for the
  encrypted transport, the existing HTTPS code (`game/src/http.cpp`) for the API.

## Non-goals

- Game state, saves or game data never reach the server; it validates no game rules.
- No chat. No voice. No matchmaking by skill.
- No accounts with passwords or e-mail; no social login.
- Not replacing the HTTP online service (`server/skypc_online.py`: item histories, shared teams, invasions, bounties) in this
  step. It gets its own design later.
- No direct peer-to-peer connection (hole punching): all game traffic goes through the relay, which also hides IPs.
- Volumetric attacks that fill the network link cannot be stopped by software on the server. That is the hosting provider's
  and the CDN's job (see Deployment).

## Anti-goals (a failure even if it works)

- A player's IP address or save data is learned by another player or stored by the server.
- A forged or malicious packet can make a player's game do something they did not agree to, or crash it.
- The server can be made to send far more data than it received to a victim address (amplification).
- One client can take many room, listing or name slots and lock others out.
- The server logs or keeps personal data beyond what is listed under Data.

## Constraints

- Rust, stable, `#![forbid(unsafe_code)]` in the server crate; every dependency vetted (`cargo-deny`, `cargo-audit`) and
  listed in `docs/LICENSING.md` (GPL-3-compatible licences only).
- The game client already speaks HTTPS through the system's curl or WinHTTP and plain UDP sockets; no other network library.
  New client dependency: **libsodium** (ISC). **(call)**
- Co-op packets are small (a few hundred bytes), a few per second per player. The server does not need high throughput.
- The turn-sync protocol (`coop::turns`) stays as it is; the relay only carries its bytes.
- The repo is public: no secrets, keys or addresses of the real server in it.

## Approaches (the owner picked A)

- **A. Two doors in one binary.** An HTTPS API (axum, rustls) for identity, friends, presence and the finder; a UDP relay with
  end-to-end encryption between the players. Least new client code, the HTTPS door can sit behind a CDN, the relay is
  stateless until a client proves its address.
- B. Everything over UDP: one door, no CDN possible, and the client and server would need hand-built encrypted request and
  response for lists and friends. More custom crypto, more to get wrong.
- C. Everything over TLS WebSocket: fully CDN-protected, but the game would need a TLS and WebSocket library (a big new
  dependency) and game traffic would run through the CDN.

## Design

### Identity and tags

- The client makes an Ed25519 key pair on first use and keeps the secret key in its data folder (file mode 0600), never in
  a save. Losing it loses the tag (stated in the menu). **(call)**
- `POST /v1/register` sends the public key, the wanted name (the main character's name, 1 to 10 characters) and a
  proof-of-work solution; the server assigns a number and answers with the tag `Name#NNNN`. **(call)** Number: four digits,
  1000 to 9999, picked at random among the free ones for that name; a name can have at most 9000 owners.
- Names are checked against a Unicode-aware filter (length, allowed characters, a deny list kept in a config file). A tag can be
  reported; a moderator tool can ban a key. **(call)**
- Every API request is **signed** with the player's key (Ed25519 over method, path, body hash, timestamp and a nonce); the
  server keeps a short nonce window against replays. No bearer secret travels. **(call)**
- A player can hold one tag per key and can delete it (`DELETE /v1/me`), which removes all its data.

### Friends and presence

- `POST /v1/friends/request {tag}`, `accept`, `remove`, `block`. A request is only visible to its target; at most 200 friends,
  50 open requests sent, 50 received. **(call)**
- Presence: the client sends a heartbeat every 15 s with a status (online, in town, in dungeon N, joinable) and the server keeps
  it in memory for 45 s. `GET /v1/friends` returns accepted friends with their last status. Presence is never written to
  disk and never shown to non-friends. **(call)**
- A block hides the blocked player from presence, requests and the finder lists for the blocker, and the blocked player cannot
  join their games.

### Party finder

- `POST /v1/listings` publishes the host's open game: title (the host's choice, filtered, at most 32 characters), place
  (town or dungeon id), free slots (1 to 3), build id, whether the host's tag is shown, and "friends only" or "public". A
  listing lives 60 s and is kept alive by heartbeat; one per player. **(call)**
- `GET /v1/listings?build=…&place=…` returns up to 50 public listings, filtered, with random order within a page so no listing
  is always first. Listings of friends come first for the friend menu.
- `POST /v1/listings/{id}/join` gives the joiner a **join ticket** (signed by the server: room id, slot, expiry 30 s) and tells the
  host a joiner is coming (found with the host's next heartbeat). The host may refuse.
- Listings carry no addresses.

### Relay (UDP)

- Packets: a fixed binary header (version, type, 16-byte connection id, packet counter) and a body, parsed with exact length
  checks; anything else is dropped without an answer.
- Handshake: the client sends a HELLO padded to the size of the answer; the server replies with a stateless cookie (an HMAC
  of the source address, a time window and a server secret) and keeps **no state** until the client returns it. A
  forged-address flood therefore costs one HMAC per packet and never produces a larger reply (no amplification).
- A client then sends its join ticket. The server checks the signature and expiry, and puts the client into the room.
- **End-to-end encryption between the players:** the players run a Noise XX handshake through the relay (static keys = their
  identity keys, checked against the directory by the other side's tag), then every game packet is ChaCha20-Poly1305. The
  server forwards ciphertext and can neither read nor change it. **(call)** The relay sees sizes and timing only.
- Room: at most four players; a room closes when the host leaves; idle players are dropped after 30 s; the room's rate
  limit is a token bucket (256 KiB/s, 512 KiB burst for a first message). Rooms bind to a listing or a friend invitation.
- Replays: the packet counter is authenticated; a receiver drops repeated or old counters.

### Abuse and DDoS controls (all limits are config values)

- **Cost before proof:** nothing is stored and no expensive work is done for an address that has not returned a valid cookie
  (UDP) or passed the HTTPS front (TCP).
- **Per address and per IPv6 /64 token buckets** on every endpoint and on UDP; a stricter bucket for registration, friend
  requests and listing creation. **(call)** Global caps: rooms, listings, friend requests per minute, registrations per hour.
- **Proof of work** for registration, whose difficulty rises when the registration rate is above a limit. **(call)**
- **Body limits** (64 KiB), header limits, time limits (slow-request protection), connection limits, a bounded task queue;
  when full, the server sheds new work (503) and keeps serving established players.
- **Parsing is strict and fuzzed:** every parser (UDP packets, signed requests, tickets, JSON bodies) has a `cargo fuzz`
  target and property tests; no panics on input (`clippy::unwrap_used`, `expect_used`, `indexing_slicing` denied in the
  parsing code).
- **Memory is bounded:** every map has a size cap and an expiry sweep.
- **Information control:** error answers are generic; timing-safe comparisons; no stack traces or internals in answers.
- **Logs** hold no keys or tickets; addresses only in the rate-limit memory and in logs kept for at most 7 days. **(call)**

### Data

- On disk (SQLite via `rusqlite`, bundled): public key, tag, creation time, friend edges, blocks, reports, bans. **(call)**
- In memory only: presence, listings, rooms, nonces, rate-limit buckets.
- No IP addresses on disk. No game data. `DELETE /v1/me` removes everything about a key.

### Deployment

- A container image: static (musl) binary in a minimal image, non-root user, read-only root filesystem, no capabilities, memory and
  pid limits, a restart policy, the data folder as the only volume.
- The HTTPS door sits behind a CDN with DDoS absorption (Cloudflare or the provider's own); the origin accepts the HTTPS port only from
  the CDN's ranges. The UDP port is published directly from a host whose network provider offers UDP flood protection; the
  host firewall (`nftables`) allows only that port with a connection-rate limit and nothing else. **(call)**
- TLS is handled by `rustls` with certificates from an ACME client or from the CDN's origin certificates.
- A health endpoint on a private address only; metrics (request counts, drops by reason) for alerting.

### Client work (a later step, after the server)

- Online menu at the well (open game, find game, friends, settings); friend menu with status; the netplay layer gets the
  Noise/ChaCha20 transport on top of the existing UDP session; settings for server address and who may join.
- The server address is a setting; the build's default is not set until the owner deploys one.

## Staged plan (the order in which it is built)

1. Server skeleton: config, logging, limits, request signing, `register` with tags, tests, CI (clippy, deny, audit, fuzz smoke).
2. Relay: cookie handshake, tickets, rooms, rate limits, test client in Rust, load and abuse tests.
3. Friends and presence.
4. Party finder.
5. Client: libsodium, key storage, online menu at the well, friend menu, relay transport; two-machine test.
6. Hardening and deployment: image, firewall rules, CDN set-up notes, an abuse run-book, a public test with a few players.

## Testing

- Unit and property tests for every parser and for the limits; fuzz targets for each parser.
- An in-process integration harness: many simulated clients, including a hostile one (replays, garbage, forged addresses,
  oversized requests, slow connections); the tests assert the limits and that legitimate clients still get served.
- A load test (a few thousand idle presence sessions, hundreds of rooms) with numbers in the doc.
- The existing co-op scenario tests run through the real relay and the Noise transport once the client has it.

## Left to the builder

Crate choices within the constraints (suggested: `tokio`, `axum`, `rustls`, `snow`, `ed25519-dalek`, `chacha20poly1305`,
`rusqlite`, `serde`, `tracing`, `governor`), exact wire layouts, config names, the proof-of-work scheme, the
deny-list format, and the container hardening details.

## Calls made after the builder check (writer's calls, owner may change them)

- **Rooms and tickets.** `POST /v1/rooms` (signed) creates a room, bound to the host's listing or to a friend invitation, and
  answers with the host's ticket. `POST /v1/listings/{id}/join` and `POST /v1/rooms/{id}/invite {tag}` give the joiner a ticket.
  A ticket is `room id, slot, expiry (30 s), key id`, signed by a server ticket key (Ed25519) that is read from the data folder,
  generated on first start and rotated daily with the previous key still accepted for one hour. The relay and the API are
  one process, so the relay keeps the room table in memory.
- **Noise keys.** The Noise static key is a separate X25519 key, certified by the identity key (the identity key signs it);
  the directory (`GET /v1/keys/{tag}`) returns the certified key. The client pins a friend's key on first contact and warns
  when it changes (the server could otherwise swap keys); the menu can show a short fingerprint to compare out of band.
- **Behind a CDN.** Cloudflare is assumed; the origin accepts the HTTPS port from its published ranges only and trusts the
  `CF-Connecting-IP` header only for those; the trusted header name is a config value. A ticket is not bound to an address.
- **Expected attacker.** Until the owner says otherwise: casual griefers and spammers, plus one determined script kiddie
  re-registering after a ban. Brakes: proof of work for registration, a new key cannot send friend requests or publish public
  listings for its first 30 minutes, and registration quotas per address counted in memory only (reset on restart).
  Banning is by key; no address is ever banned from disk.
- **Reports.** A report keeps the reported key, the listing title, a timestamp and the reporter's key for 30 days, then it is
  deleted. Anonymous listings are traceable to a key through the server only.
- **Scale.** Single process, single host; the live state (presence, listings, rooms) is lost on a restart and players
  reconnect (the client re-publishes within 15 s). Target to prove with the load test: 5000 presence sessions and 500
  rooms on 1 vCPU.
- **Full names.** A name with 9000 owners answers "name full"; the player picks another. One tag per key.
- **Certificates and testing.** Stages 1 to 4 run and are tested with a self-signed certificate (the test client trusts it
  by an explicit option); the real domain and ACME or origin certificates come in stage 6.

## Revisions after the Opus review (2026-12-11; these supersede anything above that disagrees)

Accepted (the reviewer was right); the writer's calls unless stated.

**Security and protocol**
1. **Origin protection.** The API and relay are one process, and the relay's IP is public (players reach it), so a CDN in front of
   HTTPS alone protects nothing. The HTTPS origin gets **no inbound HTTPS**: Cloudflare Tunnel (outbound only) or, if a tunnel
   is not used, Authenticated Origin Pulls (mTLS) in addition to the IP allow-list. The docs say plainly that the relay IP is public.
2. **Tickets are random single-use tokens** (128 bit) in the room's pending-join table, bound to the joiner's identity key hash.
   At the relay the client signs (cookie || ticket) with that key. One pending join per listing per joiner. This replaces the
   signed-ticket design and its rotating server key (nothing key-related is persisted for tickets).
3. **Host consent first.** A join request goes to the host at once over the relay control channel (or `GET /v1/events?wait=25`
   long-poll while the host is not connected); the ticket is issued only after the host accepts (or auto-accept is on). Relay
   control messages: `KICK slot` by the host; a block of someone in the room kicks them.
4. **No Noise.** libsodium has no Noise and hand-rolling it in C++ would be the custom crypto approach B was rejected for.
   Instead: the **host makes a per-session key and seals it to each guest's certified X25519 key** (`crypto_box_seal`); game
   packets use `crypto_aead_xchacha20poly1305_ietf` with an explicit 64-bit counter in the header. The header (room id, slot,
   counter) is the additional data. Topology is a **star** (guests talk to the host), as in `docs/COOP.md` turn sync. The
   guest's X25519 key is certified by its Ed25519 identity key; clients **pin the Ed25519 identity key per tag** (not the X25519 key).
   A client-crypto spike (libsodium seal/AEAD in C++, test vectors against the Rust server's tests) moves to stage 2.
5. **Replay and addresses.** A sliding replay window of 1024 counters (RFC 6479 style); a per-session counter limit forces a
   new session key before 2^40 packets. The relay accepts member packets only from the (connection id, source address) pair
   that proved itself; a changed address (NAT rebinding) needs a fresh cookie and a new identity-key signature.
6. **No addresses in relay control messages**, ever: PEER-style messages carry slot numbers and tags only (the old
   `skypc_relay.py` leaked them; a test asserts it).
7. **Bandwidth.** Real traffic is a few KiB/s per room. Limits: 32 KiB/s sustained per room, a one-time burst sized to a
   save plus slack (only when a transfer is announced), a global egress cap, and at most two rooms per identity key and four
   per address; fan-out (1 to 3) counts against the budget.
8. **Signed requests.** The signed string has a domain prefix and version, the audience (host name), method, path **and query**,
   body hash, timestamp, nonce and key id; `verify_strict`. Nonce window at least as long as the skew tolerance (60 s), and
   timestamps from before process start are refused. Every error carries the server time so clients with a wrong clock can
   correct themselves. Check order: address bucket, size and parse, key lookup (cached), verify. `register` is signed by the
   key being registered (proof of possession).
9. **CGNAT-safe limits.** Authenticated endpoints are limited per key first, per address only with a loose ceiling; strict
   per-address limits apply to unauthenticated endpoints (challenge, register) only.
10. **Registration PoW** uses a stateless HMAC'd challenge (`GET /v1/register/challenge`: server time, difficulty); the proof
    covers challenge || public key. Stated plainly: a speed bump, not a wall. The 30-minute new-key gate is the real brake.
    Moderators can ban an address or /64 **in memory for hours** (not on disk).
11. **Restart.** On SIGTERM the server drains (no new rooms, announces, closes after N seconds). Members hold a server-signed
    room credential (HMAC key, room id, slot, key hash, expiry 6 h); after a restart the relay recreates the room from the first
    valid credential, the peers' sessions survive (the relay is blind). The game treats "relay gone" as pause and reconnect.
12. **Firewall.** `notrack` for the relay's UDP port in the raw table (no conntrack exhaustion); the cookie check is the per-source
    decision; no connection-rate meter that can fill a table.

**Identity, tags and privacy**
13. **Tags.** Names are limited to the game's own name character set per region (no look-alike characters), compared after
    normalisation; a freed number is **quarantined 60 days** before reuse; the **display name is a separate field** that
    defaults to the hero's name, with a rate-limited rename (one per 30 days), so "name full" no longer blocks anyone.
14. **No contradiction on addresses:** logs hold no addresses; a keyed hash that rotates daily is logged for abuse correlation.
    `DELETE /v1/me` removes everything except reports about the key (kept 30 days for abuse handling; stated in the menu).
    A privacy note is part of the docs: the public key is a stable pseudonymous identifier; the CDN sees friend graph and
    presence unless a tunnel is used; the audience includes minors, so no free chat, no voice, no location.
15. **Listings.** Titles are **preset phrases and tags**, not free text (no moderation queue needed); listings carry the ROM
    region/hash and the build id, and the server has a minimum client version (old builds get a readable refusal).

**Smaller points accepted**
- Presence and invitations over a long-poll `GET /v1/events?wait=25` (instant delivery without a persistent connection).
- "Appear offline" setting and per-friend hiding. Report someone in a current session, not only a listing.
- Key file: Windows user-only ACL (or DPAPI) instead of a file mode; key export/import (a recovery file) in settings.
- SQLite: one writer through `spawn_blocking`, plus a backup job (loss of the file loses every tag).
- Tests: an injectable clock for expiry, nonce window and buckets; the load test reports Ed25519 verifies per second on 1 vCPU.
- Migration: `skypc_relay.py`, the old room codes and `--coop-relay` are removed when the client switches; no compatibility.
- Crate list: drop `snow`; add `crypto_box`/`chacha20poly1305` (or `sodiumoxide`-free `libsodium-sys` only for the test client),
  keep `axum`, `rustls`, `ed25519-dalek`, `rusqlite`, `tokio`, `governor`, `tracing`.

## Deployment decision (owner, 2026-12-11; replaces revision 1)

Launch **without a CDN**: the HTTPS API is served by the server behind the owner's existing reverse proxy on aio.rest, with the
server's own limits (per key, per address, global) and the host's and provider's DDoS filtering; the relay's UDP port is
published directly. No Cloudflare Tunnel for now. The server must work unchanged if a tunnel or CDN is put in front later:
the trusted client-address header and its source are config values (off by default). The design doc's CDN remarks stay as
the upgrade path, to be used if the API is attacked.

## Revision 10 (2026-12-12, moderation step; supersedes earlier text where it disagrees)

- **No address bans.** The "ban an address or /64 in memory for hours" tool (point 10) is **not built** in this step. It needs
  either an address on disk or a live control channel into the running process (a socket); both are ruled out for now. The
  brakes against re-registration after a ban are the 30-minute new-key gate, the per-address registration quota and the
  proof of work. This is a known limit (RUNBOOK).
- **Bans are moderator-only.** Reports never ban. Enough weighted reports from aged keys (key age 0 below 30 minutes, 1 up to
  3 days, 2 beyond; one report per reporter and target per 30 days) only **mute** the key from public listings for 24 hours,
  capped per day for the whole server, and mark it "needs review" for the moderators. A mute never overrides a ban.
- **Reports** carry `tag` or `listing_id` (anonymous hosts are reported by listing id; the server resolves it to the host key and
  stores the listing's preset id), a preset reason, and nothing else. Reports from keys younger than the new-key wait are not
  stored. A room member is reported by tag (relay PEER tags); `session_with` is dropped.
- **`DELETE /v1/me`** removes everything except reports about the key and a ban on the key: its mutes and moderation state go,
  and the audit table keeps only its 8-byte key id. Bans survive deletion by design (menu text: "Deleting your account does
  not lift a ban").
- The moderation interface is the local `skypc-server admin` command on the database file; there is no admin endpoint.
