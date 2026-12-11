# SkyPC online server (Rust), plan 1: the server

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A Rust binary `skypc-server` with signed-request identity and `Name#number` tags, friends and presence, a party finder, and an encrypted-traffic UDP relay, hardened for the open internet.

**Architecture:** One tokio process, two doors: an HTTPS/HTTP API (axum) and a UDP relay socket. Persistent data (keys, tags, friends, blocks, reports) in SQLite behind a single writer; everything live (presence, listings, rooms, nonces, buckets) in memory with caps and expiry. All time goes through an injectable `Clock`. The relay never decrypts game packets.

**Tech Stack:** Rust stable, tokio, axum, ed25519-dalek 2, hmac + sha2, rusqlite (bundled), serde/serde_json, tracing, cargo-deny, cargo-audit, cargo-fuzz; a Rust test client uses chacha20poly1305 and crypto_box.

**Spec:** `docs/superpowers/specs/2026-12-11-online-server-design.md` (its last two sections supersede earlier text). This is plan 1 of 2: the **client** (libsodium, online menu at the well, friend menu, relay transport, key storage) gets its own plan after the server's wire formats are fixed (Task 9 ends with them frozen in `docs/superpowers/specs/online-wire.md`).

## Global Constraints

- `#![forbid(unsafe_code)]`; `clippy::unwrap_used`, `expect_used`, `indexing_slicing`, `panic` denied in non-test code (parsers especially).
- Dependencies GPL-3-compatible only, each with a row in `docs/LICENSING.md`; `cargo deny check` and `cargo audit` clean.
- No IP addresses on disk or in logs; logs may hold a daily-rotating keyed hash of the address. No game data, no saves.
- Signed string: domain prefix + version, audience, method, path **and query**, body hash, timestamp, nonce, key id; `verify_strict`; clock skew 60 s; nonce window >= skew.
- Relay: cookie handshake with HELLO padded to the reply size (never a larger reply to an unproven address); replay window 1024 counters; room 32 KiB/s sustained; at most 4 players per room, 2 rooms per key, 4 per address; idle member dropped after 30 s; control messages never carry addresses.
- Tags: 4-digit number 1000-9999, at most 9000 owners per name, freed numbers quarantined 60 days, display name rename once per 30 days, one tag per key; friends 200, requests 50 sent / 50 received; presence TTL 45 s; listing TTL 60 s, one per player; new keys wait 30 min before friend requests or public listings.
- Launch without a CDN: the trusted client-address header and its source are config values, off by default.
- Every task is built and tested through `./dev` (rootless podman, image `skypc-dev`); one heavy build at a time (6 shared vCPUs).

## Review Focus

1. A request replayed after a server restart (nonce memory is gone): refused by the process-start timestamp rule (Task 3).
2. A client with a clock 10 minutes off: gets the server time in the error and can retry successfully (Task 3).
3. Two players behind one shared IPv4 (CGNAT) both registering and playing: not locked out (Task 2, 4).
4. A joiner reserving every slot of a listing without the host accepting: at most one pending join per listing per joiner, none committed before accept (Task 7).
5. A UDP packet flood from forged addresses: no state created, no reply larger than the request (Task 8, 11).

---

## File structure (new crate `server-rs/` in the `port` repo, branch `online`)

| File | Responsibility |
|---|---|
| `Cargo.toml`, `deny.toml`, `rust-toolchain.toml` | Dependencies, licence/advisory policy, pinned stable |
| `src/main.rs` | CLI (`serve`, `backup`, `ban`), wiring, SIGTERM drain |
| `src/config.rs` | `Config` from file and flags, all limits |
| `src/clock.rs` | `Clock` trait, `SystemClock`, `TestClock` |
| `src/limits.rs` | `TokenBucket`, `KeyedLimiter<K>` with caps and sweep |
| `src/auth.rs` | Canonical string, signature check, `NonceWindow`, `AuthedKey` extractor |
| `src/store.rs` | SQLite schema, single-writer task, queries |
| `src/tags.rs` | Name charset, normalisation, number assignment, quarantine, rename |
| `src/register.rs` | PoW challenge and `POST /v1/register`, `DELETE /v1/me` |
| `src/friends.rs` | Friends, requests, blocks |
| `src/presence.rs` | Presence map, `GET /v1/events` long-poll hub |
| `src/finder.rs` | Listings, join requests, accept, tickets |
| `src/relay/{wire,session,replay,room,serve}.rs` | UDP packets, cookie, sessions, replay window, rooms, socket loop |
| `src/moderation.rs` | Reports, key bans, in-memory address bans |
| `tests/` | Integration harness (`harness.rs`), abuse and load tests |
| `fuzz/` | `cargo fuzz` targets per parser |
| `Dockerfile`, `docs/` | Image, run-book, wire doc |

