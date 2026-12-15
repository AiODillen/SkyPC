# SkyPC online server: abuse and load results (Task 11, 2026-12-13)

What the abuse suite (`server-rs/tests/abuse.rs`) and the load runs (`server-rs/tests/load.rs`) assert and measured,
and the weaknesses they found. Spec: `2026-12-11-online-server-design.md` (abuse and DDoS controls, capacity target
"5000 presence sessions and 500 rooms on 1 vCPU").

How to run (from the workspace root):

- `./dev server test --test abuse -- --nocapture --test-threads=1`: the scenarios; every one prints a
  `ROW | scenario | attack | bound | measured |` line (the table below).
- `./dev server load [name filter]`: the ignored load runs, release build, one at a time (`--test-threads=1`).
- `./dev server fuzz run http_signed_request -- -max_total_time=60`: the new fuzz target.

Every assertion was shown to be live by mutation: 18 defences were broken on purpose (three batches) and each
scenario failed against its own mutation, then the code was restored (list at the end).

## 1. Abuse scenarios (in process: real router, real relay state machine, fake clock)

HTTP scenarios drive the real `router()` through `oneshot` with any client address; relay scenarios drive the real
`Relay::handle` with fake time. Four scenarios use the whole server on loopback sockets (`Harness::start`).
Default config unless a scenario says otherwise (several raise only the per-address API bucket so that one test
address can play many clients).

