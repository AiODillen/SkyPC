# skypc-server runbook

## Clock

Signed requests carry the client's timestamp; the server accepts it within `clock_skew_s` (60 s) of its own clock and
remembers nonces in memory only.

- **Run chrony (or another NTP client) in slewing mode; never step the clock** while the server runs (`makestep` only
  at boot, before the server starts).
- **After every start** the server refuses every signed request for one skew (about 60 s) with `401`, error `clock`,
  `X-Server-Time` and `Retry-After`. This is deliberate: the previous process may have accepted requests stamped up to
  one skew ahead, and its nonce memory is gone. Clients retry after `Retry-After`.
- **If the clock was stepped back** after running ahead by more than 60 s while serving traffic, the replay window
  stays at the ahead time (it never forgets which timestamps it has already let go). Until real time catches up with
  that point every signed request gets `401 clock`, for up to (step size - 60 s). A forward step alone is harmless:
  clients correct their offset from `X-Server-Time`.
- **Recovery:** correct the clock, then restart the server. After about 60 s of warm-up all clients work again.
- Per-second rate windows (the source gate of signed requests, the relay's HELLO and JOIN sketches) only move
  forward: a reading up to 30 s behind the window counts in the current second. A backward step of more than 30 s
  restarts the window at the new time, so the limits keep working instead of freezing until real time catches up.
  A forward step just starts a new second. Token buckets refill by elapsed time and ignore backward steps (they
  refill nothing until the clock passes the last reading).

## Store

- The store is one SQLite file (path set when the server is wired up; WAL mode). **Back it up regularly**: losing it
  loses every tag. Copy it with `sqlite3 <file> ".backup <copy>"` (consistent while the server runs), not `cp`.
- All access goes through one writer thread; registered and banned keys are mirrored in memory at start and after each
  change. Edits made to the file while the server runs (for example with the `sqlite3` tool) are not seen by that
  cache until a restart: ban and unban through the server's own functions.
- No IP addresses are stored. Bans are by key only.
- The schema version (now 4) is in `PRAGMA user_version`; a build refuses a file with a newer version (no silent
  downgrade). A version 3 file is upgraded on open (columns added only if missing, then the version written), so an
  interrupted upgrade is simply redone.
- The `admin` CLI (below) may open the same file while the server runs (WAL; its writes wait up to 5 s for the writer lock).
- The store must be opened with the same tag limits as the config; the server refuses to start otherwise.

## Privacy note: what `DELETE /v1/me` keeps

`DELETE /v1/me` removes the key's account (tag, names, creation time), its friends, friend requests and blocks (in
both directions), its mutes and moderation state (review mark, daily report counter), and every report the key **made**.
In the audit table (`admin_actions`) its rows keep the action and the time, but the target shrinks to the 8-byte key id.
Its rename quarantine entries stay (so the old tag cannot be
taken over at once) but no longer name the key. Two things are kept, on purpose:

- **Reports about the key**, until their 30-day retention ends: abuse handling must still work if someone deletes
  their account right after being reported. They hold the reported key, the reporter's key, a preset reason code and a
  time; nothing else.
- **A ban on the key**, by design (the menu says: deleting your account does not lift a ban): deleting must not lift a ban. A banned key cannot call `DELETE /v1/me` anyway (signed requests
  of banned keys are refused), and a new key is a new identity.

The freed tag number is quarantined for 60 days under the name only (no key). The public key is a stable
pseudonymous identifier; no IP address is ever written to disk.

## Moderation: reports, bans, the admin CLI

- **Reports** (`POST /v1/reports {tag | listing_id, reason}`, module docs of `src/moderation.rs`): preset reason codes only,
  no free text or address. Exactly one of `tag` and `listing_id` (anonymous hosts are reported by listing id; the preset id of
  the listing is stored in `title`). Kept `report_retention_days` (30) and swept; they survive `DELETE /v1/me` of the reported
  key (the reports a key made go with it). Every well-formed call costs the caller one of `report_daily_cap` (20) per UTC day
  and one store call, whatever the target is, and answers `200` for unknown, own, banned, repeated and too-young cases alike.
  `report_per_min`/`report_burst` (6/3) per key. A reporter counts once per target per 30 days. Reports from keys younger than
  `new_key_wait_s` are not stored. `reports_max_rows` (50 000): when full the oldest rows are dropped, so aged reporters can
  always report.
