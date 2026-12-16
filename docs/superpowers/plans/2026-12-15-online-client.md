# Online client (plan 2) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The game talks to the Rust online server (`server-rs/`): an account with a `Name#1234` tag, friends and presence, a party finder, and co-op over the encrypted relay, reached from an Online window on the start screen.

**Architecture:** A new `game/src/skyonline/` library of pure, socket-free pieces (wire formats, end-to-end crypto, identity, signed HTTP API client, relay state machine), each tested against the vectors in the wire doc; a service thread that runs presence/events/listings; a `Carrier` that gives `netplay::Session` the relay + E2E transport it already knows how to use; and a RmlUi Online window. An interop test runs the C++ client against the real server binary.

**Tech Stack:** C++20, libsodium (ISC), the existing `http::send` (curl/WinHTTP), SDL3 + RmlUi UI, CMake tests under `tests/`, `./dev port build|test`, `./dev server build`.

**Spec:** `docs/superpowers/specs/2026-12-11-online-server-design.md` (see "Client work" and the revisions), the **normative wire doc** `docs/superpowers/specs/online-wire.md` (all byte layouts, KDF labels, timing rules, test vectors in section 8), `docs/COOP.md` (netplay/seamless). The Rust test client `server-rs/tests/testclient/mod.rs` implements all of it and is the executable reference: when this plan and the wire doc disagree, the wire doc wins; when the wire doc and the server disagree, the server's tests win.

## Global Constraints

- Every byte layout, label, limit and retry schedule comes from `online-wire.md`; do not reinvent. Section 8 vectors are asserted byte for byte.
- libsodium is the only crypto library (new dependency; ISC; add its row to `docs/LICENSING.md` in the same task). No hand-written crypto primitives. No other new dependency.
- The game keeps one HTTP path: `http::send` (system curl / WinHTTP). No new network library; relay traffic is plain UDP sockets as in `netplay_session.cpp`.
- All network work runs off the game thread; the game thread only reads snapshots and posts commands (same rule as `online.hpp`). Nothing here may block a frame.
- The identity secret key lives in the data folder in its own file (user-only access: mode 0600; Windows user-only ACL), never in `settings.ini`, a save, a log, a bug report or a screenshot. Never log keys, tickets, credentials or session keys.
- Clients pin the **Ed25519 identity key per tag** (trust on first use), warn when it changes, and refuse that tag's room joins until the player decides.
- E2E rules of section 6 are mandatory: a fresh X25519 pair for **every JOIN**; persisted E2E state written atomically with a checksum, the counter persisted ahead of use (mark `c - 1 + 1024`); a SESS is taken only for a strictly newer epoch; a sender's counter returns to 1 only with a new epoch; `epoch` jumps above `2^16` over the highest accepted are ignored; the guest leaves and rejoins after ~10 s without a usable SESS.
- Client timing rules of section 7: presence every 30 s; one `GET /v1/events?wait=25` always open (HTTP read timeout above 35 s); backoff 1 s doubling to 30 s with jitter after errors, `Retry-After` honoured, on `429`/`503` at least 1 s doubling to 60 s; never a tight retry loop, in particular not on `401 unauthorized`; warm-up `401 clock` **with** `Retry-After` is waited out and does not change the clock offset; `401 clock` without it sets the offset from `X-Server-Time` and retries once; relay KEEP after 10 s of silence, reconnect after 3 unanswered KEEPs.
- Sealed relay messages (WELCOME, DELIVER, KEEP_ACK, PEER, GONE, REBOUND, CREDENTIAL, DRAIN) act on nothing until exact length, MAC (constant time) and relay counter all pass. COOKIE and REFUSED are hints only.
- No addresses of the real server, no keys or secrets in the repo (public repo). The server address is a setting; the build default stays empty until the owner deploys one. The UI states that the server and relay see the player's IP address (not stored), that other players never get it (all game traffic goes through the relay), and that the account key identifies the player until deleted.
- A reported player or kicked player is handled by the host/relay as the wire doc says; the UI never offers free chat or free-text titles (preset phrases only).
- Tests: add each new test as a `tests/CMakeLists.txt` target (pattern of `test_netplay`), run with `./dev port test -R <name>`; the full `./dev port test` stays green. `./dev port build` first when sources changed. Never run two heavy builds at once.
- Commit per task in the `online` worktree: `git -c user.name=ndillenberger -c user.email=dillen@aio.rest commit ...`; implementers use the trailer `Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>`. Do not push.

## Review Focus

Failure modes the spec implies but no single task's happy path covers; each has a test in the task named.

1. The player's clock is wrong by minutes (`401 clock`; offset correction; warm-up `Retry-After`). Task 5, 6.
2. The key file is missing, truncated, unreadable or replaced by another player's file; a recovery file import. Task 4.
3. The game crashes or is killed between sending a packet and writing its counter (nonce reuse). Task 3.
4. The server restarts mid-session (DRAIN, GONE(7), warm-up, RESUME with the credential) and a room outlives it. Task 7, 9.
5. A friend's key changes (pin mismatch), a name with accents/non-ASCII, a 426 `upgrade_required` answer (readable message, no loop). Task 4, 5, 10.
6. The relay is unreachable, replies are forged or replayed, or the ticket was spent by a lost WELCOME (new ticket, new cookie). Task 7.

---

## File structure

New (all under `game/src/skyonline/` unless stated; namespace `skyonline`):