---

### Task 1: Toolchain and crate skeleton

**Files:** Create `server-rs/{Cargo.toml,rust-toolchain.toml,deny.toml,src/main.rs,src/lib.rs}`; Modify `tools/docker/Dockerfile` (add rustup stable, `cargo-deny`, `cargo-audit`, `cargo-fuzz` needs nightly: install a nightly toolchain only for fuzz), `dev` (new `./dev server <cargo args>`), `docs/LICENSING.md`.

**Interfaces:** Produces: `./dev server test|build|clippy|deny`, a `skypc_server` library crate (`src/lib.rs`) that tasks 2-11 extend.

- [ ] **Step 1: Write the failing test** `server-rs/tests/smoke.rs::binary_prints_version` runs `skypc-server --version` and expects `skypc-server 0.1.0`.
- [ ] **Step 2:** Run `./dev server test` before the toolchain exists. Expected: FAIL (cargo not found).
- [ ] **Step 3:** Add the toolchain to the dev image, the `./dev server` command, the crate with `forbid(unsafe_code)` and the lint table; `main.rs` parses `--version`.
- [ ] **Step 4:** Run `./dev server test`, `./dev server clippy` (`-D warnings`), `./dev server deny`. Expected: all pass.
- [ ] **Step 5:** Commit `server: rust crate skeleton and ./dev server`.

### Task 2: Config, Clock, limiters

**Files:** Create `src/{config.rs,clock.rs,limits.rs}`; Test `src/limits.rs` unit tests.

**Interfaces:** Produces: `trait Clock { fn now_ms(&self) -> u64 }`; `TestClock::advance(ms)`; `struct TokenBucket::new(rate_per_s: f64, burst: f64)` with `fn take(&mut self, now_ms: u64, cost: f64) -> bool`; `struct KeyedLimiter<K: Hash+Eq>` with `fn new(rate, burst, max_keys)`, `fn allow(&self, key: &K, now_ms: u64, cost: f64) -> bool` (evicts oldest when above `max_keys`, never grows unbounded); `Config` with every limit from Global Constraints as a named field with that default, loadable from TOML.

- [ ] **Step 1:** Tests `bucket_refills_with_time`, `keyed_limiter_caps_memory` (insert 100k keys with `max_keys = 1000`, assert `len() <= 1000`), `shared_ipv4_gets_loose_ceiling_but_distinct_keys_are_independent`.
- [ ] **Step 2:** Run `./dev server test limits`. Expected: FAIL (items undefined).
- [ ] **Step 3:** Implement the three modules; `Config::default()` equals the Global Constraints values; unknown TOML keys are an error.
- [ ] **Step 4:** Run `./dev server test`. Expected: PASS.
- [ ] **Step 5:** Commit `server: config, clock and bounded rate limiters`.

### Task 3: Signed requests

**Files:** Create `src/auth.rs`; Test `tests/auth.rs`.

**Interfaces:** Consumes: `Clock`, `KeyedLimiter`. Produces: `fn canonical(audience:&str, method:&str, path_and_query:&str, body:&[u8], ts_ms:u64, nonce:&[u8;16], key_id:&[u8;8]) -> Vec<u8>`; `struct NonceWindow::new(skew_ms:u64, started_ms:u64)` with `fn check(&mut self, ts_ms:u64, nonce:&[u8;16], now_ms:u64) -> Result<(),AuthError>`; `enum AuthError { BadSignature, Skew{server_ms:u64}, Replay, TooOld, UnknownKey }` mapped to 401 with the server time in body and an `X-Server-Time` header; axum extractor `AuthedKey(pub [u8;32])`. Check order: address bucket, size and parse, key lookup, verify.

- [ ] **Step 1:** Tests: `valid_signature_accepted`, `query_string_is_signed` (changing `?build=` breaks it), `replayed_nonce_rejected`, `timestamp_before_process_start_rejected` (Review Focus 1), `clock_ten_minutes_off_gets_server_time_and_retry_works` (Review Focus 2), `non_strict_signature_rejected`, `wrong_audience_rejected`.
- [ ] **Step 2:** Run `./dev server test auth`. Expected: FAIL.
- [ ] **Step 3:** Implement; use `verify_strict`; the nonce map is capped and swept.
- [ ] **Step 4:** Run tests. Expected: PASS.
- [ ] **Step 5:** Commit `server: signed requests`.