- **Automatic mute, never a ban.** Each stored report weighs 1 (reporter key older than the new-key wait) or 2 (older than 3
  days). A key younger than 3 days may make `report_daily_cap_young` (5) report calls a day, an older one `report_daily_cap`
  (20). Inside `report_window_hours` (72) and after the key's last moderator action (ban, unban, `dismiss`, or an earlier
  auto mute), ignoring reporters that are banned now: `report_mute_threshold` (6 weighted units) marks the key "needs
  review" (visible in `admin list-reports --pending`, whatever the weights). The key is **muted** (hidden from public
  listings for `report_mute_hours`, 24; friends still see it) only when established reporters alone (weight 2, key age 3
  days or more: three of them) reach the threshold; weight-1 reporters are stored and visible but never mute. One reporter
  key feeds at most `report_mutes_per_reporter_per_day` (3) mutes per 24 h (table `mute_feeds`), so a handful of keys cannot
  mute many players. Server-wide at most `report_auto_mute_max_per_day` (20) mutes per 24 h; past that the key is only
  marked, one warning line with a counter (no identity) is logged and `needs_review_count` (first line of `admin
  list-reports`, also in `admin show`) shows the backlog. Bans are moderator work. `admin_actions_max` must exceed the mute
  ceiling by 100. Tune before launch; no address is read, so there is no per-network weighting.