| Scenario | Attack | Bound asserted | Measured |
| --- | --- | --- | --- |
| Registration flood, one IPv4 address | 300 attempts in 30 s (10/s, each a new key with a solved PoW) | accepted <= 5 + 1/s x 30 = 35; honest elsewhere 100 % | accepted 34; honest 10/10 |
| Registration flood, one IPv6 /48, new /64 per attempt | 300 attempts in 30 s | accepted <= 35; honest >= 90 % | before the fix: accepted 167 (the whole global bucket), honest 2/10 (finding F2); after: accepted 34, honest 10/10 |
| Registration flood, 10 addresses (final review I1) | 10 IPv4 addresses at 1/s each (their own per-address rate) for 30 s: all in one /16 (ten /24s), then each in its own /16; an honest registrant elsewhere every 3 s | one /16 accepted <= 4/s x 30 = 120; honest >= 90 % | one /16: accepted 120, honest 10/10. **Ten /16s (residual): accepted 164, honest 1/10** (the global 5/s is taken; see section 3, F6) |
| Header off behind a proxy (final review C2) | no `trusted_client_header`, every client arrives from the proxy address (`allow_shared_client_address = true` to start at all) | the per-address caps bind the whole service | polls 8; joins 4; rooms 4; registrations 2 at once (the /24 tier; 5 before it); requests 200 at once, 48/s. Without the flag the server refuses to start |
| PoW difficulty under a rush | 200 registrations in 30 s (400/min, threshold 10/min) | difficulty rises, <= max, back to base after an hour | 4, 5, 6, 7, 7, 8, 8, 8, 8, 9, 9 bits, then 4 |
| Signed-request replay | one captured request sent 500 times | accepted once | 1 |
| Clock-skew storm | 500 requests outside +-60 s | 0 accepted; all carry `X-Server-Time`; nothing stored | 0; 500/500; nonce memory unchanged |
| Fresh-nonce storm, one key | 2000 at once, then 2000 over 10 s | passed the key bucket <= 40 + 10/s x 10 + 1 = 141; nonces <= per-key quota (1240) | 99 passed; 100 nonces |
| Junk-request floods (review C1/C2) | 400 IPv4 sources (each in its own /16, 30/s each, under the 50/s per-address bucket) send 2 x `auth_global_per_s` (12 000/s) for 6 s, naming a registered key: junk signature; unknown key id; `Content-Length` 10 MB; body aborted after 6 bytes; body stalled forever (requests stay in flight); junk signatures plus 50 "resetter" sources whose requests finish 1.5 s late | nothing stored; honest client >= 90 %; the named (victim) key from its own address >= 90 % | every kind: honest 12/12, victim 12/12, nothing stored. Before the fixes: junk signature 4/20 (F1); oversize, aborted and stalled 4/12 each (C1, nothing charged to the source); resetter 8/12 (C2, with the stale-time charge and a window that moved back) |
| Forged-signature flood, distributed | 1 req/s each from 2000 and from 12 000 sources, each in its own IPv4 /16, 4 s | 2000 sources (< `auth_global_per_s` 6000): honest >= 90 %; 12 000: residual, recorded | 2000: honest 8/8, victim 8/8; **12 000: honest 4/8, victim 4/8 (residual, see F1)** |
| Coarse tiers under pressure (fix round 3) | 2000 sources inside 8 IPv4 /24s, 4 junk requests/s each (under the 5/s fine limit), 8000/s together, 8 s | honest >= 90 %; nothing stored | honest 16/16, victim 16/16 (`coarse_tiers_engage_under_pressure`; with the pressure check forced off it fails) |
| Replayed nonce and banned-key floods (fix round 3) | global scaled to 600/s; 100 sources at 12/s (2 x global): one captured request of a third key replayed; valid requests of a banned key | stay charged to the source; honest >= 90 % | Replay 12/12, Banned 12/12. With the refund right after the verify (the old placement) they were refunded and drained the bucket (mutation) |
| Shared address and busy neighbours (review I1) | no trusted header; 20 failures/s from the shared proxy address 127.0.0.1 (4 honest users behind it); 80 failures/s from 20 addresses of one /24 (an honest neighbour in it) | honest users on the shared address >= 90 %; the honest neighbour >= 90 % | 40/40; 10/10. Before: 0/40 (5/s fine limit for everyone) and 0/10 (the /24 tier always on) |
| Friend-request spam | 1 aged key to 200 targets in 200 s; 20 fresh keys; 60 aged sybils on 60 addresses to one victim | open <= min(50, 10 + 10/min); fresh 0; victim inbox <= 20/day; queue <= 64 | 43 open; fresh 0; inbox 20; queue 20 |
| Presence and long-poll flood | 1000 heartbeats from one key in 60 s; 30 long-polls behind one address; 60 fresh keys polling (cap 40) | heartbeats <= 3 + 12/min + 1; <= 8 polls per address; fresh keys <= 80 % of the cap; an aged honest key still gets a poll | 14; 8 (the rest 503); 32; held |
| Listing spam | 1 key publishes 50 times; 30 fresh keys; 400 aged keys behind one address | 1 live listing per key; fresh 0; one address <= `finder_addr_burst` (200) | 1; 0; 200 |
| Join-request flood on one listing | 30 strangers in one /48, then 100 on 100 /48s | one /48 <= 4; strangers <= 16; a friend of the host still joins | 4; 16; friend 202 |
| Report brigade | 50 fresh, 50 young (1 day), 2 established (10 days) keys report one player; then a 3rd established | no mute below 3 established reporters; fresh reports not stored; the 3rd established mutes (control) | not muted; 52 stored; muted after the 3rd |
| Garbage and oversized requests (real TCP) | 12 kinds: binary junk, HTTP/2 preface, unknown path, bad JSON, declared 10 MB body, 1 MiB chunked body, 100 KB header, 1 MB of headers, bad or duplicate Content-Length, signed route without or with junk signature | 4xx or closed, never 5xx; the server answers afterwards | 400, closed, 404, 400, 413, 413, 401, 431, 400, 400, 401, 401; up |
| Slow requests (real TCP, header timeout 1 s, request timeout 2 s) | headers one byte per 200 ms; body 10 bytes per 200 ms; 300 slow connections held open | headers cut <= 2.5 s; body 408 <= 3.5 s; honest request 200 in < 500 ms (deadlines times the load slack; the cut and the 408 themselves are always required) | cut after 1.0 s; 408 after 2.0 s; honest 0.5 ms |
| Hostile HTTP flood vs honest client (real TCP) | 2000 req/s of garbage (unsigned, junk signature, bad JSON, unknown path) from 40 tasks and changing addresses, 3 s | honest signed requests all 200; median < 50 ms and at most one sample over 200 ms, both deadlines times the load slack (1 + load average per CPU, at most 4; review M3: a "p99" of 19 samples was just the maximum); no 5xx | honest 19/19, p50 9.7 ms, max 23.4 ms, 0 slow (debug build) |
| No address in logs or SQLite (real TCP and UDP) | register, friends, presence, listing, join, room, relay DATA, report, `DELETE /v1/me` from two client addresses (IPv4 and IPv6, trusted header) | neither address, `127.0.0.1`, `::1`, `::ffff:`, a relay client port, nor the raw address bytes in the log lines, `skypc.db`, `-wal`, `-shm` | clean (742 log bytes, 180 224 store bytes) |
| UDP amplification, 16 message kinds from unproven or spoofed sources | 2000 each: HELLO; HELLO with dirty padding; JOIN with forged cookie; JOIN with own cookie and junk ticket; RESUME forged and junk; REBIND, DATA, KEEP, LEAVE, KICK, TRANSFER with a sniffed conn id from the member's spoofed address; a captured host broadcast replayed; relay-to-client types; REBIND with a sniffed conn id from a fresh spoofed address (half junk MAC, half the member's real MAC with a cookie the spoofer cannot read; review M6); random garbage | bytes out / bytes in <= 1 for every kind and every single packet; replies only to the source; no member moved (the host's broadcast afterwards reaches all guests at their own addresses) | worst kind HELLO 0.281 (18/64); JOIN with own cookie 0.008; RESUME 0.004; every other kind 0 |
| (for the record) authenticated host broadcast | 1 DATA of 200 B to 3 guests | proven member addresses only, room budget | 243 B in, 705 B out (2.90x, by design) |
| HELLO flood by prefix | 100 000 HELLOs in one second from one /64, one /48 (all /64s), one /32 (many /48s) | cookies <= tier rate +10 %; an honest source in another /32 still answered; no state | 20, 400, 4000; honest 3/3; 0 conns |
| JOIN flood, valid cookies, junk tickets | 20 000 signed JOINs in one second from 2000 /64s in 8 /32s | signature checks <= global burst (2000); an honest JOIN the next second | 1600 checks (0.08 per attacker JOIN); honest joined |
| Ticket guessing | 6000 random tickets in 60 s from one address, 200 live tickets | 0 hits; checks <= 5/s x 60 + 5 | 0 hits; 300 checks; p(hit) per guess <= 200 / 2^128 |
| Member flood inside a room | one guest sends 2000 x 1100 B per second for 10 s | the other guest and the host keep >= 90 % of their 20 x 200 B per second | 200/200 and 200/200; the flooder got 1.0 % through |
| Oversized, truncated, garbage datagrams | every truncation of 4 valid messages, 1201..65507-byte datagrams, 200 000 random datagrams | no answer, no state change | 0 answers, 200 352 counted malformed, 7.7 us per datagram (debug build) |

## 2. Load (release build, this box)

The box: AMD Ryzen 9 7900, 6 shared vCPUs, game servers running beside (load average 2 to 3.6 during the runs).
The server runs in the test process on **one thread** (a current-thread Tokio runtime: relay reader, relay worker,
API and sweep together) pinned with `taskset` to CPU 0; the load generator runs on CPUs 1-5. "CPU" is the server
thread's own run time (`/proc/self/task/<tid>/schedstat`). Latency is send to open at the receiving client
(loopback, includes the generator's scheduling). RSS is the whole process (server and generator; the generator's
memory is fixed during the window). Each run: setup, 5 s warm-up, 30 s measured.

Traffic per room: 4 members, each sends 20 DATA/s with a 200-byte body (the host to all guests, each guest to the
host): 80 packets in and 120 out per second per room, 31.5 KiB/s of relay egress, just under the 32 KiB/s room
budget. That is about ten times the "few KiB/s per room" the spec expects, so these are conservative numbers.

The load config raises only the per-source handshake limits (every load client sits on 127.0.0.1); every other
limit is the default.

| Rooms | In pkt/s | Out pkt/s | Delivered | Latency p50 / p99 / p99.9 / max | Server thread CPU | CPU per packet (in + out) | RSS | Shed / drops |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 100 | 8 000 | 12 000 | 100.00 % | 0.12 / 1.2 / 2.5 / 4.7 ms | 12.1 % of one core | 6.0 us | 18 -> 18 MiB | none |
| 250 | 20 000 | 30 000 | 99.99 % | 0.19 / 1.3 / 2.9 / 8.7 ms | 24.3 % | 4.9 us | 14 -> 15 MiB | none |
| **500** | 40 000 | 60 000 | **100.00 %** | 0.38 / 2.7 / 21.8 / 35.3 ms | **44.7 %** | 4.5 us | 21 -> 21 MiB | none |
| 500, re-run after the final review fixes (2026-12-15) | 40 000 | 60 001 | 100.00 % | 0.37 / 1.3 / 8.3 / 16.5 ms | 45.0 % | 4.5 us | 22 -> 22 MiB | none |
| 1000, egress cap 16 MiB/s (the old default) | 80 000 | 63 800 | 53 % | 0.74 / 31.8 / 60.2 / 63.5 ms | 59 % | 4.1 us | 35 -> 35 MiB | 1.19 M `egress_limited`, 5408 shed (finding F3) |
| 1000, egress cap 64 MiB/s (the new default) | 80 000 | 120 000 | 100.00 % | 1.3 / 26.6 / 42.3 / 46.2 ms | 82.7 % | 4.1 us | 35 -> 35 MiB | none |

Soak (`relay_soak_500_rooms_5_min`): 500 rooms for 300 s measured: 40 000 in / 60 000 out pkt/s, 100.00 % delivered,
12.08 M forwarded, latency p50 0.34 / p99 2.5 / p99.9 20.5 / max 63.9 ms, server thread 42.9 % of one core (4.3 us per
packet), RSS 21 MiB at every minute (21, 21, 21, 21, 21): no growth; no shed, no drops.

Presence (5000 registered keys, each sends a signed heartbeat every 15 s and holds a `GET /v1/events?wait=25`
long-poll, renewed when it answers; distinct client addresses through the trusted header):

| Sessions | Heartbeats/s | OK | Latency p50 / p99 / max | Online / polls held | Server thread CPU | RSS |
| --- | --- | --- | --- | --- | --- | --- |
| 5000 | 333 | 10 000 / 10 000 | 0.24 / 0.93 / 4.4 ms | 5000 / 5000 (was = `events_waiters_max`, finding F4; now 12 000) | 7.5 % of one core (224 us per heartbeat, poll renewals included) | 166 -> 179 MiB (both sides) |

Re-run after the fixes (2026-12-13, same profile): 10 000 / 10 000 ok, p50 0.24 / p99 0.86 / max 4.1 ms, 7.7 % of
one core (232 us per heartbeat), RSS 167 -> 184 MiB, i.e. 32.2 KiB per session with its held poll (both sides).

Re-run after fix round 2 (source gate with refunds, CPUs picked from the allowed set): 40 000 in / 60 001 out pkt/s,
100.00 % delivered, p50 0.39 / p99 2.96 / p99.9 10.3 / max 21.0 ms, server thread 44.0 % of one core (4.40 us per
packet), RSS 21 MiB, no shed: no regression (the relay path is untouched; within run-to-run noise).

Forged-request CPU (`forged_flood_cpu_3000_per_s`, release, review I2): 3001 req/s for 10 s, each a new TCP
connection with a 200-byte body and a junk signature from 3000 client addresses (trusted header, 1/s each): all
30 000 answered 401 after 30 000 verifies; server thread 15.0 % of one core, **50 us per forged request end to end**
(the verify alone is about 28 us); at the 6000/s global cap about 30 % of one core.

Re-run of the 500-room load after the F1/F3/F5 fixes (release, default egress now 64 MiB/s): 40 001 in / 60 002 out
pkt/s, 100.00 % delivered, latency p50 0.34 / p99 2.15 / p99.9 19.2 / max 34.5 ms, server thread 42.5 % of one core
(4.25 us per packet), RSS 21 -> 21 MiB, no shed or limits hit: no regression (44.7 % before).

With all 5000 clients connecting in the same instant (an earlier run without staggering), 15 connections (0.3 %) were
reset and one heartbeat took 1.06 s (a SYN retry): the listen backlog (finding F5).

Ed25519 `verify_strict` on one pinned core: **35 176 verifies per CPU-second** (35 155/s wall on the shared vCPU);
plain `verify` 40 198/s. The global signed-request cap (`auth_global_per_s` 3000) is about 9 % of one core.

Reading: on one vCPU the target (500 rooms at ten times the expected traffic, plus 5000 presence sessions) uses about
45 % + 7.5 % of the core. At this traffic the relay thread's limit is about 1200 rooms; the configured global egress
cap was 16 MiB/s and bound first, at about 530 rooms; it is now 64 MiB/s (F3), so the core binds first.

## 3. Findings

Ranked. F2 was fixed in Task 11; F1, F3, F4 and F5 in the follow-up (2026-12-13), F1 with a stated residual.

1. **F1 (Important, fixed, with a residual): the global signed-request bucket was a denial lever.** `Auth::check`
   took the global bucket (`auth_global_per_s`, then 3000, burst 6000) before the signature check, so requests with a
   valid-looking header set and a junk signature used it up: 6000 req/s from 200 IPv4 addresses (30/s each, under
   the 50/s per-address bucket) left an honest client 4 of 20 (20 %); about 60 addresses were enough.
   **First fix** (commit 5eaaf43): a per-source sketch of *failed* verifications before the global bucket. Review
   found two Critical holes in it. C1: requests that never reached the verify (a declared oversize body, an aborted
   or stalled body, the time in flight) took a global token and were charged to nobody. C2: the sketch window
   reset on any other second, so a charge stamped before the body await (a stale `now`) wiped the current counts.
   **Fix as it stands** (`src/auth.rs`, `src/relay/sketch.rs`, `src/limits.rs`, `src/config.rs`):
   - A declared `Content-Length` over the limit is answered `413` before anything is charged or taken.
   - The **source gate** charges every remaining request to its source when it starts. The charge is refunded
     (saturating, and only in the same second) when the request is accepted: signature, ban, per-key bucket and
     nonce all pass. Fix round 3 moved the refund there; before, it came right after the verify, so banned keys,
     keys over their bucket and replays were refunded although each cost a verify and a global token. Junk signatures, unknown key ids, body
     errors, stalled bodies and in-flight time therefore all count against the source. Nothing is charged to the
     key a request names.
   - Then the global bucket, then the key lookup. An unknown key id gets the token back and the same `401`.
   - The sketch window only moves forward. A charge for an earlier second counts in the current window, and a
     refund for another second is ignored. Times are read under the lock when charging.
   - Fine tier (`auth_fail_per_src_per_s` 5 per /64, IPv4 address): always on. It is raised to
     `auth_fail_shared_per_s` 200 for a loopback, private, link-local, CGNAT or unique-local peer when no trusted
     client header is set (review I1c). Since fix round 3 this means loopback and RFC 1918 (IPv6 loopback and
     unique-local); CGNAT counts only with `auth_shared_include_cgnat`. Under pressure the /24 tier (50/s) also
     covers 127.0.0.0/24, so the effective shared allowance is then 50/s.
   - Coarse tiers (`auth_fail_per_48_per_s` 50 per /48 or IPv4 /24, `auth_fail_per_32_per_s` 300 per /32 or IPv4
     /16; were 20 and 100): only while the global bucket is below half full (review I1b).
   - Count-min with two counters per prefix in every tier (review I3; collision figures in the RUNBOOK).
   - `auth_global_per_s` raised to 6000 (burst 12 000).
   - A startup `WARNING` when `http_bind` is loopback/private and no trusted header is set (review I1a; also in the
     RUNBOOK).

   Evidence:
   - `forged_signature_flood_from_many_addresses`: 6 junk kinds at 2 x the global rate. Every kind gives honest
     12/12 and victim 12/12 (RED before: 4/12 for oversize, aborted and stalled; 8/12 for the resetter).
   - `shared_address_and_neighbours_keep_working_below_the_thresholds`: 40/40 and 10/10 (RED before: 0/40, 0/10).
   - `tests/auth.rs`:
     - `failed_verifications_are_charged_to_the_source_only`
     - `successful_requests_are_refunded_to_the_source`
     - `unknown_key_and_bad_signature_answer_identically`
     - `empty_global_bucket_hides_whether_a_key_exists` (RED before: 429 against 401)
   - Sketch unit tests: `a_stale_charge_never_wipes_the_current_second` (RED with the old roll),
     `refund_only_in_the_charged_second`, `coarse_tiers_only_when_asked_and_fine_limit_override`.

   **Anti-enumeration, precisely:** status, headers and body are identical for an unknown key id and a bad
   signature (asserted). An empty global bucket gives the same 429 for both, because the token is taken before the
   lookup. What remains is timing. An unknown key id is answered before the body is read and without a verify; a
   known key waits for the body and one Ed25519 verify (about 28 us). Key ids are 64 bits of SHA-256(public key),
   so this only confirms ids an attacker already has. It cannot enumerate them. The sentence "the response is the same `401`" in the first fix was true for the status and body, but
   it hid the 429 difference when the bucket was empty; that difference is now gone.

   **Honest residual with registered keys:** accepted requests are refunded, so self-registered keys sending valid
   requests spend the global bucket. They are capped by `auth_key_per_s` (10/s per key) and the per-address bucket
   (50/s; IPv6 also 200/s per /48). Draining 6000/s takes about 600 registered keys from at least 120 addresses (or
   30 IPv6 /48s). Each key costs a proof of work, and 600 keys take at least 2 minutes of the global registration
   bucket (5/s) at 1/s per address or /48. Banned keys and replays stay charged (tests below).

   **Honest residual with forged requests:** the gate is per source, so an attacker with enough sources still
   reaches the global bucket.
   - Draining 6000/s takes about 1200 addresses at 5/s each. While the coarse tiers apply (under pressure), they
     must sit in at least about 120 /24s (or /48s) and 20 /16s (or /32s). The review's earlier figure was about
     600 addresses in as few as about 30 /16s, at 3000/s and the old tiers.
   - Measured: 2000 sources at 1/s, honest 8/8. 12 000 sources at 1/s (each in its own /16), honest 4/8.
   - The CPU cost per forged request is more than the verify. Measured end to end (`forged_flood_cpu_3000_per_s`,
     release, a new TCP connection per request: accept, hyper parsing, gate, lookup, a 200-byte body read, SHA-256,
     one failing `verify_strict`): **50 us per request. 3000/s is 15.0 % of one core (30 000 requests, all 401,
     30 000 verifies), so the 6000/s cap is about 30 %.** Nothing is stored.

2. **F2 (Important, fixed): one IPv6 /48 could take the whole global registration allowance.** The per-address
   registration bucket was keyed by /64; a site rotating its 65 536 /64s took 167 of 170 registrations in 30 s and
   honest users got 2 of 10 through. Fix: `Auth::gate_register_addr` keys that bucket by the /48
   (`bucket_ip48`), one line plus doc (`src/auth.rs`, RUNBOOK "Registration"); now 34 accepted, honest 10/10. Test:
   `registration_flood_one_address_and_one_48` (RED before the fix, GREEN after). An IPv4 attacker with many
   addresses can still do it; that is the stated "speed bump, not a wall".
3. **F3 (Capacity, closed by ruling): `relay_egress_bytes_per_s` (16 MiB/s) capped the relay at about 530 rooms of
   the load profile** (31.5 KiB/s per room); at 1000 rooms 47 % of the packets were dropped as `egress_limited`
   while the thread had CPU left (59 %). Ruling: the default is now **64 MiB/s** (`src/config.rs`; about 537 Mbit/s,
   512 Mibit/s), still validated non-zero (`bad(|c| c.relay_egress_bytes_per_s = 0)` in the config test). The
   RUNBOOK capacity section says operators with less uplink must lower it, with a 100 Mbit/s example. Measured with
   64 MiB/s: 1000 rooms 100 % delivered, 82.7 % CPU (the core, not the cap, is now the limit, at about 1200 rooms of
   this profile). The load test `relay_load_1000_rooms_egress_16mib` keeps the old value as a comparison.
4. **F4 (Capacity, closed by ruling): `events_waiters_max` (5000) equalled the 5000-session target.** With 5000
   online clients each holding a long-poll, all places were taken. Ruling: default **12 000**, the per-address (8)
   and aged-reserve (20 %) rules unchanged; `http_max_connections` raised from 8192 to 16 384 and a new validation
   requires `events_waiters_max < http_max_connections` (each long-poll holds a connection; config test
   `bad(|c| c.events_waiters_max = c.http_max_connections)`). Memory per waiter, measured by the presence run (RSS
   delta / sessions, client and server in one process, so an upper bound): **32.2 KiB per online client with its
   held poll**; 12 000 waiters at most about 380 MiB. In the RUNBOOK capacity section.
5. **F5 (Minor, fixed): listen backlog under a synchronized connect storm.** 5000 clients connecting in the same
   instant: 15 resets, 1 s SYN retries (Tokio's `TcpListener::bind` uses a backlog of 1024). Fix: the API listener is
   built with socket2 (`run::http_listener`: reuse-address, non-blocking, `listen(http_listen_backlog)`), new config
   `http_listen_backlog` default 4096, validated 1 to 65535. Test `tests/smoke.rs`
   `http_listener_uses_the_configured_backlog`: nobody accepts; with backlog 2 at most 6 of 40 connects complete
   within 400 ms, with backlog 64 all 40 do (observable: Linux queues backlog + 1 completed connections). A mutation
   to a fixed `listen(1024)` fails it. RUNBOOK: Linux caps the backlog at `net.core.somaxconn` (4096 on this box and
   by default since 5.4; `ss -ltn` shows it as Send-Q), raise it if lower. Client reconnect jitter stays required.
6. **Known limits confirmed (not new):** a JOIN flood from real addresses in five or more /32s (IPv6) or /16s (IPv4)
   can use up the global JOIN bucket (1000/s, burst 2000) and delay honest JOINs (8 /32s used 1600 of the 2000 burst,
   an honest JOIN still went through the next second); a spoofed HELLO flood above 100 000/s starves new handshakes
   (Task 8). Neither touches established rooms.

7. **F6 (Important, final review I1, partly fixed, residual documented): registration from many networks.** The per-address
   bucket (1/s) allowed ten addresses of one network to take the global 5/s. Fixed: per-/24 (2/s) and per-/16 (4/s) tiers
   (IPv6 /48 and /32) after the proof of work; refused attempts with a valid proof count as pressure and raise the PoW
   (cap now 28 bits); one name skeleton gets 60 new owners an hour (registrations and renames into it count together, final fix 2); never-used accounts expire after 14 days (number free
   at once); `keys_max` (2 million) bounds the key cache. Residual: addresses in five or more /16s still take the global
   bucket (measured: honest 1/10 with ten /16s), at the PoW price; accounts used once stay. (Final fix 2: a rename into a name shares the hourly new-owner count with registrations, so register-then-rename no longer squats a name in minutes; the hide purge is lazy, no whole-table walk under the hub lock.) Thresholds unchanged (ruling:
   document, do not tune).
8. **F7 (Critical, final review C2, fixed): header off behind a proxy.** With no trusted header the shipped systemd config
   put every client on one address (numbers in the table). Now `deploy/config.toml` ships the header pair active, the
   server refuses to start without a header unless `allow_shared_client_address = true`, and requests from the proxy
   without the header are counted (`proxy_no_header`, one warning).

## 3a. Next hardening (not done; review design, with the re-review's corrections)

Reserve most of the global verify budget for (key id, source prefix) pairs that were accepted recently:
- A fixed-size, keyed-hash table of pairs (key id, source /64 or IPv4 /32), aged out after some minutes. No
  allocation per request; a collision only grants the reserve to a stranger.
- The global bucket gets a reserved sub-bucket of about 2/3 of `auth_global_per_s` that only such pairs may draw
  from. Everyone else, including new pairs, shares the remaining third.
- **Each pair gets its own cap on reserve draws** (about the per-key rate). Otherwise one pair could empty the
  reserve.
- **Any failure demotes or evicts the pair**: a bad signature, a ban, a replay or the per-key limit. Without this,
  an attacker with one registered key could verify once from each of many addresses, seed one pair per address,
  and then spend the reserve from all of them.

A distributed forged flood (the F1 residual) could then only take the unreserved third, and clients already known
from their address would keep their verifies. This is not implemented now (ruling).

## 4. Fuzzing

`server-rs/fuzz/fuzz_targets/http_signed_request.rs` (new): arbitrary method/route, path, the four signature headers
(garbage, or a real signature by a registered key over exactly what is sent so the handlers parse arbitrary bodies),
a fuzzed extra header, skewed timestamps; through the real router on a current-thread runtime with an in-memory
store. Asserts no panic and no 5xx other than 503. `./dev server fuzz run http_signed_request -- -max_total_time=60`:
243 530 runs, cov 7529, no crash. After fix round 2 the fuzz config also loosens `auth_fail_*` (most inputs fail
verification from one address; otherwise the source gate would answer 429 and the handlers would go unreached):
220 399 runs, cov 7700, no crash.

## 5. Mutations (each scenario failed against its own broken defence, then the code was restored)

PoW difficulty constant; nonce check skipped; per-target daily friend-request cap off; per-address long-poll cap off;
new-key gate for public listings off; per-/48 pending-join cap off; weight-1 reporters counted as established;
registration bucket back to /64; nonce stored before the signature check; bad JSON answered 500; header read timeout
off; one address bucket for everyone; client address logged; relay replay window off; HELLO per-source sketch off;
JOIN per-source sketch off; member share off; malformed datagrams answered.

Follow-up (F1, F5): per-source failure gate skipped; bad signature not charged to the source; unknown key id not
charged; global bucket taken before the gate again; API listener with a fixed `listen(1024)`. Each failed its test
(`forged_signature_flood_from_many_addresses`, `failed_verifications_are_charged_to_the_source_only`,
`http_listener_uses_the_configured_backlog`).

Fix round 2 (review C1, C2, I1, anti-enumeration), each failed its test, then restored (files touched):
- declared-size check skipped: `oversized_body_refused_before_signature_verification`;
- no refund on a successful verify: `successful_requests_are_refunded_to_the_source` (and the nonce-flood test);
- global bucket taken before the source gate: `forged_signature_flood_from_many_addresses`;
- coarse tiers always on: `shared_address_and_neighbours_keep_working_below_the_thresholds`;
- no shared-address allowance: the same;
- key lookup (unknown key answered) before the global bucket: `empty_global_bucket_hides_whether_a_key_exists`,
  `failed_verifications_are_charged_to_the_source_only` and two older auth tests;
- startup warning for any bind without a trusted header: `startup_warnings_for_a_shared_address_and_a_low_file_limit`;
- sketch window moving back: `a_stale_charge_never_wipes_the_current_second`, and in the abuse resetter case (with
  the old auth path) honest 8/12.
