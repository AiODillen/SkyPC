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
| PoW difficulty under a rush | 200 registrations in 30 s (400/min, threshold 10/min) | difficulty rises, <= max, back to base after an hour | 4, 5, 6, 7, 7, 8, 8, 8, 8, 9, 9 bits, then 4 |
| Signed-request replay | one captured request sent 500 times | accepted once | 1 |
| Clock-skew storm | 500 requests outside +-60 s | 0 accepted; all carry `X-Server-Time`; nothing stored | 0; 500/500; nonce memory unchanged |
| Fresh-nonce storm, one key | 2000 at once, then 2000 over 10 s | passed the key bucket <= 40 + 10/s x 10 + 1 = 141; nonces <= per-key quota (1240) | 99 passed; 100 nonces |
| Forged-signature flood | 60 000 requests in 10 s (2 x `auth_global_per_s`) from 200 IPv4 addresses, a registered key id, a junk signature | nothing stored per forged request | nothing stored; **honest client 4/20 = 20 % (finding F1)** |
| Friend-request spam | 1 aged key to 200 targets in 200 s; 20 fresh keys; 60 aged sybils on 60 addresses to one victim | open <= min(50, 10 + 10/min); fresh 0; victim inbox <= 20/day; queue <= 64 | 43 open; fresh 0; inbox 20; queue 20 |
| Presence and long-poll flood | 1000 heartbeats from one key in 60 s; 30 long-polls behind one address; 60 fresh keys polling (cap 40) | heartbeats <= 3 + 12/min + 1; <= 8 polls per address; fresh keys <= 80 % of the cap; an aged honest key still gets a poll | 14; 8 (the rest 503); 32; held |
| Listing spam | 1 key publishes 50 times; 30 fresh keys; 400 aged keys behind one address | 1 live listing per key; fresh 0; one address <= `finder_addr_burst` (200) | 1; 0; 200 |
| Join-request flood on one listing | 30 strangers in one /48, then 100 on 100 /48s | one /48 <= 4; strangers <= 16; a friend of the host still joins | 4; 16; friend 202 |
| Report brigade | 50 fresh, 50 young (1 day), 2 established (10 days) keys report one player; then a 3rd established | no mute below 3 established reporters; fresh reports not stored; the 3rd established mutes (control) | not muted; 52 stored; muted after the 3rd |
| Garbage and oversized requests (real TCP) | 12 kinds: binary junk, HTTP/2 preface, unknown path, bad JSON, declared 10 MB body, 1 MiB chunked body, 100 KB header, 1 MB of headers, bad or duplicate Content-Length, signed route without or with junk signature | 4xx or closed, never 5xx; the server answers afterwards | 400, closed, 404, 400, 413, 413, 401, 431, 400, 400, 401, 401; up |
| Slow requests (real TCP, header timeout 1 s, request timeout 2 s) | headers one byte per 200 ms; body 10 bytes per 200 ms; 300 slow connections held open | headers cut <= 2.5 s; body 408 <= 3.5 s; honest request 200 in < 500 ms | cut after 1.0 s; 408 after 2.0 s; honest 0.5 ms |
| Hostile HTTP flood vs honest client (real TCP) | 2000 req/s of garbage (unsigned, junk signature, bad JSON, unknown path) from 40 tasks and changing addresses, 3 s | honest signed requests all 200, p99 < 200 ms; no 5xx | honest 19/19, p50 9.6 ms, p99 11.0 ms (debug build) |
| No address in logs or SQLite (real TCP and UDP) | register, friends, presence, listing, join, room, relay DATA, report, `DELETE /v1/me` from two client addresses (IPv4 and IPv6, trusted header) | neither address, `127.0.0.1`, `::1`, `::ffff:`, a relay client port, nor the raw address bytes in the log lines, `skypc.db`, `-wal`, `-shm` | clean (742 log bytes, 180 224 store bytes) |
| UDP amplification, 15 message kinds from unproven or spoofed sources | 2000 each: HELLO; HELLO with dirty padding; JOIN with forged cookie; JOIN with own cookie and junk ticket; RESUME forged and junk; REBIND, DATA, KEEP, LEAVE, KICK, TRANSFER with a sniffed conn id from the member's spoofed address; a captured host broadcast replayed; relay-to-client types; random garbage | bytes out / bytes in <= 1 for every kind and every single packet; replies only to the source; no member moved | worst kind HELLO 0.281 (18/64); JOIN with own cookie 0.008; RESUME 0.004; every other kind 0 |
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
| 1000 | 80 000 | 63 800 | 53 % | 0.74 / 31.8 / 60.2 / 63.5 ms | 59 % | 4.1 us | 35 -> 35 MiB | 1.19 M `egress_limited`, 5408 shed (finding F3) |
| 1000, egress cap 64 MiB/s | 80 000 | 120 000 | 100.00 % | 1.3 / 26.6 / 42.3 / 46.2 ms | 82.7 % | 4.1 us | 35 -> 35 MiB | none |

Soak (`relay_soak_500_rooms_5_min`): 500 rooms for 300 s measured: 40 000 in / 60 000 out pkt/s, 100.00 % delivered,
12.08 M forwarded, latency p50 0.34 / p99 2.5 / p99.9 20.5 / max 63.9 ms, server thread 42.9 % of one core (4.3 us per
packet), RSS 21 MiB at every minute (21, 21, 21, 21, 21): no growth; no shed, no drops.

Presence (5000 registered keys, each sends a signed heartbeat every 15 s and holds a `GET /v1/events?wait=25`
long-poll, renewed when it answers; distinct client addresses through the trusted header):