- **The muted player's own view and appeals.** `POST /v1/listings` answers `muted_until_ms` (only while the caller's own key
  is muted; nobody else can see it). A client should tell the player ("your public listings are hidden until ...; friends
  can still see them") and the appeal path is to contact the operator, who can `unmute` or `dismiss` by tag.
- **Dismiss, unmute.** `admin dismiss <tag>`: the reports were wrong; earlier reports stop counting, the mute and the review mark
  go, one audit row (`dismiss`), one transaction. `admin unmute <tag>`: lifts the mute only, the reports keep counting and
  the review mark stays (audit `unmute`).
- **Upgrading a development (version 4) file.** The upgrade (one `BEGIN IMMEDIATE` transaction, which now also reads the
  version and creates the tables) recomputes every report's weight from its reporter's key age at the time of the report and
  deletes all mutes and the automatic bans of that build (an automatic ban that a moderator later renewed by hand stays).
- **Admin CLI**, local only (there is no admin endpoint on any socket): `skypc-server [--config <file>] admin <command>`
  with the same config (it needs `store_path`; the file must exist and belong to the user running the tool, so no
  root-owned `-wal` file appears next to the service user's database):
  `ban <tag|keyid|key> [--days N] [--reason code]`, `unban <tag|keyid|key>`, `list-reports [--tag <tag> | --pending]`,
  `dismiss <tag|keyid|key>`, `unmute <tag|keyid|key>`, `show <tag|keyid|key>`, `purge-expired`.
  Reason codes: 1 harassment, 2 cheating, 3 inappropriate_name, 4 spam, 5 other (number or name). A ban never shortens an
  earlier one (permanent stays permanent, else the later end wins; the reason of the longer ban is kept). A key id (16 hex digits) also finds keys that deleted their
  account, through their reports and bans. Nothing it prints is an address (none is stored).
- **When a ban takes effect.** The CLI writes the file; the running server checks SQLite's `PRAGMA data_version` at every
  sweep (30 s) and reloads bans and mutes when another process committed, then rejects the key at authentication, closes its
  rooms and kicks it from relay rooms in the same tick. Worst case about 30 s; under overload the sweep job queues behind
  the writer's other jobs and is retried (3 tries per tick, then the next tick, with warning lines), so it can be later;
  a full job queue delays it by whole ticks. Reports and automatic actions read the database, never the cache, so a CLI ban
  is respected at once by them. A temporary ban ends at its time, at the next sweep at the latest.
- **Locking.** SQLite WAL: the CLI reads at any time and waits up to 5 s for the single writer lock; the server's writer
  thread likewise. If a CLI command fails with a busy error, run it again. A newer build that upgrades the file makes an
  older running server stop at its next sweep (non-zero exit, the supervisor restarts it into the schema check).
- **Audit.** Every `ban`, `unban`, `dismiss` and automatic mute writes a row to `admin_actions` (action, target key,
  time, the config's `admin_label` as the only operator identity, reason codes), in the same transaction as the ban. At
  most `admin_actions_max` (5000) rows, the oldest go first; rows older than `admin_actions_retention_days` (180) are swept.
- **Known limit: no address bans.** Banning an address in memory was dropped (design spec revision 10): it would need an
  address on disk or a live control channel into the process. Against a determined re-registering player the brakes are the
  30-minute new-key gate, the per-address registration quota and the proof of work, nothing more.
- **Banned friends stay listed.** `GET /v1/friends` keeps a banned friend in the list as `offline` (decision recorded: the
  friendship survives a temporary ban and an unban; the entry never shows presence and gets no requests or events).

## Registration

- The proof-of-work challenge is signed with a secret made at each start and kept in memory only; challenges from
  before a restart are refused (clients fetch a new one, a few seconds of work at most).
- Difficulty: `pow_base_difficulty` bits (default 16) while successful registrations stay at or below
  `pow_rate_threshold_per_min` (60), one more bit per doubling above it, at most `pow_max_difficulty` (24).
- Per-address registration bucket (`auth_register_addr_per_s` 1/s, burst 5; an IPv6 /48 counts as one address, so a
  site cannot rotate its /64s to take the global allowance) is checked first; the global registration
  bucket (`auth_register_per_s` 5/s, burst 20) and the global verify bucket are taken only after the challenge and
  proof of work check out, so neither one address nor junk without a valid proof can use up the global allowance.
- A challenge more than 2 bits easier than the current difficulty is refused (clients fetch a new one).
- Names: EU/US allow ASCII letters and digits, `.`, `-`, `'`, single spaces and the accented letters of the game's
  Western set (Latin-1 letters, `Œ`, `œ`); JP names are ASCII only for now (this port targets the EU ROM). Look-alike
  spellings (case, accents, punctuation, digits for letters) share one number pool.
- Name deny list: `name_denylist = "/path/deny.txt"` in the config, one lowercase word per line (`#` comments). It is
  read at start (a missing file stops the start); a name whose look-alike form contains a word is refused with the
  generic `invalid_name`. Matching is by substring, so keep words specific. Restart to reload.

## Signed requests (all `/v1` routes but `register`)

- **Behind a reverse proxy, set `trusted_client_header` and `trusted_proxy_source`.** Without them every client
  shares the proxy's address and every per-address limit applies to all of them together. The server logs one line
  at start: `WARNING: http_bind ... is loopback/private ... but trusted_client_header is not set: all clients share
  one address; per-address limits apply to everyone`. Loopback/private peers then get the higher shared allowance
  below, but the per-address bucket (`auth_addr_per_s` 50/s) still covers all clients together.
- Order: per-address buckets (`auth_addr_per_s` 50/s burst 200 per IPv4 address or IPv6 /64; `auth_addr48_*` per
  /48), header and time, a declared `Content-Length` over `body_limit_bytes` (`413`, nothing charged), the **source
  gate**, the global verify bucket (`auth_global_per_s` 6000/s, burst 12000), the key lookup, the body read,
  `verify_strict`, ban, per-key bucket, nonce.
- Source gate: every request that gets this far is charged to its source when it starts. The charge is refunded only
  when the request is accepted (signature, ban, per-key bucket and nonce all pass). Junk signatures, unknown key ids,
  banned keys, keys over their bucket, replayed nonces, aborted or stalled bodies and the time a request is in
  flight therefore count against the source. Nothing is charged to the key a request names. Limits per second:
  - `auth_fail_per_src_per_s` 5 per /64 (IPv4 address). Always on.
  - `auth_fail_shared_per_s` 200 replaces it for a loopback or RFC 1918 peer (IPv6: loopback, unique-local) when no
    trusted client header is set: a shared proxy or NAT address is not locked out by 5 failures. CGNAT
    (100.64.0.0/10, e.g. Tailscale) counts only with `auth_shared_include_cgnat = true`. **Under pressure** the
    /24 tier (50/s) also covers 127.0.0.0/24, so the effective shared allowance is then 50/s.
  - `auth_fail_per_48_per_s` 50 per /48 (IPv4 /24) and `auth_fail_per_32_per_s` 300 per /32 (IPv4 /16). These
    coarse tiers are enforced only while the global bucket is below half full (under pressure), so busy neighbours
    do not limit each other on a quiet server.
  A source past its limit gets `429` for the rest of the second, before the global bucket.
- The sketch: 3 tiers x 65536 u16 counters, keyed hash (random per start), reset each second; the window only moves
  forward. Each prefix maps to two counters (two halves of one 64-bit hash) and counts as the smaller one
  (count-min), so an innocent prefix is limited early only if both of its counters are shared with prefixes at the
  limit. With N prefixes at the limit in one tier that chance is about (1 - e^(-2N/65536))^2: 0.09 % at N = 1000,
  2.8 % at N = 6000, 21 % at N = 20000 (with one counter per prefix it would be 1.5 %, 8.7 % and 26 %).
- Anti-enumeration: an unknown key id and a bad signature answer the same `401` (status, headers and body), and an
  empty global bucket answers `429` before the lookup, for known and unknown key ids alike. What remains is timing.
  An unknown key id is answered before the body is read and without a verify; a known key waits for the body and
  one Ed25519 verify (about 28 us). Key ids are the first 8 bytes (64 bits) of SHA-256 of the public key, so this
  only confirms ids an attacker already has. It cannot enumerate them.
- Residual with registered keys: accepted requests are refunded, so an attacker who registers keys can spend the
  global bucket with valid requests. They are limited by `auth_key_per_s` (10/s per key) and the per-address
  bucket (50/s; IPv6 also 200/s per /48). Draining 6000/s takes about 600 registered keys sending from at least
  120 addresses (IPv6: 30 /48s). Registering 600 keys costs a proof of work each and at least 2 minutes of the
  global registration bucket (5/s), at 1/s per address or /48. Banned keys and replays do not help: they stay
  charged like failures.
- Residual with forged requests: the gate is per source, so an attacker with enough sources still reaches the
  global bucket. Draining
  6000/s takes about 1200 addresses at 5 failures/s each. Because the coarse tiers apply under pressure, they must
  sit in at least about 120 IPv4 /24s (or IPv6 /48s) and 20 /16s (or /32s). Below that, honest users keep over 90 %
  (measured: 2000 sources at 1/s, honest 8/8; 12000 sources at 1/s, honest 4/8). Such a flood stores nothing. Its
  CPU cost is more than the verify: accept, HTTP parsing, the body read and SHA-256 come on top. **Measured end to
  end: 50 us per forged request on a new connection, 15 % of one core at 3000/s, so about 30 % at the 6000/s
  global cap** (`forged_flood_cpu_3000_per_s`). Raise `auth_global_per_s` only if the CPU allows (one core verifies
  about 35 000/s), or filter upstream.
- Clients must not retry `401 unauthorized` in a loop: their address runs out of attempts and gets `429`.

## Friends and blocks

- Routes and the exact answers are in the module docs of `src/friends.rs`. Limits (all in the config): `max_friends` 200,
  `max_requests_sent` / `max_requests_received` 50, `max_blocks` 500, `friend_request_ttl_days` 30, per-key bucket
  `friend_req_key_per_min` 10 (burst 10), looser per-address bucket `friend_req_addr_per_min` 120 (burst 60).
- A key waits `new_key_wait_s` (30 min) after registering before it can send a friend request (`429 too_soon`);
  it can already accept requests.
- Unknown tags, blocked tags (either direction), your own tag, an accept without a request and a full inbox on the
  other side all answer the same `404 not_found`; do not "fix" that to be more helpful, it keeps tags from being probed.
- Every friend route has a per-key bucket (`friend_req_key_*` for request, `friend_write_*` for accept, remove, block,
  unblock and clear, `friend_read_*` for the two GETs); writes take the per-address bucket first. A decline, removal,
  block or `requests/clear` starts a 30-day cooldown for that sender (`friend_cooldown_days`); each key takes at most
  20 new requests per UTC day (`friend_requests_per_target_per_day`). Both answer the generic 404. Banned keys
  never show as online and get no requests.
- Schema version is now 2 (tables `request_cooldowns`, `request_daily`); a version 1 file is upgraded on open. The
  periodic sweep also removes expired cooldowns and old daily counters.
- Open requests older than 30 days are dead at once and deleted by the periodic `sweep_async`; make sure the sweep job runs.
- Friendships, requests and blocks are the only friend data on disk; presence stays in memory (see below).

## Presence and events

- Presence (`POST /v1/presence`) and the event queues (`GET /v1/events`) live in memory only; a restart empties them
  (clients re-send a heartbeat within 45 s and keep polling). Nothing about them is logged or stored, except the
  per-friend "appear offline" list (`POST /v1/friends/hide`): table `presence_hidden`, schema version 3 (a version 1
  or 2 file is upgraded on open), removed with the friendship, a block or `DELETE /v1/me`.
- Limits (config): `presence_ttl_s` 45, `presence_key_per_min` 12 / `presence_key_burst` 3, `presence_max_entries`
  100000 (a new key past it gets `503` until the sweep frees room), `events_wait_max_s` 25, `events_waiters_max` 12000
  (more long-polls get `503`; must be below `http_max_connections`), `events_queue_cap` 64 (oldest dropped), `events_ttl_s` 300, `events_max_keys` 20000
  (events for other keys are dropped), `events_total_max` 200000 queued events in all (the pushing target's oldest goes first),
  `events_waiters_per_addr` 8 (IPv6 by /64), `events_reserved_aged_pct` 20 (share of the waiter cap kept for keys older than
  `new_key_wait_s`), `presence_announce_cooldown_s` 30 (one "came online" fan-out per key per 30 s; `FriendOnline`
  events also coalesce per tag), `events_key_per_min` 60 / `events_key_burst` 20. At most 2 long-polls wait per
  key; the oldest is answered with `[]`. Size `events_waiters_max` below the file-descriptor limit.
- **The periodic sweep must run**: the binary has to call `skypc_server::sweep::spawn(state)` (every 30 s) once it
  serves; it sweeps presence, event queues and `Store::sweep_async`. Tests do not start it.
- Put the reverse proxy's read timeout above 30 s for `/v1/events` (a poll holds 25 s).

### Serving (`main`, `src/run.rs`, `src/http.rs`)

- `skypc-server --config <file.toml>` (no argument: all defaults). It opens the store at `store_path`, starts the periodic
  sweep, serves the API on `http_bind` (plain HTTP/1.1; TLS ends at the reverse proxy) and, with `relay_enabled = true`,
  the relay on `relay_bind` (UDP). It prints only its own bound addresses.
- Every connection carries its peer address (`into_make_service_with_connect_info::<SocketAddr>()`).
- Slow requests: headers within `http_header_timeout_s` (10), an answer within `http_request_timeout_s` (15, `408`);
  `GET /v1/events` gets `events_wait_max_s + 10` (35) instead. Keep the reverse proxy's read timeout above 35 s.
- At most `http_max_connections` (16384) connections; more are closed at accept. Keep it below the file-descriptor
  limit (`LimitNOFILE` of the unit) with room for the store and the relay socket.
  At start the server reads its soft open-file limit (`/proc/self/limits`) and logs one `WARNING: open-file limit
  ...` line if it is below `http_max_connections` + 256. A systemd unit:

  ```ini
  [Unit]
  Description=skypc-server
  After=network-online.target
  Wants=network-online.target

  [Service]
  ExecStart=/usr/local/bin/skypc-server --config /etc/skypc/server.toml
  User=skypc
  LimitNOFILE=65536
  # SIGTERM drains (see "Restart and drain"); give it drain_s plus a margin.
  KillSignal=SIGTERM
  TimeoutStopSec=60
  Restart=on-failure

  [Install]
  WantedBy=multi-user.target
  ```
- Listen backlog `http_listen_backlog` (4096, 1 to 65535): connections the kernel completes and queues before the
  server accepts them, so a burst of reconnects (after a restart, all clients at once) is not reset. Linux caps it at
  `net.core.somaxconn` (4096 by default since kernel 5.4; older kernels 128): check `sysctl net.core.somaxconn` and
  raise it to at least the configured backlog, or the smaller value silently applies. `ss -ltn` shows the backlog in
  effect as Send-Q of the listening socket.
- **Stopping: send SIGTERM** (or SIGINT); the server drains and exits 0. A second signal exits at once (code 1).
  See "Restart and drain" below.
- Watch `Hub::dropped_notices()`: it counts `FriendOnline` fan-outs dropped because the store writer queue was full
  (a counter only; no identities are logged).
- A request, accept or mutual request pushes an event only when it changes something (repeats push nothing); removing or
  blocking a friend, or hiding from one, purges the events each side had queued about the other.
- **Client address.** The per-address caps (`events_waiters_per_addr`, default 8 long-polls per address, IPv6 by /64) and the
  auth address buckets use the connection's peer address. Behind a reverse proxy without `trusted_client_header` /
  `trusted_proxy_source` configured, every client shares the proxy's address and the per-address caps starve everyone: set
  both. Players behind one shared IPv4 (CGNAT, campus, family router) also share these caps; raise
  `events_waiters_per_addr` if that shows up (each client holds at most 2 polls, normally 1).
- A held-back `FriendOnline` (cooldown) is sent by the periodic sweep, so it can lag the cooldown end by up to one sweep interval.

## Party finder

- Listings, join requests, rooms, invitations and relay tickets live in memory only (`src/finder.rs`; routes and every
  answer are in its module docs). A restart empties them; clients re-publish within 15 s. Nothing about them is logged
  or stored. The room table keeps the host's client address buckets (IPv6 by /64 and /48) in memory for the room caps
  only.
- **Minimum client version:** `min_build` (default 0 = no check at all). Above 0, every finder route needs the
  `X-Skypc-Build` header; a lower build number, or no header at all, gets `426 upgrade_required` with a readable
  `message`. Raise it when a release changes the wire format.
- **ROM table:** `known_roms` lists the accepted dumps as `<eu|us|jp>-<SHA-1 of the .nds>`; the default holds the
  three retail dumps (EU `c838a5ad...`, US `5fa96ca8...`, JP `7785138d...`, the SHA-1s the decomp checks its builds
  against). A listing with any other `rom` gets the generic `400 invalid`. Add a revision's hash to the config if
  players report it; an empty list accepts any well-formed id (for tests).
- Titles are preset phrases and tags (`PRESETS`, `TAGS` in `src/finder.rs`), never free text. Append to those tables
  only (clients index them); never reorder or reuse an index.
- Limits (config): `listing_ttl_s` 60 (heartbeat keeps it), one listing per key (a new publish replaces it and takes
  the host's live room along), `listings_max` 20000, `finder_pending_per_listing` 16 from strangers plus
  `finder_pending_friends_reserved` 4 for the host's friends (together below `events_queue_cap`),
  `finder_pending_per_addr48` 4 per listing per address (IPv6 /48), `finder_joins_per_key` 4, `finder_pending_max`
  50000, `join_ttl_s` 30, `ticket_ttl_s` 30, `invite_ttl_s` 30, `rooms_max` 5000, `room_ttl_s` 120,
  `relay_rooms_per_key` 2, `rooms_per_new_key` 1, `relay_rooms_per_addr` 4 (IPv6 /64), `relay_rooms_per_addr48` 8,
  `finder_reserved_aged_pct` 20 (share of `listings_max` and `rooms_max` kept for keys older than `new_key_wait_s`);
  buckets `finder_create_*` 6/min burst 3, `finder_write_*` 60/min burst 20, `finder_read_*` 30/min burst 10, then the
  loose per-address `finder_addr_*` 600/min burst 200.
- **Shared addresses (CGNAT, DS-Lite, campus, mobile carriers):** many players can share one IPv4 address, or one IPv6
  /48 under some carriers. If players report `409 limit` on rooms or `409 busy` on joins while the listing is not
  busy, raise `relay_rooms_per_addr` (rooms per address, default 4), `relay_rooms_per_addr48` (8) and
  `finder_pending_per_addr48` (pending joins per listing per address, 4). The per-key caps stay the real limits.
- **The per-address caps need the real client address.** Behind the reverse proxy, set `trusted_client_header` and
  `trusted_proxy_source`; without them every client shares the proxy's address and the room and pending-join caps per
  address (and per /48) lock everybody out after a handful of rooms.
- New keys (younger than `new_key_wait_s`, 30 min) can only publish friends-only listings, cannot join strangers'
  public listings (`429 too_soon`; friends of the host are exempt) and host one room (friends-only listing or invitation).
- A join request never reserves a slot; only the host's accept makes a ticket (single use, bound to the joiner's key
  hash, 30 s). A refused joiner is remembered for the listing's lifetime: it can ask again but the host is not told.
  Unknown listings, blocked hosts, friends-only listings of non-friends and banned hosts all answer the same
  `404 not_found`: do not make that more helpful.
- **`JoinAccepted` and `Invite` are best effort:** they go through the event queue (5 minutes, 64 per key). A joiner
  that misses `JoinAccepted` simply sees its ticket lapse after 30 s and the slot come free again; it can ask again.
- **Relay protocol (Task 8):**
  - Rooms lapse `room_ttl_s` after the last touch; members are released after `relay_idle_s` (30) without one.
  - After each `Tickets::redeem`, take a `Rooms::toucher(room, key_hash)` (lock-free atomics) and call `touch` at most
    about once per second per member. A reconnect of the same key keeps the member's state, so an older Toucher stays
    valid.
  - `Toucher::touch` returns `false` once the room is closed, removed or lapsed (never revived): drop everyone in it.
  - Poll `Rooms::take_kicks(room)`: `None` means the room is gone (host left, closed, swept, host deleted or banned),
    so drop everyone. `Some(kicks)` lists `(slot, key hash)` to drop; pass each to `Rooms::leave(room, slot, key_hash)`,
    which only removes a matching member, so a stale kick never hits a newcomer.
  - A kicked slot stays held until the kick is taken or for 10 s. Idle kicks are capped at 32 per room (expired holds
    go first); block and ban kicks are never dropped for them (a memory cap of 1024 per room only).
- Locks: listings/joins before rooms/tickets, never the other way; neither is held across an await, a store call, a
  ban check or an event push.
- The periodic sweep (`sweep::spawn`) also sweeps the finder; joiners whose request lapsed hear `join_declined` then,
  idle and banned members are released and queued as kicks. Banned hosts' listings are hidden at once and dropped by
  the next sweep; `DELETE /v1/me` drops everything at once.

## Relay (UDP)

- The wire format and the flow are in `src/relay/wire.rs` and `src/relay/mod.rs`. The relay's port is public and
  published directly; put `notrack` on it in the raw table (no conntrack entries for a flood).
- Spoofed-source floods are not stopped by `notrack` or the cookies: they still reach the worker and compete with
  real handshakes in the slow lane (the per-source sketch runs in the worker, after the queue). If HELLO/JOIN
  answers stall under such a flood, filter upstream (provider or firewall rate limits on the UDP port).
- Nothing is stored for an address before it returns a valid cookie: a HELLO costs one HMAC and is answered with a
  smaller COOKIE. Limits, in order: a fixed-size per-source sketch (no allocation; IPv6 /64 or IPv4 /32
  `relay_hello_per_src_per_s` 20/s, IPv6 /48 or IPv4 /24 `relay_hello_per_48_per_s` 400/s, IPv6 /32 or IPv4 /16
  `relay_hello_per_32_per_s` 4000/s, reset every second),
  then the global `relay_hello_per_s` 100000/s. Cookie secrets are random per 60 s window, in memory only; a
  restart invalidates every cookie (clients send HELLO again, a round trip).
- JOIN/REBIND (Ed25519 verify, X25519): the same sketch scheme (`relay_join_per_src_per_s` 5,
  `relay_join_per_48_per_s` 50, `relay_join_per_32_per_s` 200), then the global `relay_join_global_per_s` 1000/s burst 2000. All refusals look the
  same (`REFUSED`); do not make them more helpful.
- Every member message ends in a 16-byte HMAC-SHA256 tag over the whole datagram (DATA body included) under the
  connection's up key (X25519 + HKDF at JOIN, label 0x01); a wrong tag is dropped before anything changes. Every
  message the relay sends a member (DELIVER, KEEP_ACK, PEER, GONE, REBOUND) is sealed with the down key (label 0x02)
  and a relay counter, so nobody else can fake a kick or a closed room. COOKIE and REFUSED stay
  unauthenticated by design (no session yet); clients take REFUSED as a hint only. WELCOME carries a MAC under the
  new down key (key confirmation), so a blind WELCOME cannot desync a join.
- A REBIND needs the connection's tag (proves the session) and a cookie of the new address (proves the address).
- The relay has no long-term key: a client cannot authenticate the relay itself, so a man in the middle of the
  handshake could stand in for it. The MACs only keep third parties out of a session. Game data is still end-to-end
  AEAD between the players (additional data = version || APP type || from slot || key epoch || APP counter; see
  `docs/superpowers/specs/online-wire.md` section 6), so a fake relay can drop or delay traffic but cannot read or
  alter it.
- Per connection: `relay_conn_pkts_per_s` 200 (burst 400) and `relay_conn_bytes_per_s` 64 KiB/s (burst 1 MiB),
  charged for every authenticated packet, including dropped ones. Per member: `relay_member_share_pct` 60 % of the
  room budget unless the others are idle.
- Per room: 32 KiB/s (`relay_room_bytes_per_s`) with a 64 KiB bucket (`relay_room_bucket_bytes`); the host's
  TRANSFER announce sets a 512 KiB reserve (`relay_room_burst_bytes`) usable only by the host, at most once per
  `relay_transfer_interval_s` (30 s). Forwarded bytes count per recipient with UDP/IP headers (28 IPv4, 48 IPv6).
  Global egress `relay_egress_bytes_per_s` (64 MiB/s) is checked first and refunded if the room refuses.
  Members idle `relay_idle_s` (30) are dropped; a host's drop closes the room.
- The socket reader sorts datagrams into three lanes of `relay_queue_len` (4096) each: fast (known connection and
  address, within `relay_conn_pkts_per_s` per connection, counted without crypto, bad MACs included), slow (HELLO,
  JOIN, REBIND, anything unproven) and demoted (a known connection over its rate). The worker takes 8 fast, then 1
  slow, then 1 demoted item per cycle (an empty lane passes its turn), so a flooding member sheds in its own lane and
  handshakes keep moving. Full lanes shed (`shed_fast`, `shed_slow`, `shed_demoted`).
- Socket buffers: `relay_socket_buffer_bytes` (4 MiB) for receive and send. The kernel caps them at
  `net.core.rmem_max` / `net.core.wmem_max`; raise those on the host, e.g. `sysctl -w net.core.rmem_max=4194304
  net.core.wmem_max=4194304` (persist in `/etc/sysctl.d/`). In a container these are the host's settings.
- The relay never decrypts game data: DATA bodies are the clients' ciphertext (XChaCha20-Poly1305, the format in
  `docs/superpowers/specs/online-wire.md` section 6), forwarded as they are. The wire document is the normative
  client-facing description of the whole protocol (HTTP and UDP); its test vectors are checked by the tests.

### Logs and supervision

- Logs go to stderr as one line per event (`LEVEL target: message`), INFO and above. Every `relay_log_every_s`
  (60) the relay logs its counters (`target skypc::relay`: hello, refused, bad_mac, conn_limited, over_budget,
  forwarded, ..., conns, rooms, shed_fast, shed_slow). Counters only: never an address, port, key or id.
- `main` supervises the sweep, the HTTP server and the relay worker: if any of them ends or panics the process logs
  which and exits non-zero, so the restart policy brings it back. If the relay worker ends its socket reader is
  aborted; if the reader ends the worker fails.

## Capacity (load runs, `./dev server load`)

Measured 2026-12-13 on one **shared vCPU** (AMD Ryzen 9 7900, 6 vCPUs shared with game servers): the whole server on
one thread (relay reader and worker, API, sweep) pinned to the first CPU of the allowed set, the load generator on the
others. The store's SQLite writer is its own thread and not in the server-thread figure. Details and the
abuse results: `docs/superpowers/specs/online-abuse-results.md`.

| Load | Server thread CPU | Delivered | Latency p50 / p99 |
| --- | --- | --- | --- |
| 100 rooms x 4 members, 20 DATA/s of 200 B each (8k in, 12k out pkt/s) | 12 % | 100 % | 0.12 / 1.2 ms |
| 250 rooms (20k in, 30k out pkt/s) | 24 % | 100 % | 0.19 / 1.3 ms |
| 500 rooms (40k in, 60k out pkt/s) | 45 % (re-runs: 42.5 %, 44.0 %) | 100 % (re-run 100 %) | 0.38 / 2.7 ms (re-run 0.34 / 2.2 ms) |
| 1000 rooms, default `relay_egress_bytes_per_s` 64 MiB/s | 83 % | 100 % | 1.3 / 27 ms |
| 1000 rooms, egress cap lowered to 16 MiB/s | 59 % | 53 % (egress cap) | 0.74 / 32 ms |
| 5000 presence sessions (heartbeat 15 s + held long-poll) | 7.5 % (re-run 7.7 %) | 100 % | 0.24 / 0.9 ms |

- The traffic profile (31.5 KiB/s per room) is about ten times what co-op needs; real rooms cost less.
- About 4.5 us of the relay thread per packet (in or out); the thread tops out near 1200 rooms of this profile.
- `relay_egress_bytes_per_s` defaults to **64 MiB/s = 512 Mibit/s, about 537 Mbit/s** of UDP payload plus headers.
  **Operators with less upstream bandwidth must lower it** to what the uplink carries (for example 100 Mbit/s:
  about 11 MiB/s, `relay_egress_bytes_per_s = 11534336`), or the provider drops the excess instead of the relay
  shedding it fairly. It must be non-zero. At this profile 64 MiB/s binds at about 2000 rooms (beyond one core's
  1200), 16 MiB/s at about 530. Watch `egress_limited` in the counter line.
- `events_waiters_max` (12000) is the number of long-polls held at once (one per online client); it must stay below
  `http_max_connections` (16384, validated), which also covers ordinary requests. The per-address (8) and aged-key
  reserve (20 %) rules apply unchanged. **Memory: at most about 32 KiB per online client with its held long-poll**
  (measured 2026-12-13: 5000 sessions raised the process RSS by 161 MiB = 32.2 KiB each, client and server side in one
  process, so the server's own share is lower). 12000 waiters: at most about 380 MiB; size RAM and `LimitNOFILE`
  (one descriptor per connection) for it.
- Ed25519 `verify_strict`: about 35 000 per CPU-second. The global signed-request cap (`auth_global_per_s` 6000) is
  about 17 % of a core in verifies alone. End to end (new connection, parse, body, SHA-256, verify) a forged request
  costs about 50 us, so a flood at the cap is about 30 % of one core.
- RSS: 21 MiB at 500 rooms (whole test process); a 5-minute soak at 500 rooms stayed at 21 MiB (no growth), 43 % CPU, 100 % delivered.

## Restart and drain

- **SIGTERM / SIGINT** start the drain (`src/run.rs`; the handlers are installed before the start, so a signal while
  starting drains too): the API stops accepting, requests in flight finish (at most `drain_s`), waiting long-polls
  answer `[]` at once; the relay refuses new JOINs and RESUMEs and sends every member a fresh resume credential and a
  sealed DRAIN announcing `drain_s`. The relay keeps relaying for exactly that long (the number is true), then sends
  every member a sealed GONE(restart) and stops; then the sweep stops and the store's writer is flushed (WAL
  checkpoint). Exit code 0. So a stop takes `drain_s` (20 s) while relay members are connected; with none (or once
  the last one is gone) the relay stops at once. A second signal exits at once (code
  1) without the rest of the drain. Give the service manager a stop timeout above `drain_s` + 5 s (e.g.
  `TimeoutStopSec=30`, `docker stop -t 30`). The drain's bursts to all members are paced (they wait for the socket).
- **Rooms survive a restart without any room state on disk.** Each relay member holds a credential (an HMAC with the
  resume secret over room id, slot, guest slots, the listing flag, expiry, its key hash and, for the host, the key
  hashes of the guests connected when it was made). After the restart the host's RESUME re-makes the room (same id)
  after the same checks as a new room: registered and not banned, the per-key and per-address room caps and
  `rooms_max`, and the host's blocks from the store. Then only the roster's guests can re-attach, each within 60 s,
  except keys blocked in the store and keys on the kicked list the host's RESUME carries (signed by the host; it only
  takes guests out; every listed key is blocked in the resumed room, in the roster or not, so no invitation, join or
  auto-accept brings it back). What holds exactly: a guest kicked by an honest host stays out (the host's kicked list, and the
  credential the host gets in the KICK's own answer no longer lists it); a blocked, banned or deleted key is refused; a
  kicked or departed guest cannot replay its credential into the live room. A host that resumes with an older
  credential and leaves a kick off its list can re-admit that guest (its own decision, as an invitation would be), and a
  host can re-make a room it closed itself while its credential lives (10 minutes). A listing's room is re-linked to the
  host's listing (the next one it publishes), not doubled. Credentials live `resume_credential_ttl_s` (600) after
  their last refresh (every half of it while connected).
- Host RESUMEs wait for their block lookup in the store: at most `resume_jobs_max` (256) at once, each at most
  `resume_lookup_timeout_ms` (5000 ms); over either, REFUSED (the client retries, see the wire document).
- **The resume secret**: by default `resume.key` next to the store (`store_path`'s directory); set
  `resume_secret_path` to put it elsewhere. Created on first start: 32 random bytes written to a temporary file (0600),
  synced, renamed into place, directory synced. An empty file (a crash while creating it) is replaced with a new secret
  (logged). The file must be a regular file (no symbolic link) readable only by its owner and exactly 32 bytes. If it
  cannot be used (or the store is `:memory:`) the server **logs a warning and starts with a random secret**: rooms then
  do not survive a restart (players reconnect through the finder). It is never logged. **Back it up with the store** if
  rooms should survive a restore.
- **Revoking every credential**: stop the server, delete (or replace) the secret file, start it. All rooms then end at
  the restart.
- Config: `drain_s` (20), `resume_credential_ttl_s` (600), `resume_secret_path` (unset: next to the store),
  `resume_jobs_max` (256), `resume_lookup_timeout_ms` (5000).