| File | Responsibility |
| --- | --- |
| `crypto.hpp/.cpp` | thin typed wrappers over libsodium: sha256, hmac-sha256, ed25519 sign/verify_strict, x25519, hkdf-style KDF of the wire doc, sealed box, xchacha20poly1305, random, constant-time compare |
| `wire.hpp/.cpp` | canonical request string, relay datagram builders/parsers, key schedule, replay window |
| `e2e.hpp/.cpp` | KEYX/SESS/APP, epochs, session state with atomic persistence |
| `identity.hpp/.cpp` | key file, recovery export/import, per-tag pins |
| `json.hpp/.cpp` | small strict JSON reader/writer for the API bodies |
| `api.hpp/.cpp` | signed requests, clock offset, retries/backoff, registration with proof of work, all routes as typed calls |
| `service.hpp/.cpp` | the background thread: presence, events, listing heartbeat, snapshots for the UI |
| `relay_client.hpp/.cpp` | socket-free relay session state machine (handshake, counters, sealed checks, KEEP, resume, rebind) |
| `relay_link.hpp/.cpp` | UDP socket pump + relay client + E2E = a `netplay::Session::Carrier` |
| `game/src/ui/online_window.hpp/.cpp` | the Online window |
| `tests/test_online_*.cpp`, `tests/online_interop.cpp`, `tools/online_interop.sh`, `tests/online_ui.txt` | tests |

Modified: `game/CMakeLists.txt`, `third_party/CMakeLists.txt`, `tests/CMakeLists.txt`, `game/src/http.hpp/.cpp` (timeout), `game/src/settings.hpp/.cpp`, `game/src/main.cpp` (`connect_coop`, service lifetime), `game/src/netplay_session.cpp` (old relay removed in Task 11), `docs/LICENSING.md`, `docs/COOP.md`, `docs/EOS_STATUS.md`, `docs/HANDOFF.md`, `docs/USER_CHECKS.md`.

---

### Task 1: libsodium and the crypto wrappers

**Files:**
- Modify: `third_party/CMakeLists.txt`, `game/CMakeLists.txt`, `tests/CMakeLists.txt`, `docs/LICENSING.md`
- Create: `game/src/skyonline/crypto.hpp`, `crypto.cpp`, `tests/test_online_crypto.cpp`

**Interfaces:**
- Produces (`namespace skyonline`; `using Bytes = std::vector<std::uint8_t>`; fixed arrays as `std::array<std::uint8_t,N>`):
  - `bool crypto_init()` (sodium_init once; false = refuse to go online)
  - `Bytes sha256(const Bytes&)`; `std::array<u8,32> sha256_32(const std::uint8_t*, size_t)`
  - `std::array<u8,32> hmac_sha256(const Bytes& key, const Bytes& msg)`
  - `struct Ed25519Keys { std::array<u8,32> pub; std::array<u8,64> secret; }`; `Ed25519Keys ed25519_from_seed(const std::array<u8,32>&)`; `Ed25519Keys ed25519_generate()`; `std::array<u8,64> ed25519_sign(const Ed25519Keys&, const Bytes&)`; `bool ed25519_verify(const std::array<u8,32>& pub, const Bytes& msg, const std::array<u8,64>& sig)` (**strict**: rejects small-order keys and non-canonical signatures)
  - `std::array<u8,32> x25519_public(const std::array<u8,32>& secret)`; `bool x25519_shared(const std::array<u8,32>& secret, const std::array<u8,32>& other_pub, std::array<u8,32>& out)` (false for an all-zero result)
  - `Bytes seal_box(const Bytes& msg, const std::array<u8,32>& to_pub)`; `bool open_seal(const Bytes& sealed, pub, secret, Bytes& out)`
  - `Bytes aead_seal(key, nonce24, ad, plaintext)`; `bool aead_open(key, nonce24, ad, ciphertext, Bytes& out)` (xchacha20poly1305_ietf)
  - `void random_bytes(std::uint8_t*, size_t)`; `bool ct_equal(const std::uint8_t*, const std::uint8_t*, size_t)`
- Consumes: wire doc section 8 vectors.