| Sessions | Heartbeats/s | OK | Latency p50 / p99 / max | Online / polls held | Server thread CPU | RSS |
| --- | --- | --- | --- | --- | --- | --- |
| 5000 | 333 | 10 000 / 10 000 | 0.24 / 0.93 / 4.4 ms | 5000 / 5000 (= `events_waiters_max`, finding F4) | 7.5 % of one core (224 us per heartbeat, poll renewals included) | 166 -> 179 MiB (both sides) |

With all 5000 clients connecting in the same instant (an earlier run without staggering), 15 connections (0.3 %) were
reset and one heartbeat took 1.06 s (a SYN retry): the listen backlog (finding F5).

Ed25519 `verify_strict` on one pinned core: **35 176 verifies per CPU-second** (35 155/s wall on the shared vCPU);
plain `verify` 40 198/s. The global signed-request cap (`auth_global_per_s` 3000) is about 9 % of one core.

Reading: on one vCPU the target (500 rooms at ten times the expected traffic, plus 5000 presence sessions) uses about
45 % + 7.5 % of the core. At this traffic the relay thread's limit is about 1200 rooms; the configured global egress
cap (16 MiB/s) binds first, at about 530 rooms.

## 3. Findings

Ranked; F2 was fixed in this task, the others are open for the controller.

1. **F1 (Important, open): the global signed-request bucket is a denial lever.** `Auth::check` takes the global
   bucket (`auth_global_per_s` 3000, burst 6000) before the signature check, so requests with a valid-looking header
   set and a junk signature use it up. Scenario `forged_signature_flood_from_many_addresses`: 6000 req/s from 200
   IPv4 addresses (30/s each, under the 50/s per-address bucket) -> an honest client gets 4 of 20 requests through
   (20 %) for as long as the flood runs. It needs about 60 IPv4 addresses (or 15 IPv6 /48s at 200/s each) sending
   at their per-address rate. Nothing is stored and the CPU stays bounded (3000 verifies/s is about 9 % of a core),
   so this is availability only. Options: a separate small bucket for unknown key ids; charge the global bucket only
   after a cheap pre-check; or accept and rely on the reverse proxy / CDN. A pre-verify per-key-id bucket would be a
   worse lever (it lets anyone lock a known key out), so this needs a design call, not a local fix.
2. **F2 (Important, fixed): one IPv6 /48 could take the whole global registration allowance.** The per-address
   registration bucket was keyed by /64; a site rotating its 65 536 /64s took 167 of 170 registrations in 30 s and
   honest users got 2 of 10 through. Fix: `Auth::gate_register_addr` keys that bucket by the /48
   (`bucket_ip48`), one line plus doc (`src/auth.rs`, RUNBOOK "Registration"); now 34 accepted, honest 10/10. Test:
   `registration_flood_one_address_and_one_48` (RED before the fix, GREEN after). An IPv4 attacker with many
   addresses can still do it; that is the stated "speed bump, not a wall".
3. **F3 (Capacity, open): `relay_egress_bytes_per_s` (16 MiB/s) caps the relay at about 530 rooms of the load
   profile** (31.5 KiB/s per room); at 1000 rooms 47 % of the packets are dropped as `egress_limited` while the
   thread has CPU left (59 %). At the spec's expected traffic (a few KiB/s per room) the cap allows several thousand
   rooms. Decide the profile; if heavier traffic is expected, raise the cap (the CPU allows about 1200 rooms at this
   profile on one core) or size it to the uplink.
4. **F4 (Capacity, open): `events_waiters_max` (5000) equals the 5000-session target.** With 5000 online clients each
   holding a long-poll, all places are taken; the next client's poll is refused with 503 (the fresh-key share is
   reserved, aged keys get the rest). `http_max_connections` (8192) also has to cover the polls plus the ordinary
   requests. Raise both together if the target is meant as the normal online count, or make the client hold a
   long-poll only while a menu that needs it is open.
5. **F5 (Minor, open): listen backlog under a synchronized connect storm.** 5000 clients connecting in the same
   instant: 15 resets, 1 s SYN retries (Tokio's default backlog, 1024). Behind the reverse proxy this is the proxy's
   socket; when served directly, a larger backlog (socket2 listener) and client jitter on (re)connect would cover it.
   The clients' reconnect jitter is already in the wire document; keep it.
6. **Known limits confirmed (not new):** a JOIN flood from real addresses in five or more /32s (IPv6) or /16s (IPv4)
   can use up the global JOIN bucket (1000/s, burst 2000) and delay honest JOINs (8 /32s used 1600 of the 2000 burst,
   an honest JOIN still went through the next second); a spoofed HELLO flood above 100 000/s starves new handshakes
   (Task 8). Neither touches established rooms.

## 4. Fuzzing

`server-rs/fuzz/fuzz_targets/http_signed_request.rs` (new): arbitrary method/route, path, the four signature headers
(garbage, or a real signature by a registered key over exactly what is sent so the handlers parse arbitrary bodies),
a fuzzed extra header, skewed timestamps; through the real router on a current-thread runtime with an in-memory
store. Asserts no panic and no 5xx other than 503. `./dev server fuzz run http_signed_request -- -max_total_time=60`:
243 530 runs, cov 7529, no crash.

## 5. Mutations (each scenario failed against its own broken defence, then the code was restored)

PoW difficulty constant; nonce check skipped; per-target daily friend-request cap off; per-address long-poll cap off;
new-key gate for public listings off; per-/48 pending-join cap off; weight-1 reporters counted as established;
registration bucket back to /64; nonce stored before the signature check; bad JSON answered 500; header read timeout
off; one address bucket for everyone; client address logged; relay replay window off; HELLO per-source sketch off;
JOIN per-source sketch off; member share off; malformed datagrams answered.