### Task 4: Store, tags, registration, deletion

**Files:** Create `src/{store.rs,tags.rs,register.rs}`; Test `tests/register.rs`, `src/tags.rs` unit tests.

**Interfaces:** Consumes: Task 3 extractor. Produces: `Store::open(path)->Store` with one writer task; `struct Tag{ name:String, number:u16 }` (`Display` as `Name#1234`); `fn normalise_name(raw:&str, region:Region)->Result<String,NameError>` (allowed charset per region, NFKC, no look-alikes); `Store::assign_tag(key:[u8;32], name:&str, now_ms)->Result<Tag, TagError{NameFull,KeyHasTag,Invalid}>`; `GET /v1/register/challenge -> {server_ms, difficulty, mac}`; `POST /v1/register {name, pow}` signed by the registering key (proof of possession) -> `{tag}`; `POST /v1/me/rename`; `DELETE /v1/me` (removes everything except reports for 30 days).

- [ ] **Step 1:** Tests: `tag_number_in_range_and_unique_per_name`, `name_full_after_9000`, `look_alike_name_rejected`, `freed_number_quarantined_60_days`, `second_tag_for_same_key_refused`, `register_requires_valid_pow_covering_challenge_and_pubkey`, `precomputed_pow_for_old_challenge_rejected`, `two_keys_behind_one_ip_both_register` (Review Focus 3), `delete_me_removes_friends_and_tag`, `rename_once_per_30_days`.
- [ ] **Step 2:** Run `./dev server test register tags`. Expected: FAIL.
- [ ] **Step 3:** Implement; PoW difficulty rises when the registration rate exceeds the config limit; new keys record `created_ms` for the 30-minute gate.
- [ ] **Step 4:** Run tests. Expected: PASS.
- [ ] **Step 5:** Commit `server: tags and registration`.

### Task 5: Friends and blocks

**Files:** Create `src/friends.rs`; Test `tests/friends.rs`.

**Interfaces:** Consumes: store, auth. Produces: `POST /v1/friends/request {tag}`, `/accept {tag}`, `/remove {tag}`, `/block {tag}`, `GET /v1/friends -> [{tag, status, last_seen_s}]` (status only for accepted friends and not blocked). Errors are generic (the same answer for unknown and blocked tags).

- [ ] **Step 1:** Tests: `request_then_accept_makes_mutual`, `caps_200_friends_50_pending`, `new_key_cannot_request_in_first_30_minutes`, `blocked_user_sees_nothing_and_cannot_request`, `unknown_and_blocked_tag_answers_identically`.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement against the store; limits per key first, loose per address.
- [ ] **Step 4:** Run. Expected: PASS.
- [ ] **Step 5:** Commit `server: friends and blocks`.

### Task 6: Presence and events

**Files:** Create `src/presence.rs`; Test `tests/presence.rs`.

**Interfaces:** Produces: `POST /v1/presence {status: Offline|Online|Town|Dungeon(u8)|Joinable, hidden:bool}` (TTL 45 s via `Clock`); `GET /v1/events?wait=25` long-poll returning queued `Event` JSON (`FriendRequest{tag}`, `FriendOnline{tag}`, `JoinRequest{id, tag?}`, `Invite{room, tag}`); `struct Hub::push(key:[u8;32], Event)` with a per-key queue cap (64, oldest dropped).

- [ ] **Step 1:** Tests: `presence_expires_after_45s` (TestClock), `hidden_player_appears_offline`, `event_delivered_to_waiting_poll_immediately`, `queue_capped_at_64`, `non_friend_never_sees_status`.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement with `tokio::sync::Notify` per key, all maps capped and swept.
- [ ] **Step 4:** Run. Expected: PASS.
- [ ] **Step 5:** Commit `server: presence and event long-poll`.

### Task 7: Party finder and join consent

**Files:** Create `src/finder.rs`; Test `tests/finder.rs`.

**Interfaces:** Consumes: presence Hub, store. Produces: `POST /v1/listings {preset: u8, tags: Vec<u8>, place: u8, slots: u8, build: String, rom: String, show_tag: bool, friends_only: bool}` (preset phrases from a fixed table, no free text); `GET /v1/listings?build=&place=` (<= 50, shuffled within the page); `POST /v1/listings/{id}/join` -> `202 {pending_id}` and `JoinRequest` event to the host; `POST /v1/joins/{pending_id}/answer {accept:bool}` (host) -> joiner receives `JoinAccepted{ticket:[u8;16]}` event; ticket is a random 128-bit single-use token stored in the room's pending table, bound to the joiner's key hash; `POST /v1/rooms {listing_id|invite_tag}` creates the room (<= 2 per key); minimum client version check (`426` with a readable message).