- [ ] **Step 1: Write the failing test** `tests/test_online_crypto.cpp` with target `test_online_crypto` (CMake: sources `game/src/skyonline/crypto.cpp`, link libsodium, `add_test(NAME online_crypto ...)`). Assertions from the wire doc section 8, copied as hex strings: Ed25519 seed `00..1f` gives `ed25519.public`; `sha256` of body `{"tag":"Misty#1234"}` equals `http.body_sha256`; `ed25519_sign(http.canonical)` equals `http.sig`; `x25519_public(33 x32)` equals `relay.client_eph`; `x25519_shared(33x32, relay.relay_eph)` equals `relay.shared`; `aead_seal` with the `e2e.app` inputs (key `99`x32, from slot 1, epoch 1, counter 1, plaintext `hello`, nonce and AD as section 6 defines) equals the ciphertext tail of `e2e.app`; `open_seal` of `e2e.sealed` with RFC 7748 Bob's secret (`5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb`) returns `session key here 32 bytes long!!`; `ed25519_verify` rejects a signature with a flipped bit and a small-order public key (all-zero key).
- [ ] **Step 2: Run** `./dev port build && ./dev port test -R online_crypto`. Expected: build fails (no crypto.hpp).
- [ ] **Step 3: Add libsodium.** In `third_party/CMakeLists.txt` fetch libsodium through a pinned-commit CMake wrapper (`FetchContent`, like SDL3/RmlUi in the same file; static, no tests, no installs; pick the wrapper that builds upstream libsodium at a pinned release tag and record its URL and commit in a comment and in `docs/LICENSING.md`), exposing a target `sodium`. Link `skypc` and the test to it. Add the LICENSING row (ISC for libsodium; the wrapper's own licence; obligations: ship the notice).
- [ ] **Step 4: Implement the wrappers** in `crypto.cpp` over libsodium calls (`crypto_hash_sha256`, `crypto_auth_hmacsha256`, `crypto_sign_ed25519_*` + `crypto_sign_verify_detached` preceded by an explicit small-order/canonical check (libsodium's verify already rejects non-canonical `S` and small-order `R`/`A`; assert both with the tests), `crypto_scalarmult_curve25519` (reject all-zero), `crypto_box_seal`/`_seal_open`, `crypto_aead_xchacha20poly1305_ietf_*`, `randombytes_buf`, `sodium_memcmp`).
- [ ] **Step 5: Run** `./dev port test -R online_crypto`. Expected: PASS. Also confirm `./dev port build` still links the game and `./dev port test` (full) is green.
- [ ] **Step 6: Check the other platforms' build recipe.** Read `docs/PACKAGING.md` and `docs/BUILDING.md`; add the one-line libsodium note to each (no new system package is needed because it is built from source by CMake). If the Windows/macOS packaging scripts use a fixed dependency list, add libsodium there.
- [ ] **Step 7: Commit** `online client: libsodium and crypto wrappers`.

---

### Task 2: wire formats (`wire.hpp`)

**Files:** Create `game/src/skyonline/wire.hpp`, `wire.cpp`, `tests/test_online_wire.cpp`; modify `tests/CMakeLists.txt`.

**Interfaces:**
- Consumes: `crypto.hpp` (Task 1).
- Produces (exact byte layouts of wire doc sections 2.2, 3, 4):
  - `Bytes canonical_request(audience, method, path_and_query, const Bytes& body, std::uint64_t ts_ms, const std::array<u8,16>& nonce, const std::array<u8,8>& key_id)`
  - `std::array<u8,8> key_id_of(pub)`; `std::array<u8,32> key_hash_of(pub)`
  - `struct Keys { std::array<u8,32> up, down; }`; `bool derive_keys(client_eph_secret, relay_eph_pub, cookie, ticket, client_eph_pub, conn, slot, Keys& out)` (HKDF labels 0x01/0x02, `ticket` = the credential MAC for a RESUME)
  - builders: `Bytes hello()` (64); `Bytes join(cookie, ticket, ed_keys, eph_pub)` (248, signed); `Bytes resume(cookie, credential48, ed_keys, eph_pub, roster100, kicked257)` (551); member messages `Bytes data(conn, counter, to, body, up_key)` (43+n), `keep`, `leave`, `kick(slot)`, `transfer`, `rebind(cookie)` each with the trailing 16-byte HMAC
  - `enum class Rx { Cookie, Refused, Welcome, Deliver, KeepAck, Peer, Gone, Rebound, Credential, Drain, Bad }` and `struct Incoming { Rx type; ... }` with `Incoming parse_unsealed(const std::uint8_t*, size_t)` (COOKIE, REFUSED) and `Incoming parse_sealed(const std::uint8_t*, size_t, const Keys& down)` which returns `Bad` unless exact length and MAC pass; WELCOME verified with `parse_welcome(...)`
  - `class ReplayWindow { bool accept(std::uint64_t counter); }` (1024 below, 2^20 above, strictly < 2^40; first packet allowed)
  - `struct Credential { Bytes bytes48; Bytes roster100; std::uint64_t expiry_ms; }` with `bool newer_than(const Credential&)`.

- [ ] **Step 1: Write the failing test** `test_online_wire.cpp`: for every `name = hex` line in wire doc section 8 that this module can reproduce, assert equality (`http.canonical`, `relay.join_signed`, `relay.join` (Ed25519 signing is deterministic), `relay.up_key`, `relay.down_key`, `relay.welcome` parse + MAC accepted, `relay.keep`, `relay.data`, `relay.keep_ack` accepted and `Bad` after one flipped bit or one byte of truncation, `relay.deliver`, `cred.credential` parse (`expiry`, slot), `relay.resume_signed`, `relay.resume_ticket`). Add tests: every sealed type returns `Bad` for wrong length (n-1, n+1) and wrong MAC; `ReplayWindow` accepts first counter, rejects a repeat, rejects 1025 below the max, accepts 2^20 above and rejects 2^20+1 above, rejects `>= 2^40`; `derive_keys` refuses an all-zero shared secret.
- [ ] **Step 2: Run** `./dev port test -R online_wire`; expect build failure/FAIL.
- [ ] **Step 3: Implement** `wire.cpp` exactly to sections 2.2/3.1-3.5 (big-endian helpers, exact-length parsers, no reads past the buffer; parsers return `Bad` and never throw).
- [ ] **Step 4: Run** the test; expect PASS. Also run `./dev port test` (full).
- [ ] **Step 5: Commit** `online client: wire formats and key schedule`.

---

### Task 3: end-to-end layer (`e2e.hpp`)

**Files:** Create `game/src/skyonline/e2e.hpp`, `e2e.cpp`, `tests/test_online_e2e.cpp`; modify `tests/CMakeLists.txt`.

**Interfaces:**
- Consumes: `crypto.hpp`, `wire.hpp`.
- Produces:
  - `class GuestE2E`: `GuestE2E(Ed25519Keys identity)` makes a fresh X25519 pair per instance (one instance per JOIN); `Bytes keyx()` (type 0x01 body); `Status on_sess(const Bytes& body, host_key_hash_from_peer, pinned_host_key)` returns `Taken | Ignored | Rejected` (strictly newer epoch only; checks host key hash against slot 0's PEER hash, then signature, then opens the box); `std::optional<Bytes> seal_app(const Bytes& plaintext, std::uint8_t my_slot)`; `std::optional<Bytes> open_app(const Bytes& body, std::uint8_t from_slot)` (epoch must equal current, replay window of 1024 per sender slot); `bool needs_rejoin(now_ms)` (about 10 s without a usable SESS after KEYX); `Blob save()` / `static std::optional<GuestE2E> restore(const Blob&, Ed25519Keys)`.
  - `class HostE2E`: `HostE2E(Ed25519Keys identity, std::uint32_t last_epoch = 0)`; `Bytes on_keyx(const Bytes& body, std::uint8_t slot, guest_key_hash_from_peer, pinned_guest_key)` returns a SESS body for that guest (new session key, epoch incremented, sent to **every** guest); `std::vector<std::pair<std::uint8_t,Bytes>> rekey(const std::vector<GuestInfo>&)` after any membership change or reconnect; `seal_app`/`open_app` as above; `std::uint32_t note_guest_epoch(std::uint32_t seen)` (host restart rule: takes a guest's epoch only if at most `2^16` above the highest accepted); `rekey_needed()` before counter `2^40`; `Blob save()`/`restore`.
  - `struct Blob { Bytes bytes; }` = visit X25519 pair + epoch + session key + counter mark + CRC32 and magic; written and read by the caller atomically (Task 4's `write_atomic`).
  - Counter persistence: `bool counter_mark_due(std::uint64_t c)` and `void counter_mark_written(std::uint64_t mark)`: the sender must call `save()` and persist it **before** sending counter `c` whenever `c > stored mark`, with new mark `c - 1 + 1024`; `restore` continues from the stored mark.

- [ ] **Step 1: Write the failing tests** (`test_online_e2e.cpp`): (a) the `e2e.app` vector: key `99`x32, from slot 1, epoch 1, counter 1, `hello` opens and re-seals identically; (b) guest/host exchange 3000 packets each way in order with out-of-order and duplicate injection: duplicates and counters older than 1024 are dropped, packets of another epoch are dropped; (c) SESS: equal or older epoch is ignored without any state change; a SESS sealed to another guest's X25519 key is `Rejected`; a SESS signed by a non-slot-0 key is `Rejected`; (d) every JOIN gets a fresh X25519 public key (two instances never equal); (e) crash simulation: persist at the mark rule, "crash" after a send, restore, and assert the next counter is strictly above every counter ever sent (also when the crash comes right after the first packet after a mark write); restoring a Blob with a flipped byte or short length is refused and the caller must start a new visit; (f) host restart: epoch picked above guests' epochs; a guest naming epoch `2^32 - 1` is ignored (above `2^16` jump); a host at epoch `2^32 - 1` reports `cannot_rekey` so the caller closes the room; (g) membership change: after `rekey` a kicked guest's old key cannot open new APP packets; (h) a guest without a usable SESS for 10 s reports `needs_rejoin`.
- [ ] **Step 2: Run** `./dev port test -R online_e2e`; expect FAIL.
- [ ] **Step 3: Implement** to wire doc section 6 exactly: KEYX/SESS/APP layouts, nonce `from slot || epoch || 11 zero || counter u64`, AD `0x01 || 0x03 || from slot || epoch || counter`, SESS signature input `"SKYPC-E2E-SESS\0" || epoch || guest key hash || guest X25519 key || sealed`, KEYX signature input `"SKYPC-E2E-KEYX\0" || X25519 key`.
- [ ] **Step 4: Run** the test; expect PASS; full `./dev port test` green.
- [ ] **Step 5: Commit** `online client: end-to-end session layer`.

---

### Task 4: identity, key file, pins

**Files:** Create `game/src/skyonline/identity.hpp`, `identity.cpp`, `tests/test_online_identity.cpp`; modify `tests/CMakeLists.txt`.

**Interfaces:**
- Consumes: `crypto.hpp`.
- Produces:
  - `bool write_atomic(const std::filesystem::path&, const Bytes&, bool user_only)` (write temp in the same folder, flush, rename; mode 0600 on POSIX; on Windows a user-only ACL through the Win32 API in `#ifdef _WIN32`, no new dependency)
  - `class Identity`: `static std::optional<Identity> load_or_create(const std::filesystem::path& dir, std::string& error)` (file `online_key.bin`: magic, version, 32-byte seed, CRC32; a missing file creates one; a corrupt or truncated one is **not** overwritten: it returns `nullopt` with a readable error and keeps the file as `online_key.bin.bad`), `const Ed25519Keys& keys() const`, `std::string tag() const` / `void set_tag(std::string)` (stored in `online_account.json` beside the key), `Bytes export_recovery() const` / `static std::optional<Identity> import_recovery(const Bytes&, ...)` (a checksummed text block the player can copy to a file), `void forget()` (delete both files after `DELETE /v1/me`)
  - `class Pins` (`pins.json` in the data folder): `enum class PinResult { New, Same, Changed }`; `PinResult check(const std::string& tag, const std::array<u8,32>& ed_pub)` (New pins it), `void accept_change(tag, pub)`, `std::string fingerprint(pub)` (first 12 hex of key hash grouped in fours)

- [ ] **Step 1: Write the failing tests** (`test_online_identity.cpp`, temp dirs): create then reload gives the same key; file mode is 0600 (POSIX only, `#ifndef _WIN32`); a truncated file, a flipped-byte file and a zero-length file all return `nullopt` and are not overwritten; `.bad` copy exists; recovery export then import in a fresh folder gives the same public key; import of a corrupted block is refused; `write_atomic` leaves the old file intact when the temp write fails (use a read-only folder case); `Pins`: New, Same, Changed (and Changed again until `accept_change`), a tag with accents and a long name round-trip through the JSON file, a corrupt `pins.json` is treated as empty and renamed `.bad` rather than crashing.
- [ ] **Step 2: Run** `./dev port test -R online_identity`; expect FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the test; expect PASS; full `./dev port test` green.
- [ ] **Step 5: Commit** `online client: identity key file, recovery export, key pins`.

---

### Task 5: signed API client (`json`, `api`)

**Files:** Create `game/src/skyonline/json.hpp/.cpp`, `api.hpp/.cpp`, `tests/test_online_api.cpp`; modify `game/src/http.hpp`, `game/src/http.cpp` (a `timeout_s` field), `tests/CMakeLists.txt`.

**Interfaces:**
- Consumes: `crypto`, `wire` (canonical request), `identity`; `http::Request`/`http::Response`.
- Produces:
  - `http::Request` gains `int timeout_s = 30` (curl `--max-time`; WinHTTP receive timeout) used by every caller; default unchanged.
  - `json.hpp`: `struct Value` (null/bool/int64/string/array/object), `std::optional<Value> parse(std::string_view)` (strict: depth limit 8, size limit 1 MiB, duplicate keys refused, no NaN), `std::string write(const Value&)`, helpers `get_string/get_int/get_bool/get_array`. Fuzz-style test with random garbage never crashes.
  - `api.hpp`: `struct ApiConfig { std::string base_url; std::string audience; std::string build_header; }`; `using Transport = std::function<std::optional<http::Response>(const http::Request&)>` (default `http::send`, injectable); `class Api { Api(ApiConfig, const Identity&, Transport, Clock*, Rng*); }` with typed calls returning `Result<T>` = `{ok, status, error_code(string), retry_after_s, T value}`: `challenge()`, `register_account(name, region)` (solves proof of work: `SHA-256(mac || pub || u64be(pow))` with `difficulty` leading zero bits, up to 28; cancellable, runs on the calling worker thread), `rename`, `delete_me`, `friend_request/accept/remove/block/unblock/clear/hide`, `friends()`, `friend_requests()`, `presence(status, hidden)`, `events(wait_s)`, `listings(build, place)`, `publish_listing(...)`, `delete_listing`, `heartbeat_listing(id)`, `join_listing(id)`, `answer_join(id, accept)`, `create_room_for_listing(id)`, `create_room_for_invite(tag)`, `invite(room, tag)`, `accept_invite(room)`, `report_tag/report_listing(reason)`.
  - Every call: signs with the canonical string; header set `X-Skypc-Key-Id/Ts/Nonce/Sig` (+ `X-Skypc-Build` for finder calls); applies the clock offset; on `401 clock` without `Retry-After` sets the offset from `X-Server-Time`/`server_ms` and retries once with a new nonce; with `Retry-After` waits (through the injected clock/`sleep`) and does not touch the offset; maps `426` to `upgrade_required` with the readable message; never retries `401 unauthorized` automatically; backoff helper `next_delay(attempt)` = 1 s doubling to 30 s (60 s for 429/503), ±25 % jitter, `Retry-After` honoured.

- [ ] **Step 1: Write the failing tests** with a fake `Transport` that records requests and replays canned answers: signed headers verify against the wire doc `http.sig` vector inputs (fixed clock/nonce/key); the path and **query** are inside the signature; clock offset: first call answers `401 clock` + `X-Server-Time` 90 s ahead, second succeeds with `ts` corrected and a **new** nonce; warm-up: `401 clock` with `Retry-After: 7` waits 7 s (fake sleep) and leaves the offset untouched; `401 unauthorized` returns at once with no retry; `429` backoff sequence 1,2,4,... capped, with `Retry-After` overriding; `426` yields the message; proof of work: with `difficulty` 8 the found `pow` satisfies the hash rule and is found for 16 within a bounded count; a tag with accents in a path is percent-encoded the way the server expects (check `server-rs/src/friends.rs` route/body: tags go in JSON bodies, never in paths); every response parser rejects missing fields, extra types, oversize; `events` uses `timeout_s` >= 36. JSON tests: valid, nested depth 9 refused, duplicate key refused, 10k random byte strings never crash.
- [ ] **Step 2: Run** `./dev port test -R online_api`; expect FAIL.
- [ ] **Step 3: Add `timeout_s`** to `http::Request` in both backends (curl `--max-time`, WinHTTP `WinHttpSetTimeouts`), default 30; unit-test the curl arg building if the code allows, else cover in the interop test (Task 9).
- [ ] **Step 4: Implement** `json` then `api`.
- [ ] **Step 5: Run** the tests; expect PASS; full `./dev port test` green.
- [ ] **Step 6: Commit** `online client: signed API client, JSON reader, HTTP timeout`.

---

### Task 6: the service thread (`service`)

**Files:** Create `game/src/skyonline/service.hpp`, `service.cpp`, `tests/test_online_service.cpp`; modify `game/src/settings.hpp`, `settings.cpp`, `tests/CMakeLists.txt`, `game/CMakeLists.txt`.

**Interfaces:**
- Consumes: `Api`, `Identity`, `Pins`.
- Settings added (`settings.ini` keys under `net.`): `net.enabled` (bool, false), `net.server` (https URL, empty), `net.audience` (host name for signatures, derived from `net.server` when empty), `net.relay` (`host:port`, empty), `net.join_policy` (`friends`, `anyone`, `ask`; default `friends`), `net.auto_accept` (bool, false), `net.appear_offline` (bool, false), `net.region` (derived from the ROM, not stored). `online_*` settings of the old Python service are untouched.
- Produces: `class Service { Service(ServiceDeps); void start(); void stop(); void set_status(Presence); Snapshot snapshot() const; void post(Command); }` where `Snapshot` (copyable, read by the UI) has: connection state (`Off, Connecting, NeedsAccount, Warmup, Online, Offline(reason), UpgradeRequired(msg)`), own tag, friends (tag, status, last_seen_s, dungeon), incoming/outgoing requests, listings (last result), pending join requests (id, tag), invites, own listing id, last error line, a `pin_changed` list. `Command`: register(name), friend ops, publish_listing/remove, join_listing(id), answer_join(id, accept), accept_invite(room), report, hide, delete_account, refresh_listings, accept_pin_change(tag). `ServiceDeps` injects Api, Identity, Pins, clock, sleeper so tests run with fake time.
- Behaviours: presence every 30 s and at once on a status change; one events long-poll always open, re-issued at once after an answer; events update the snapshot (`join_request` is auto-answered when `net.auto_accept` is on, else shown); listing heartbeat every 25 s while a listing is own; after a server restart (`404` on heartbeat or warm-up) re-publish within 15 s; all backoff via `next_delay`; `stop()` cancels in-flight requests within 2 s; nothing logs keys or tickets.

- [ ] **Step 1: Write the failing tests** (fake Api over a fake Transport and fake clock; no threads sleeping for real): presence cadence (calls at 0, 30, 60 s of fake time; an immediate call on `set_status`); events loop reissues at once after `[]`; backoff after errors 1,2,4 s; warm-up handled; `friend_online` event updates the friends list without waiting for a refresh; `join_request` with auto-accept answers; without auto-accept the request sits in the snapshot and `answer_join` sends the answer; `426` ends in `UpgradeRequired` and stops polling (no loop); `stop()` while a poll is pending returns promptly; `appear_offline` sends `hidden: true`; delete_account clears identity and snapshot; unknown event types are ignored.
- [ ] **Step 2: Run** `./dev port test -R online_service`; expect FAIL.
- [ ] **Step 3: Implement** `service.cpp` (one worker thread; commands through a mutex-guarded queue; snapshot copy under a mutex; the events poll on a second thread because it blocks up to 35 s). Add the settings keys with parsing in `settings.cpp`; extend `tests/test_settings.cpp` for defaults and bad values.
- [ ] **Step 4: Run** `./dev port test -R "online_service|settings"`; expect PASS; full `./dev port test` green.
- [ ] **Step 5: Commit** `online client: service thread, settings`.

---

### Task 7: relay client state machine (`relay_client`)

**Files:** Create `game/src/skyonline/relay_client.hpp`, `relay_client.cpp`, `tests/test_online_relay_client.cpp`; modify `tests/CMakeLists.txt`.

**Interfaces:**
- Consumes: `wire`, `crypto`.
- Produces: `class RelayClient` (no sockets, no clock reads; time and datagrams are passed in): `RelayClient(Ed25519Keys id, Rng*)`; `void connect(ticket16, now_ms)` / `void resume(Credential, kicked_hashes, now_ms)`; `void receive(const uint8_t*, size_t, now_ms)`; `std::vector<Bytes> poll(now_ms)` (datagrams to send: HELLO retries at 250 ms, 500 ms, 1 s, 2 s, 4 s then `Unreachable`; JOIN/RESUME; WELCOME wait 2 s; KEEP after 10 s of silence; reconnect after 3 unanswered KEEPs; resume retry schedule 0.5,1,2,4,8,15,15,15 s with ±25 % jitter while the credential is unexpired); `void send(std::uint8_t to, const Bytes& body)`; events out: `std::optional<Event> next_event()` with `Welcome{slot}`, `Peer{slot, event, key_hash}`, `Deliver{from_slot, body}`, `Gone{reason}`, `Drain{seconds}`, `NeedNewTicket` (lost WELCOME or REFUSED on a first JOIN: the caller asks the finder for a new ticket and calls `connect` again), `Unreachable`, `CredentialUpdated`; `Credential newest_credential() const`; host-only `kick(slot)`, `transfer()`, `leave()`; `rebind(now_ms)` when told the local address changed; counters per wire doc (start 1, in order, one space for all types; reconnect from 1).
- Rule: **act on nothing** from a sealed type before exact length, MAC and relay counter pass; COOKIE/REFUSED never end a session; PEER messages arriving before WELCOME are kept until WELCOME is accepted; GONE(restart=7) leads to the resume schedule, other GONE reasons end the session.

- [ ] **Step 1: Write the failing tests** with a scripted fake relay built from `wire.hpp` in the test (it holds the relay's X25519 key and derives the same keys): handshake succeeds and yields `Welcome`; WELCOME with a flipped MAC is ignored and the 2 s timer then yields `NeedNewTicket`; a replayed DELIVER (same relay counter) is dropped; DELIVER with wrong length is dropped; a forged GONE (bad MAC) does not end the session; PEER before WELCOME is delivered after it; HELLO retry timing exact (fake clock); 5 unanswered HELLOs give `Unreachable`; KEEP at 10 s idle and not when data was sent within 10 s; 3 unanswered KEEPs trigger a reconnect (new HELLO, fresh ephemeral key, counters restart at 1); DRAIN then GONE(7) triggers the resume schedule and the RESUME datagram equals the wire builder's output; REFUSED on RESUME retries until the credential expires; CREDENTIAL keeps only the newest by expiry; host `kick`, `transfer`, `leave` produce correctly MAC'd datagrams; counters never repeat across 5000 sends; the client never sends the same JOIN twice.
- [ ] **Step 2: Run** `./dev port test -R online_relay_client`; expect FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the test; expect PASS; full `./dev port test` green.
- [ ] **Step 5: Commit** `online client: relay session state machine`.

---

### Task 8: the carrier: sockets + relay + E2E as a `netplay::Session::Carrier`

**Files:** Create `game/src/skyonline/relay_link.hpp`, `relay_link.cpp`, `tests/test_online_link.cpp`; modify `game/CMakeLists.txt`, `tests/CMakeLists.txt`.

**Interfaces:**
- Consumes: `RelayClient`, `GuestE2E`/`HostE2E`, `Pins`, `netplay_session.hpp` (`Session::Carrier` is `send(peer, bytes)` / `receive(peer&, bytes&)`; host sees guests as peers 1-3, a guest sees the host as 0).
- Produces: `class RelayLink { static std::unique_ptr<RelayLink> host(LinkDeps, ticket); static std::unique_ptr<RelayLink> join(LinkDeps, ticket, host_tag); netplay::Session::Carrier carrier(); LinkState state() const; std::vector<MemberInfo> members() const; void kick(slot); void report(slot); void pump(now_ms); }`. `LinkDeps` carries the identity keys, `Pins`, the relay `host:port`, a UDP socket factory (injectable for tests), the persistence folder and clock. `pump` is called from the game thread once per frame and by the carrier's `receive`; it never blocks.
- Behaviour: opens a UDP socket (IPv4 first; resolve once, no per-packet DNS), drives `RelayClient`; guest sends KEYX after WELCOME and tells the game "ready" only after a SESS is taken; host answers KEYX with SESS for **all** guests and re-keys on every PEER(joined/left/kicked/replaced) and after every resume; a PEER whose key hash does not match the pin for that tag is a `PinChanged` event and that member is not given a SESS; E2E state persisted per the rules (atomic blob with checksum, counter mark ahead) in the data folder `online_e2e_<room>.bin`, deleted on a clean leave; carrier payloads over 1157 bytes minus E2E overhead are rejected (the `netplay::Link` already fragments to `kMaxDatagram`; lower the Session's datagram size for this carrier to the APP limit: check `netplay.hpp` `kMaxDatagram`).

- [ ] **Step 1: Write the failing test** `test_online_link.cpp` with an in-process **fake relay** (reuse the scripted relay of Task 7 extended to route a star between three members) and a fake UDP socket pair: host + 2 guests complete handshake, KEYX/SESS, then exchange 500 packets each way through the carrier interface in order (APP bodies are what `Session` would send); kicking a guest stops it decrypting new packets; a guest restart with persisted state continues without reusing a counter and with a blob flipped byte starts a new visit; PinChanged blocks the SESS for that member; carrier `send` of an oversize message fails cleanly; `pump` never takes more than a bounded amount of time per call (count operations).
- [ ] **Step 2: Run** `./dev port test -R online_link`; expect FAIL.
- [ ] **Step 3: Implement.** Reuse socket helpers from `netplay_session.cpp` by moving `open_udp`/`resolve` into a small shared header only if needed; otherwise duplicate the ~30 lines.
- [ ] **Step 4: Run** the test; expect PASS; full `./dev port test` green.
- [ ] **Step 5: Commit** `online client: relay link carrier`.

---

### Task 9: interop test against the real Rust server

**Files:** Create `tests/online_interop.cpp`, `tools/online_interop.sh`; modify `tests/CMakeLists.txt`; read `server-rs/deploy/config.toml` for a test config.

**Interfaces:**
- Consumes: everything above; `./dev server build` produces `server-rs/target/release/skypc-server`.
- Produces: ctest `online_interop` that is skipped (exit 77, `SKIP_RETURN_CODE`) when the server binary is missing, else starts it on loopback (random ports, a temp database, a generated test config with `allow_shared_client_address = true`, the header off, tiny PoW difficulty, `new_key_wait_s = 0`, `min_build = 0`), waits for the health line, runs the scenario, stops it with SIGTERM.

- [ ] **Step 1: Write the scenario** in `online_interop.cpp` (plain assertions, readable failure lines): register two accounts (tags returned, key file written); A requests B, B accepts, `friends()` shows both with presence; A publishes a listing and creates a room; B finds it with `listings()`, joins, A answers accept, B receives `join_accepted`; both connect to the relay with `RelayLink`; Session-level exchange: 1000 messages each way through the carrier, verified; B reports A; A kicks B and B stops decrypting; B rejoins with a new ticket; send SIGTERM to the server, check both clients saw DRAIN and GONE(restart), restart the server on the same database and secret files, and check both resume (A first) and keep exchanging; `DELETE /v1/me` for B; a clock offset of +90 s on A's fake clock still works through correction.
- [ ] **Step 2: Run** `tools/online_interop.sh` under `./dev x` after `./dev server build` and `./dev port build`; first run fails where a client bug shows.
- [ ] **Step 3: Fix client bugs** the scenario exposes in the earlier modules (each fix in its own commit with a unit test in that module's test file). Do not weaken the scenario; if the **server** misbehaves against the wire doc, stop and report it to the controller instead of changing the server.
- [ ] **Step 4: Run** `online_interop` green three times in a row (flakiness check) and the full `./dev port test`.
- [ ] **Step 5: Commit** `online client: interop test against the real server`.

---

### Task 10: the Online window

**Files:** Create `game/src/ui/online_window.hpp`, `online_window.cpp`, `tests/online_ui.txt`; modify `game/src/ui/ui.cpp` (the start screen button, next to Co-op), `game/CMakeLists.txt`, `tests/CMakeLists.txt`. Read `ui/coop_window.cpp`, `ui/modal.hpp`, `ui/pane.hpp`, `ui/select_button.hpp`, `ui/string_button.hpp` first and reuse them.

**Interfaces:**
- Consumes: `Service::snapshot()/post()`, settings keys of Task 6, `Pins`.
- Produces: `std::unique_ptr<Document> make_online_window()` with pages (a `TabBar` or stacked Modals, whichever `settings_window.cpp` uses): **Account** (state line, tag, "Create account" with a name field defaulting to the hero's name, delete account text: "Deleting your account does not lift a ban"; key recovery export/import; the privacy lines: IP is visible to the server and relay, never to co-op partners; the key is your identity until deleted), **Friends** (list with status, add by tag, requests inbox with accept/decline, block, "appear offline" per friend, Join/Invite), **Find a game** (list of listings: preset title text, tags, place, free slots, friend marker; Join; Report with preset reasons 1-5), **My game** (open/close a game: preset title and up to three tags from the server tables, slots 1-3, friends only / public, shows pending join requests with Accept/Decline and kick/report for members; the menu says reports only mute, never ban), **Settings** (server URL, relay, join policy, auto-accept, appear offline, connection test). A `PinChanged` entry shows the tag's old/new fingerprint and "Trust new key"/"Leave". Text for presets is a table in `online_window.cpp` indexed by the server's preset ids (copy the ids from `server-rs/src/finder.rs` presets; a test fails when the server table has an id this table lacks).
- All element ids are stable strings (`online-account`, `online-friends`, ...) for the UI script.

- [ ] **Step 1: Write the failing UI script** `tests/online_ui.txt` (format of `tests/ui_smoke.txt`: `until:`, `key:`, `wait:`, `shot:`; any `ui:` warning fails): open the start screen, open the Online window, visit each page, type a server URL in Settings, assert the "Connecting/Off" state line, close. Register it like `ui_smoke` in `tests/CMakeLists.txt` (`ui_smoke.cmake`).
- [ ] **Step 2: Run** `./dev port test -R online_ui`; expect FAIL (no window).
- [ ] **Step 3: Implement** the window against a `Service` whose transport is the real `http::send` but is **off** by default; for the test, a `--online-fake` launch flag gives the window a canned `Snapshot` (friends, listings, a pin change, a 426) so every page renders without a server. Look at the screenshots of each page (`shot:`) and read them: no overflow, readable at the default window size.
- [ ] **Step 4: Run** `./dev port test -R online_ui` and the full suite; expect PASS. Open the PNGs and check them.
- [ ] **Step 5: Commit** `online client: Online window`.

---

### Task 11: wire the window to play, replace the old relay

**Files:** Modify `game/src/main.cpp` (`connect_coop` and service lifetime), `game/src/netplay_session.cpp` and `.hpp` (remove the SKR1 relay path), `game/src/settings.*` (remove `coop.relay`), `game/src/ui/coop_window.cpp`, `docs/COOP.md`; delete `server/skypc_relay.py`, `server/test_relay.py`, `server/Dockerfile.relay` (the Python online service `skypc_online.py` and its Dockerfile stay); update `tests/` that mention `--coop-relay` (grep first).

**Interfaces:**
- Consumes: `RelayLink::host/join`, `Service` commands, `netplay::Session::host(Carrier, ...)` and `join(Carrier, ...)` (already exist; `main.cpp` has a carrier example around `carrier()`).
- Produces: "Open my game" creates a listing + room and starts `connect_coop` with the link as carrier (seamless mode is the default); "Join" from Find a game/Friends/an accepted invite starts a guest session with the ticket; the status the service shows follows the game (`online`, `town`, `dungeon N`, `joinable` while a game is open); `--coop-relay` and `--coop-join <code>` are removed from the command line help.
- Presence from game state: read what `main.cpp` already knows about town vs dungeon (the seamless state used by `seamless_dispatch`) and map it; if no reliable source exists for a state, report `online` only and add the gap to `docs/USER_CHECKS.md` instead of guessing.

- [ ] **Step 1: Write the failing test.** Extend the existing co-op scenario test that runs two instances over the old relay (find it with `grep -rn "coop-relay\|skypc_relay" tests/ tools/ .github 2>/dev/null`) to run through a locally started `skypc-server` (the interop harness from Task 9) instead; run it and watch it fail while the old path still exists.
- [ ] **Step 2: Implement** the wiring and delete the old relay code, the Python relay files and the `coop.relay` setting (settings loading ignores the removed key).
- [ ] **Step 3: Run** the co-op scenarios (`./dev port test -R coop`) and `./dev port smoke 600`; read a screenshot. Expected: PASS, no `skypc_relay` references (`grep -rn skypc_relay .` clean except the history notes in docs).
- [ ] **Step 4: Update `docs/COOP.md`** (Network section: relay replaced by the server) and `server/README.md`.
- [ ] **Step 5: Commit** `online client: play through the new server, old relay removed`.

---

### Task 12: docs, user checks, finish protocol

**Files:** Modify `docs/EOS_STATUS.md`, `docs/HANDOFF.md`, `docs/USER_CHECKS.md`, `docs/LICENSING.md`, `docs/FEATURES.md`, `docs/PLAYING.md`; plan 3 stub `docs/superpowers/plans/2026-12-15-online-well-menu.md` (header and Goal only).

- [ ] **Step 1:** Add a dated section at the top of `docs/EOS_STATUS.md` (Done with evidence: test names and counts; Broken/open; Next), tick the HANDOFF roadmap, add to `docs/USER_CHECKS.md` the checks only the owner can do: a two-machine test through the deployed server (with the exact steps), the Windows and macOS build of the new dependency, the first-run key backup prompt, the privacy texts, pin-change warning, a server restart during play.
- [ ] **Step 2:** `docs/PLAYING.md`/`FEATURES.md`: how to open the Online window, what the data shared is, how to delete the account.
- [ ] **Step 3:** Write the plan 3 stub: "In-game well menu at the Crossroads": needs a research spike on the game's ground scripts (how to add an interactable and a menu through `hooks.txt`/`*_hooks.cpp` and the native UI), then tasks. Goal and spike questions only.
- [ ] **Step 4:** Full `./dev port test`, `./dev port smoke 600`, `./dev server test`; write results into the status section.
- [ ] **Step 5: Commit** `online client: docs and checks`.

---

## Self-review (writer)

- **Spec coverage:** identity and pins (T4), signed requests (T5), friends/presence/events (T5, T6), party finder (T5, T6, T10), relay handshake, resume, drain (T7, T9), E2E (T3, T8), key file and recovery (T4), settings and server address (T6, T10), window (T10), switch and removal of the old relay (T11), docs/checks (T12). **Not here:** the in-game well menu (plan 3, needs a spike); IPv6 relay sockets (IPv4 first, the Session is IPv4-only today); server-side preset table translation beyond ids known today.
- **Type consistency:** `Bytes`, `Ed25519Keys`, `Credential`, `Keys`, `RelayClient::Event` names are defined once in Tasks 1, 2, 7 and used unchanged later.
- **Known risks:** libsodium's CMake path on Windows/macOS (checked in T1 step 6 and a USER_CHECKS item); UI script format limits for the Online window (T10 uses the `--online-fake` flag); presence state source (T11).