- [ ] **Step 1:** Tests: `listing_expires_after_60s`, `one_listing_per_player`, `join_creates_no_ticket_until_host_accepts`, `joiner_has_at_most_one_pending_join_per_listing`, `joiner_cannot_reserve_all_slots` (Review Focus 4), `ticket_bound_to_joiner_and_single_use`, `blocked_cannot_join`, `old_build_refused_with_message`, `listing_has_no_address_fields` (serialise and assert).
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement; join requests expire after 30 s.
- [ ] **Step 4:** Run. Expected: PASS.
- [ ] **Step 5:** Commit `server: party finder`.

### Task 8: Relay core (wire, cookie, replay, rooms)

**Files:** Create `src/relay/{wire.rs,session.rs,replay.rs,room.rs,serve.rs}`, `fuzz/fuzz_targets/relay_wire.rs`; Test `tests/relay.rs`, unit tests in each file.

**Interfaces:** Consumes: Clock, limiters, finder's pending-ticket table. Produces: `wire::parse(buf:&[u8]) -> Result<Packet<'_>, WireError>` (exact length checks, no panics) with `Packet::{Hello{pad:usize}, Join{cookie:[u8;16], ticket:[u8;16], sig:[u8;64]}, Data{conn:[u8;16], counter:u64, body:&[u8]}, Keep{conn}, Leave{conn}, Kick{conn, slot:u8}}`; `Cookie::make(secret:&[u8;32], addr:&SocketAddr, window:u64)->[u8;16]` (HMAC); `ReplayWindow::new(1024)` with `fn accept(&mut self, counter:u64)->bool`; `serve(sock:UdpSocket, state:Arc<Relay>)`. A `Join` is valid when the cookie matches the source address and the signature over (cookie || ticket) verifies with the joiner key bound to the ticket. Member packets are accepted only from the (connection id, source address) that proved itself; a changed address needs a fresh cookie and signature. Control messages carry slot numbers and tags only.

- [ ] **Step 1:** Tests: `hello_reply_never_larger_than_hello`, `forged_address_flood_creates_no_state` (10^5 HELLOs, assert room/session counts unchanged and allocator-visible map sizes zero) (Review Focus 5), `replay_window_accepts_reordering_within_1024_and_rejects_duplicates`, `join_with_wrong_key_signature_rejected`, `ticket_single_use`, `data_from_other_address_dropped`, `address_change_requires_new_cookie`, `kick_removes_member_and_blocks_rejoin`, `control_messages_contain_no_addresses`, `room_rate_limit_32kib_s_with_save_burst`, `idle_member_dropped_after_30s`, `fan_out_counts_against_budget`; fuzz target `relay_wire` runs 60 s without a panic.
- [ ] **Step 2:** Run `./dev server test relay`. Expected: FAIL.
- [ ] **Step 3:** Implement; the cookie window is 60 s with one previous window accepted; `serve` uses bounded channels and sheds load when full.
- [ ] **Step 4:** Run `./dev server test relay` and `./dev server fuzz relay_wire -- -max_total_time=60`. Expected: PASS, no crashes.
- [ ] **Step 5:** Commit `server: encrypted-traffic relay core`.

### Task 9: Resume, drain, wire doc, Rust test client

**Files:** Create `src/relay/credential.rs`, `tests/client.rs` (a Rust client implementing the host/guest session: `crypto_box_seal` of the session key to the guest's certified X25519 key, XChaCha20-Poly1305 packets with the counter as nonce and the header as AD), `docs/superpowers/specs/online-wire.md`; Modify `src/main.rs` (SIGTERM drain).

**Interfaces:** Produces: `Credential::mint(hmac_key, room, slot, key_hash, expiry)->[u8;48]` and `verify`; on restart the relay recreates a room from the first valid credential; `drain(grace_s)` stops new rooms, announces, closes after the grace period. The wire doc freezes every packet and endpoint (the client plan's input).

- [ ] **Step 1:** Tests: `room_survives_restart_via_credentials` (restart the in-process relay between two packets; the client session keeps decrypting), `expired_credential_rejected`, `drain_refuses_new_rooms_but_keeps_existing`, `two_players_exchange_encrypted_packets_through_relay_and_server_cannot_read_them` (assert the server-side recorded bytes never contain the plaintext).
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement; write `online-wire.md` from the code (types, sizes, byte order, error codes).
- [ ] **Step 4:** Run. Expected: PASS.
- [ ] **Step 5:** Commit `server: resume, drain, test client, wire doc`.

### Task 10: Moderation, reports, bans

**Files:** Create `src/moderation.rs`; Modify `src/main.rs` (`skypc-server ban <tag|key>`, `ban-addr <cidr> <hours>`); Test `tests/moderation.rs`.

**Interfaces:** Produces: `POST /v1/reports {tag?, session_with:[u8;8]?, reason:u8}` (keeps reported key, listing preset, time, reporter key for 30 days, then deleted; survives `DELETE /v1/me`); `Moderation::ban_key`, `ban_addr(cidr, until_ms)` (memory only); banned keys fail auth with a generic error; the admin command talks to the running process over a local Unix socket with file mode 0600.

- [ ] **Step 1:** Tests: `report_kept_30_days_then_deleted`, `report_survives_account_deletion`, `banned_key_cannot_register_again_with_same_key`, `address_ban_expires_and_is_not_persisted` (restart clears it), `report_requires_authentication_and_is_rate_limited`.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement; reports counted per reporter key.
- [ ] **Step 4:** Run. Expected: PASS.
- [ ] **Step 5:** Commit `server: moderation`.

### Task 11: Abuse and load harness

**Files:** Create `tests/{harness.rs,abuse.rs,load.rs}`; `docs/superpowers/specs/online-load-results.md`.

**Interfaces:** Produces: `Harness::start(Config)->Harness` (in-process server on loopback ports, `TestClock`), simulated clients (honest and hostile); `./dev server load` prints verifies per second.

- [ ] **Step 1:** Tests in `abuse.rs`: `garbage_and_oversized_bodies_get_4xx_and_server_stays_up`, `slow_request_times_out`, `many_registrations_raise_pow_difficulty`, `hostile_flood_does_not_starve_honest_client` (honest client latency stays under 200 ms while 2000 req/s of garbage runs), `no_address_ever_appears_in_logs_or_sqlite` (scan both after a full scenario). `load.rs`: 5000 presence sessions and 500 rooms.
- [ ] **Step 2:** Run. Expected: FAIL until all earlier tasks are integrated.
- [ ] **Step 3:** Implement the harness; write measured numbers into `online-load-results.md` (including Ed25519 verifies per second on 1 vCPU).
- [ ] **Step 4:** Run `./dev server test --release abuse load`. Expected: PASS, results file filled.
- [ ] **Step 5:** Commit `server: abuse and load tests`.

### Task 12: Image, run-book, licensing

**Files:** Create `server-rs/Dockerfile` (static musl build, non-root, read-only rootfs, no capabilities, memory and pid limits, one data volume), `server-rs/docs/RUNBOOK.md` (nftables `notrack` for the UDP port, reverse proxy example for the API, backups of SQLite with `skypc-server backup`, SIGTERM drain, abuse run-book, privacy note); Modify `docs/LICENSING.md`, `docs/COOP.md` (relay section points at the new server), `docs/EOS_STATUS.md`.

**Interfaces:** Produces: image `skypc-server`; `skypc-server backup <db> <out>`.

- [ ] **Step 1:** Test `tests/image.rs` (ignored by default, run by `./dev server image-test`): build the image, start it with a read-only root, call `/healthz` on the private address, send one signed request, `SIGTERM`, assert exit 0 within 35 s.
- [ ] **Step 2:** Run. Expected: FAIL (no image).
- [ ] **Step 3:** Write the Dockerfile, run-book and docs; add licence rows for every crate in `Cargo.lock` direct dependencies.
- [ ] **Step 4:** Run `./dev server image-test`, `./dev server deny`. Expected: PASS.
- [ ] **Step 5:** Commit `server: image, run-book, licensing`.

---

## Self-review

- **Spec coverage:** identity and tags (3, 4), friends and presence (5, 6), finder, tickets, host consent (7), relay, replay, cookie, no-address control messages, bandwidth (8), resume and drain (9), reports and bans (10), abuse and load (11), image, firewall notes, privacy, licensing (12), toolchain (1), limits (2). Client work is explicitly plan 2. The CDN is out at launch; config keeps the trusted-header option (Task 2).
- **Types:** `Clock`, `KeyedLimiter`, `AuthedKey([u8;32])`, `Tag`, `Hub::push`, `Packet` variants are defined once and reused by name.
- **Proportion:** each task is signatures, test names and values only.
