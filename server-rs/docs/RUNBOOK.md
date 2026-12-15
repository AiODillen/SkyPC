# skypc-server operator run-book

For the person who runs the SkyPC online server: install, configure, operate, moderate, recover. The wire protocol is in
`docs/superpowers/specs/online-wire.md`, the abuse and load measurements in `docs/superpowers/specs/online-abuse-results.md`.
Everything below is checked against the code of this branch (`src/config.rs` for keys and defaults). Host names and
addresses are placeholders (`online.example.org`, `203.0.113.x`).

Contents: 1 Overview - 2 Requirements - 3 Install - 4 Configuration - 5 Reverse proxy - 6 Firewall and kernel - 7 Secrets and
files - 8 First start - 9 Health, logs, privacy - 10 Backups - 11 Upgrade and rollback - 12 Restart and drain - 13 Moderation
CLI - 14 Capacity - 15 Known limits and next hardening - 16 Incident playbooks - 17 Pre-launch checklist - 18 Behaviour
reference (clock, store, privacy, moderation, registration, signed requests, friends, presence, finder, relay).

## 1. Overview

One static binary, `skypc-server`, serves two things from one process:

- **HTTP API** (`http_bind`, default `127.0.0.1:8080`): registration with proof of work, signed requests (Ed25519), friends,
  presence, long-poll events, the party finder, reports. Plain HTTP/1.1; **TLS ends at your reverse proxy**.
- **UDP relay** (`relay_bind`, default `0.0.0.0:7777`, only with `relay_enabled = true`): forwards the clients' end-to-end
  encrypted game packets between the members of a room. It never sees game data and keeps no game state. Its port is
  published **directly**, not through the proxy.
- **Store**: one SQLite file (`store_path`, WAL). It holds keys, tags, friends, blocks, reports, bans and the audit table.
  Presence, events, listings, rooms and tickets live in memory only. No IP address is ever written to disk.
- **Admin**: a local command line, `skypc-server admin ...`, on the same binary and config. There is no admin endpoint on
  any socket.
- One process, one node: there is no clustering. A restart drains first (section 12) and clients reconnect.

```
 game clients --TLS--> reverse proxy --HTTP--> 127.0.0.1:8080  skypc-server  ---> SQLite file (/var/lib/skypc-server)
 game clients ------------ UDP 7777 (nftables notrack) -------> relay in the same process
 operator -----> `skypc-server admin ...` (local, same user) --> the same SQLite file
```

## 2. Requirements

- Linux x86-64, any kernel with `epoll` (4.x or newer; `somaxconn` defaults differ before 5.4, see section 6).
- One CPU core is enough for the measured capacity (500 rooms, 5000 presence sessions; section 14). RAM: 1 GiB is a safe
  limit (about 380 MiB at 12000 held long-polls). Disk: the store is small (tens of MiB for thousands of accounts); keep
  backup space for a few copies.
- A reverse proxy with TLS for the API (nginx or Caddy examples in `deploy/`), a public UDP port for the relay.
- Upstream bandwidth for the relay: the default egress cap is 64 MiB/s (about 537 Mbit/s). **Lower it to your uplink**
  (section 14) or the provider drops the excess unfairly.
- An NTP client in slewing mode (chrony) on the host (section 16, clock step).
- To build from source: the toolchain pinned in `rust-toolchain.toml` (1.95.0). Or podman/docker for the image.

## 3. Install

Both paths use the files in `server-rs/deploy/`. The binary is static (musl), about 7 MB. Build instructions: `server-rs/README.md`.

### 3a. Container image (podman or docker)

```sh
# from the repository root; the named context `repo` supplies the GPL text for the image
podman build -t skypc-server --build-context repo=. -f server-rs/Containerfile server-rs
```

**Warning: the `repo=` named context exposes the whole directory to the build** (only `LICENSE` is read from it). The workspace
root holds ROMs, saves and credentials: never `COPY` wholesale from `repo`, and for a release point `repo=` at a clean checkout
(a worktree or `git archive` output). `server-rs/.containerignore` keeps the main context clean (target/, .git, `*.nds`, `*.sav`,
`*.db`, `resume.key`, `.superpowers/`, `wt/`, data dirs). The base image is pinned by digest in the `Containerfile`; when you bump
`RUST_VERSION` in it (and in `rust-toolchain.toml`), pull the new tag, read its digest with `podman image inspect ... -f
'{{.RepoDigests}}'` and change `RUST_DIGEST` together with it.

The image is `FROM scratch`: the binary, `/licenses`, an empty `/data` and nothing else (no shell, no libc, no package
manager), user `65532:65532`, `VOLUME /data`, `EXPOSE 8080/tcp 7777/udp`, stop signal SIGTERM. Size 6.8 MB. Run it with a read-only root:

```sh
podman volume create skypc-data
podman run -d --name skypc-server --restart=on-failure --stop-timeout 30 \
    --read-only --tmpfs /tmp --cap-drop=all --security-opt no-new-privileges \
    --memory 1g --pids-limit 256 --ulimit nofile=65536:65536 \
    -v skypc-data:/data \
    -v /etc/skypc/config.toml:/etc/skypc/config.toml:ro \
    -p 127.0.0.1:8080:8080 -p 7777:7777/udp \
    skypc-server
```

`/data` belongs to uid 65532. A named volume inherits that; a bind mount must be writable for it (`chown 65532:65532`, or with
rootless podman `-v /srv/skypc:/data:U`), else the server cannot create its store. `--tmpfs /tmp` is only a precaution (the server
keeps SQLite's temporary data in memory, `temp_store=MEMORY`). What address the server sees for clients depends on the network mode:
section 5.

Start from `deploy/config.container.toml` (it sets `http_bind = "0.0.0.0:8080"` inside the container, `store_path =
"/data/skypc.db"`, your `audience`, and the relay). Publish the API on the host's loopback only. The only writable path is
`/data` (the store, its `-wal` and `-shm` files, and `resume.key`). Running the CLI: `podman exec skypc-server
/skypc-server --config /etc/skypc/config.toml admin show Name#1234`. Checked by `./dev server image-test`
(`deploy/image-test.sh`): build, read-only start, health route, one signed request, `admin purge-expired` and `admin
backup` inside, SIGTERM exit code 0.

### 3b. Binary and systemd

```sh
install -m 0755 target/release/skypc-server /usr/local/bin/skypc-server      # or: podman cp
useradd --system --home-dir /var/lib/skypc-server --shell /usr/sbin/nologin skypc
install -d -m 0750 -o root -g skypc /etc/skypc
install -m 0640 -o root -g skypc deploy/config.toml /etc/skypc/config.toml   # then edit it
install -m 0644 deploy/skypc-server.service /etc/systemd/system/
systemctl daemon-reload && systemctl enable --now skypc-server
```

The unit runs as the dedicated user `skypc` (a fixed user so the admin CLI can run as the same user), `StateDirectory`
`/var/lib/skypc-server` (mode 0700, the only writable path: `ProtectSystem=strict` plus `ReadWritePaths`), `LimitNOFILE=65536`
(one descriptor per connection; `http_max_connections` is 16384), `TimeoutStopSec=30` (SIGTERM drains for `drain_s`,
20 s), `MemoryMax=1G`, `TasksMax=256`, an empty capability set, `NoNewPrivileges`, `PrivateTmp`, `RestrictAddressFamilies=AF_INET
AF_INET6 AF_UNIX` (AF_UNIX: tokio's signal driver wakes itself through a `socketpair(AF_UNIX)`; without it SIGTERM cannot drain), `SystemCallFilter=@system-service`, `Restart=on-failure` with `RestartSec=5` and at most 10 starts per 300 s (then the unit stays `failed`: fix the cause, `systemctl reset-failed skypc-server`, start it). It binds only
ports above 1024, so it needs no capabilities. Edit `ReadWritePaths` and `StateDirectory` together if you move the store.
The server logs a warning at start if its open-file limit is below `http_max_connections` + 256.

## 4. Configuration

`skypc-server --config <file.toml>` (no argument: all defaults, store `skypc.db` in the working directory). Missing
keys take their defaults; **unknown keys are an error**, and so are inconsistent values (the server refuses to start). The
annotated example with every key and its default is `deploy/config.toml`; `tests/deploy.rs` fails if a key is missing from
it or a commented default differs from the code. The reference below is the same list with the meaning of each key. Details
of the numbers (why 20/s, what they protect) are in the behaviour sections (18).

Keys an operator must decide: `audience` (your public API host name; clients sign for it), `store_path`, `relay_enabled`,
`relay_egress_bytes_per_s` (your uplink), `trusted_client_header` + `trusted_proxy_source` (behind a proxy; without them the
server refuses to start unless `allow_shared_client_address = true`), `min_build`,
`name_denylist`, `admin_label`. Relative paths (`store_path`) resolve against the working directory: use absolute ones.

**Config validation highlights:** `tag_min`/`tag_max` four digits (1000 to 9999); `trusted_client_header` and `trusted_proxy_source`
only together (header name and IP address); `pow_base_difficulty <= pow_max_difficulty <= 32`; `events_waiters_max` below
`http_max_connections`; `finder_pending_per_listing + finder_pending_friends_reserved < events_queue_cap`;
`admin_actions_max >= report_auto_mute_max_per_day + 100`; `relay_players_per_room` 2 to 4; `relay_egress_bytes_per_s`
non-zero; `known_roms` entries `<eu|us|jp>-<40 lowercase hex>`; the store must be opened with the same tag limits as the
config. Most limits must be non-zero.

### Configuration reference (all 150 keys)

Defaults are the built-in values (`Config::default()`); "unset" keys are off.

#### Deployment and serving

| Key | Default | Meaning |
| --- | --- | --- |
| `store_path` | `skypc.db` | The SQLite store file. |
| `audience` | `"localhost"` | Audience bound into every signed request: the public host name clients sign for. |
| `http_bind` | `"127.0.0.1:8080"` | TCP address the HTTP API binds (plain HTTP behind the reverse proxy). |
| `http_header_timeout_s` | `10` | Time a client has to send a request's headers, seconds (slow-request protection). |
| `http_request_timeout_s` | `15` | Time to answer one request, seconds; `GET /v1/events` instead gets `events_wait_max_s` + 10. |
| `http_max_connections` | `16384` | HTTP connections held at once; more are closed at accept. |
| `http_listen_backlog` | `4096` | Listen backlog of the API socket (connections the kernel queues before accept); the kernel caps it at `net.core.somaxconn`. 1 to 65535. |
| `drain_s` | `20` | SIGTERM/SIGINT drain: in-flight HTTP requests and the relay get at most this long, seconds. |
| `clock_skew_s` | `60` | Allowed clock skew on signed requests, seconds. |
| `body_limit_bytes` | `65536` | Request body limit, bytes. |
| `trusted_client_header` | unset | Header carrying the real client address behind a reverse proxy; off (None) by default. Active in `deploy/config.toml` (`"X-Real-IP"`). |
| `trusted_proxy_source` | unset | Only trust that header when the peer is this proxy; off (None) by default. Active in `deploy/config.toml` (`"127.0.0.1"`). |
| `allow_shared_client_address` | `false` | Start without `trusted_client_header`. Without one of the two the server **refuses to start** (section 5). Only for clients that reach the server directly (no proxy, no NAT). |
| `name_denylist` | unset | Name deny list: a file with one lowercase word per line, loaded at startup; a name whose look-alike skeleton contains a word is refused. Off (None) by default. |
| `admin_label` | `"admin"` | The only operator identity written to the audit table (a label, not a person). |
| `min_build` | `0` | Lowest client build number the finder serves; older builds get `426` (0: any build). |
| `known_roms` | the three retail dumps (`eu-c838a5ad...`, `us-5fa96ca8...`, `jp-7785138d...`) | Known ROM dumps, `<region>-<SHA-1 of the .nds>`; a listing's `rom` must be one of them (empty: any well-formed). |

#### Relay (UDP)

| Key | Default | Meaning |
| --- | --- | --- |
| `relay_replay_window` | `1024` | Relay replay window (packets). |
| `relay_room_bytes_per_s` | `32768` | Relay sustained rate per room, bytes per second. |
| `relay_room_burst_bytes` | `524288` | Relay one-time reserve per room after the host announces a transfer, bytes (a save). |
| `relay_room_bucket_bytes` | `65536` | Relay per-room bucket size, bytes (ordinary jitter; the reserve is separate). |
| `relay_transfer_interval_s` | `30` | Least time between two transfer announces of a room, seconds. |
| `relay_conn_pkts_per_s` | `200` | Relay packets per second per connection (checked first, junk counts too). |
| `relay_conn_pkts_burst` | `400` | Relay packet bucket per connection. |
| `relay_conn_bytes_per_s` | `65536` | Relay ingress bytes per second per connection. |
| `relay_conn_bytes_burst` | `1048576` | Relay ingress byte bucket per connection (holds a save). |
| `relay_member_share_pct` | `60` | Share of the room's sustained budget one member may use while the others are active, percent. |
| `relay_idle_s` | `30` | Idle room member dropped after, seconds. |
| `relay_enabled` | `false` | Start the UDP relay (off by default; the API runs without it). |
| `relay_bind` | `"0.0.0.0:7777"` | UDP address the relay binds (published directly, not through the reverse proxy). |
| `relay_hello_per_s` | `100000` | Relay HELLO answers: global bucket refill, per second, after the per-source limits. |
| `relay_hello_burst` | `100000` | Relay HELLO answers: global bucket size. |
| `relay_hello_per_src_per_s` | `20` | Relay HELLOs answered per second per source (IPv6 /64, IPv4 address); a fixed-size sketch. |
| `relay_hello_per_48_per_s` | `400` | Relay HELLOs answered per second per IPv6 /48 (IPv4 /24). |
| `relay_hello_per_32_per_s` | `4000` | Relay HELLOs answered per second per IPv6 /32 (IPv4 /16). |
| `relay_join_per_src_per_s` | `5` | Relay JOIN/REBIND (signature or MAC check) per second per proven source (IPv6 /64, IPv4 address). |
| `relay_join_per_48_per_s` | `50` | Relay JOIN/REBIND per second per IPv6 /48 (IPv4 /24). |
| `relay_join_per_32_per_s` | `200` | Relay JOIN/REBIND per second per IPv6 /32 (IPv4 /16): about 20 % of the global cap. |
| `relay_join_global_per_s` | `1000` | Relay JOIN/REBIND: global bucket refill, per second (guards the CPU). |
| `relay_join_global_burst` | `2000` | Relay JOIN/REBIND: global bucket size. |
| `relay_socket_buffer_bytes` | `4194304` | Socket receive and send buffer of the relay, bytes (capped by the kernel's rmem_max/wmem_max). |
| `relay_log_every_s` | `60` | The relay logs its counters this often, seconds. |
| `relay_egress_bytes_per_s` | `67108864` | Relay egress, all rooms together, bytes per second (also the bucket size). The default, 64 MiB/s, is about 537 Mbit/s (512 Mibit/s): lower it to the host's uplink. |
| `relay_queue_len` | `4096` | Datagrams queued between the relay's socket reader and its worker; more are shed. |

#### Resume and drain

| Key | Default | Meaning |
| --- | --- | --- |
| `resume_credential_ttl_s` | `600` | Relay resume credentials live this long after they were last refreshed, seconds (the relay refreshes a connected member's credential every half of it). |
| `resume_secret_path` | unset | File holding the 32-byte resume secret (created 0600 on first start). `None`: `resume.key` next to `store_path` ([`Config::resume_secret_file`]). If it cannot be used the server logs a warning and takes a random secret per process (rooms then do not survive a restart). |
| `resume_jobs_max` | `256` | Host RESUMEs waiting for their block lookup at once; more are refused. |
| `resume_lookup_timeout_ms` | `5000` | A host RESUME's block lookup gets this long, milliseconds; then it is refused. |

#### Signed requests and registration

| Key | Default | Meaning |
| --- | --- | --- |
| `auth_addr_per_s` | `50` | Signed requests: per-address bucket refill, requests per second (loose: CGNAT is shared). |
| `auth_addr_burst` | `200` | Signed requests: per-address bucket size. |
| `auth_key_per_s` | `10` | Signed requests: per-key bucket refill, requests per second. |
| `auth_key_burst` | `40` | Signed requests: per-key bucket size. |
| `auth_addr48_per_s` | `200` | Signed requests: per-/48 bucket refill for IPv6 (a coarser second level, so cycling through the 65536 /64s of one /48 does not multiply the per-address allowance). |
| `auth_addr48_burst` | `800` | Signed requests: per-/48 bucket size. |
| `auth_global_per_s` | `6000` | Signed requests: global bucket refill, verifications per second (guards the CPU). |
| `auth_global_burst` | `12000` | Signed requests: global bucket size. |
| `auth_fail_per_src_per_s` | `5` | Signed requests: unproven attempts allowed per second per source /64 (IPv4: /32). Every request that passes the header and size checks is charged when it starts and refunded only when it is accepted (signature, ban, per-key bucket and nonce all pass), so failures, banned keys, replays, aborted or stalled bodies and requests in flight count. A source past it is refused before the global bucket; nothing is charged to the key a request names. |
| `auth_fail_per_48_per_s` | `50` | Signed requests: unproven attempts per second per IPv6 /48 (IPv4: /24); enforced only while the global verify bucket is below half full. |
| `auth_fail_per_32_per_s` | `300` | Signed requests: unproven attempts per second per IPv6 /32 (IPv4: /16); enforced only while the global verify bucket is below half full. |
| `auth_fail_shared_per_s` | `200` | Signed requests: the per-source allowance instead of `auth_fail_per_src_per_s` for a loopback or private peer when no `trusted_client_header` is set (a reverse proxy or NAT in front: every client shares that address). |
| `auth_shared_include_cgnat` | `false` | Also treat CGNAT peers (100.64.0.0/10, e.g. Tailscale) as shared for `auth_fail_shared_per_s` (default: loopback and RFC 1918 only, plus IPv6 loopback and unique-local). |
| `auth_register_per_s` | `5` | Registration (`register`): global bucket refill, registrations per second. |
| `auth_register_burst` | `20` | Registration: global bucket size. |
| `auth_register_addr_per_s` | `1` | Registration: per-address (IPv6: per /48, one site) bucket refill, applied before the global registration bucket so one address cannot drain it. |
| `auth_register_addr_burst` | `5` | Registration: per-address bucket size. |
| `auth_register_per_24_per_s` | `2` | Registration: per IPv4 /24 (IPv6 /48) per second, after the proof of work and before the global bucket. |
| `auth_register_per_16_per_s` | `4` | Registration: per IPv4 /16 (IPv6 /32) per second, the same. |
| `pow_base_difficulty` | `16` | Registration proof of work: leading zero bits required at normal load (1 to 32). |
| `pow_max_difficulty` | `28` | Registration proof of work: the most bits ever required (`pow_base_difficulty` to 32). |
| `pow_rate_threshold_per_min` | `60` | Registrations plus refused attempts with a valid proof (pressure) per minute above which the difficulty rises (one bit per doubling). |
| `pow_challenge_ttl_s` | `300` | Lifetime of a registration challenge, seconds. |
| `auth_new_key_nonce_share_pct` | `25` | Share of the nonce memory (percent, 1 to 100) that keys never seen before (the `register` path) may hold together. |

#### Friends

| Key | Default | Meaning |
| --- | --- | --- |
| `max_friends` | `200` | Max friends per key. |
| `max_requests_sent` | `50` | Max pending friend requests sent per key. |
| `max_requests_received` | `50` | Max pending friend requests received per key. |
| `max_blocks` | `500` | Max blocked keys per key. |
| `friend_request_ttl_days` | `30` | Open friend requests older than this are dropped by the sweep, days. |
| `friend_req_key_per_min` | `10` | Friend requests: per-key bucket refill, requests per minute (checked first). |
| `friend_req_key_burst` | `10` | Friend requests: per-key bucket size. |
| `friend_req_addr_per_min` | `120` | Friend requests: per-address bucket refill, requests per minute (loose: CGNAT is shared). |
| `friend_req_addr_burst` | `60` | Friend requests: per-address bucket size. |
| `friend_cooldown_days` | `30` | A declined, removed or blocked request: the same sender cannot ask that target again for this many days. |
| `friend_requests_per_target_per_day` | `20` | Friend requests one key may receive per UTC day (so an inbox cannot be kept full). |
| `friend_write_per_min` | `30` | Other friend writes (accept, remove, block, unblock, clear): per-key bucket refill, per minute. |
| `friend_write_burst` | `10` | Friend writes: per-key bucket size. |
| `friend_read_per_min` | `60` | Friend reads (list, requests): per-key bucket refill, per minute. |
| `friend_read_burst` | `20` | Friend reads: per-key bucket size. |
| `new_key_wait_s` | `1800` | Wait before a new key may send friend requests or list publicly, seconds. |

#### Presence and events

| Key | Default | Meaning |
| --- | --- | --- |
| `presence_ttl_s` | `45` | Presence entry lifetime, seconds. |
| `presence_key_per_min` | `12` | Presence updates: per-key bucket refill, per minute (12 = one per 5 s). |
| `presence_key_burst` | `3` | Presence updates: per-key burst. |
| `presence_max_entries` | `100000` | Most keys in the presence table; a new key past it gets `503` until the sweep frees room. |
| `events_wait_max_s` | `25` | Longest `wait` of `GET /v1/events`, seconds (the request is clamped to 1..=this). |
| `events_waiters_max` | `12000` | Long-polls held at once, all keys together; more get `503`. Each one holds an HTTP connection, so it must stay below `http_max_connections`. |
| `events_queue_cap` | `64` | Queued events per key; the oldest is dropped past it. |
| `events_ttl_s` | `300` | Queued events older than this are dropped, seconds. |
| `events_max_keys` | `20000` | Most keys with queued events or waiting polls; events for other keys are dropped. |
| `events_total_max` | `200000` | Most events queued in all, over every key; past it the pushing target's oldest goes first. |
| `events_waiters_per_addr` | `8` | Long-polls one address (IPv6 by /64) may hold at once. |
| `events_reserved_aged_pct` | `20` | Share of `events_waiters_max`, percent, kept for keys older than `new_key_wait_s`. |
| `presence_announce_cooldown_s` | `30` | A key announces "came online" to its friends at most once per this many seconds. |
| `events_key_per_min` | `60` | `GET /v1/events`: per-key bucket refill, per minute. |
| `events_key_burst` | `20` | `GET /v1/events`: per-key burst. |

#### Party finder and rooms

| Key | Default | Meaning |
| --- | --- | --- |
| `listing_ttl_s` | `60` | Public listing lifetime, seconds. |
| `finder_create_per_min` | `6` | Listing publishes: per-key bucket refill, per minute. |
| `finder_create_burst` | `3` | Listing publishes: per-key bucket size. |
| `finder_write_per_min` | `60` | Other finder writes (heartbeat, delete, join, answer, rooms, invitations): per-key refill, per minute. |
| `finder_write_burst` | `20` | Finder writes: per-key bucket size. |
| `finder_read_per_min` | `30` | `GET /v1/listings`: per-key bucket refill, per minute. |
| `finder_read_burst` | `10` | `GET /v1/listings`: per-key bucket size. |
| `finder_addr_per_min` | `600` | Every finder route: per-address bucket refill, per minute (loose: CGNAT is shared; checked after the key's). |
| `finder_addr_burst` | `200` | Finder routes: per-address bucket size. |
| `listings_max` | `20000` | Most listings held in all; a new one past it gets `503`. |
| `finder_pending_per_listing` | `16` | Pending join requests one listing holds at once (must stay below `events_queue_cap`). |
| `finder_pending_friends_reserved` | `4` | Extra pending joins a listing takes from friends of the host once strangers filled `finder_pending_per_listing` (`finder_pending_per_listing` + this must stay below `events_queue_cap`). |
| `finder_pending_per_addr48` | `4` | Pending joins from one address (IPv6 by /48) a listing takes from strangers. |
| `relay_rooms_per_addr48` | `8` | Rooms per client address bucket of IPv6 /48 (the /64 cap is `relay_rooms_per_addr`). |
| `rooms_per_new_key` | `1` | Rooms a key younger than `new_key_wait_s` may hold (friends-only listings and invitations only). |
| `finder_reserved_aged_pct` | `20` | Share of `listings_max` and `rooms_max`, percent, kept for keys older than `new_key_wait_s`. |
| `finder_joins_per_key` | `4` | Pending join requests one key holds at once, over all listings. |
| `finder_pending_max` | `50000` | Pending join requests held in all. |
| `join_ttl_s` | `30` | A join request the host has not answered lapses after this many seconds. |
| `ticket_ttl_s` | `30` | A relay ticket not redeemed lapses after this many seconds. |
| `invite_ttl_s` | `30` | A room invitation not accepted lapses after this many seconds. |
| `rooms_max` | `5000` | Most rooms held in all; a new one past it gets `503`. |
| `room_ttl_s` | `120` | A room nobody touches (redeems a ticket or relays) for this long is dropped, seconds. |
| `relay_players_per_room` | `4` | Players per room. |
| `relay_rooms_per_key` | `2` | Rooms per key. |
| `relay_rooms_per_addr` | `4` | Rooms per client address. |

#### Tags

| Key | Default | Meaning |
| --- | --- | --- |
| `tag_min` | `1000` | Lowest tag number. |
| `tag_max` | `9999` | Highest tag number. |
| `max_owners_per_name` | `9000` | Max owners per display name. |
| `tag_quarantine_days` | `60` | Freed tag numbers stay quarantined, days. |
| `rename_interval_days` | `30` | Rename allowed once per this many days. |
| `name_new_owners_per_hour` | `60` | New owners one name skeleton may get per hour, counting accounts created with it and accounts renamed into it; more get a generic `429 rate_limited`. |
| `unused_account_ttl_days` | `14` | An account that never made a signed request after registering is deleted after this many days; its number is free at once (no quarantine). |
| `keys_max` | `2000000` | Registered keys at most (the in-memory key cache); past it registration answers `503 unavailable`. About 150 to 250 bytes of RAM per key: 300 to 500 MiB at the cap. |

#### Reports, moderation, audit

| Key | Default | Meaning |
| --- | --- | --- |
| `report_retention_days` | `30` | Report retention, days. |
| `report_per_min` | `6` | `POST /v1/reports`: per-key bucket refill, reports per minute. |
| `report_burst` | `3` | `POST /v1/reports`: per-key burst. |
| `report_daily_cap` | `20` | Report calls a key aged 3 days or more may make per UTC day (stored or not). |
| `report_daily_cap_young` | `5` | Report calls a key younger than 3 days may make per UTC day (stored or not). |
| `report_mutes_per_reporter_per_day` | `3` | Automatic mutes one established reporter key (age 3 days or more) may feed per 24 hours. |
| `reports_max_rows` | `50000` | Reports kept at most (a table bound; the oldest go first). |
| `report_window_hours` | `72` | Auto-action window, hours: only reports this recent count. |
| `report_mute_threshold` | `6` | Weighted reports inside the window (reporter key age: 0 below the new-key wait, 1 to 3 days, 2 from 3 days) that mark a key "needs review"; only weight-2 reports count toward the automatic mute that hides the key from public listings (6 = three established keys). |
| `report_mute_hours` | `24` | How long an automatic mute lasts, hours. |
| `report_auto_mute_max_per_day` | `20` | Automatic mutes per 24 hours, all keys together. |
| `admin_actions_max` | `5000` | Audit rows kept at most (`admin_actions`; the oldest go first). |
| `admin_actions_retention_days` | `180` | Audit rows older than this many days are swept. |

## 5. Reverse proxy and the trusted client header

Examples: `deploy/nginx.conf`, `deploy/Caddyfile`. The server speaks plain HTTP/1.1 on loopback.

- **Set `trusted_client_header` and `trusted_proxy_source`** (`deploy/config.toml` ships `"X-Real-IP"` and `"127.0.0.1"` active,
  matching `deploy/nginx.conf` and `deploy/Caddyfile`) and make the proxy **overwrite** that header with the peer address it saw
  (never append, never pass through a client's). The server believes the header only when the connection comes from
  `trusted_proxy_source`.
- **Without the header the server refuses to start** (`trusted_client_header is not set: ...`), whatever `http_bind` is, unless
  you set `allow_shared_client_address = true` (only for clients that reach the server directly, no proxy and no NAT). Behind a
  proxy with the header off, every client has the proxy's address and every per-address cap binds **the whole service** (measured
  in the abuse scenario `header_off_behind_a_proxy_every_cap_binds_the_whole_service`, defaults):
  - 8 waiting long-polls in all (`events_waiters_per_addr`): the 9th online player gets `503` on `GET /v1/events`;
  - 4 relay rooms in all (`relay_rooms_per_addr`), 4 stranger joins per listing (`finder_pending_per_addr48`);
  - 50 signed requests per second for everyone (`auth_addr_per_s`, burst 200);
  - 2 registrations at once and 1 per second for everyone (the per-address bucket and the /24 tier);
  - one friend-request and finder address bucket for everyone (`friend_req_addr_per_min` 120, `finder_addr_per_min` 600).
  The server logs a `WARNING: allow_shared_client_address is set ...` line at start when it runs so.
- **A proxy that does not set the header**: requests from `trusted_proxy_source` without it are counted. The first one logs
  `WARNING: a request from trusted_proxy_source came without X-Real-IP ...` once, and `proxy_no_header` in the status line
  (section 9) counts them. Any non-zero value means the proxy configuration is wrong (all its clients share one address).
- **Local spoofing:** with `trusted_proxy_source = "127.0.0.1"` every process on the host that can connect to the API port can set
  the header and pick any client address (to dodge or to burn someone else's per-address caps). Keep the host single-purpose (no
  untrusted local users or services). Next hardening: a dedicated loopback address for the proxy (for example `127.0.0.2`, with
  the proxy binding its upstream connections to it) or a Unix socket between proxy and server.
- **Read timeout above 35 s** for `/v1/events` (a poll holds up to 25 s; the server answers it by 35 s). The examples use
  60 s. Keep proxy buffering off for the API (small answers, events must arrive at once).
- **Do not let the proxy retry** a request on another attempt: signed requests carry a nonce, a retry of a delivered one is a
  replay (`401`).
- Body limit: `body_limit_bytes` is 64 KiB; the proxy may match it (`413` otherwise, nothing charged).
- Behind a CDN or a second proxy, use the realip module first so `$remote_addr` is the true client before it becomes the
  header. The CDN is not in scope for launch.
- Expose only `/v1/` and (optionally, restricted) `/healthz`.
- Clients must not retry `401 unauthorized` in a loop: their address runs out of attempts and gets `429`.

### What address does the server see? (per runtime)

The per-address limits, the room caps and `trusted_proxy_source` all depend on the peer address the process sees. It differs by
how it is started (observed on this project's host, rootless podman 5.4 with pasta; the others from the runtimes' documentation, not
re-measured here):

| How it runs | Peer address of the proxy (same host) | Set |
| --- | --- | --- |
| systemd on the host (3b) | `127.0.0.1` | `trusted_client_header = "X-Real-IP"`, `trusted_proxy_source = "127.0.0.1"` |
| container, `--network host` | `127.0.0.1` | same, and `http_bind = "127.0.0.1:8080"` |
| rootless podman with pasta (default of podman 5), `-p 127.0.0.1:8080:8080` | the **host's own address** (measured: the host's LAN address, `192.0.2.34` in this example, for a connection to `127.0.0.1`); `169.254.1.2` (pasta's host-loopback mapping) for connections the host makes to its own public address | `trusted_proxy_source` = that address, which is not stable if the host's address changes: prefer `--network host` |
| rootless podman with slirp4netns | the slirp gateway (typically `10.0.2.2`) or `127.0.0.1` with the rootlessport handler | check with the probe below |
| rootful podman or docker, published port | the bridge gateway (for example `10.88.0.1` or `172.17.0.1`) | `trusted_proxy_source` = the gateway |

Probe (what does this runtime show?): run a throwaway listener in the same network mode and print the peer, from the proxy's host:
`podman run --rm -p 127.0.0.1:18081:8081 python:3.12-slim python3 -c "import socket;s=socket.socket();s.setsockopt(1,2,1);
s.bind(('0.0.0.0',8081));s.listen();c,a=s.accept();print(a[0])"` and then `curl 127.0.0.1:18081`. `deploy/image-test.sh` prints the same
observation at its end (informational, not an assertion). A client address that has been masked is harmless for safety (nothing
is stored) but every client then shares one address: the per-address caps starve everyone (the list above).

`deploy/config.container.toml` ships **without** a client-address choice on purpose: as shipped the server refuses to start in the
container until you set `trusted_client_header` + `trusted_proxy_source` (the address of the table above) or, for direct access
only, `allow_shared_client_address = true` (`deploy/image-test.sh` does the latter for its local test and checks that the shipped
file alone refuses to start).

**UDP relay.** The relay needs the players' real source addresses for its per-source sketches, the room caps per address and the
cookie handshake. The cookie binds to whatever address the server sees, so the handshake stays correct even when the address is
masked, but **fairness is lost**: if a port forwarder (slirp4netns, a userland proxy, rootless port publishing in some modes) shows
every player as the same address, one noisy player can use up the shared per-source budget of all, and the per-address room caps
bind everyone together. Remote clients through pasta keep their source address in its default mode, but that is **unverified here**
(the test host cannot connect from another machine). Recommendation: run the relay with **`--network host`** or from the **systemd
install**; the API may stay in a container behind the proxy.

## 6. Firewall and kernel settings

`deploy/nftables.conf` (checked with `nft -c`), `deploy/sysctl-skypc.conf`.

- **Read the top of the file first.** Its chains are `policy accept`: it adds protection for the relay port only and does not make
  the host a closed firewall. To tighten the host (default drop), first accept established traffic, loopback, your SSH port, the
  proxy's 443/80 and the relay port, and test with a timed rollback (`nft -f rules && sleep 60 && nft flush ruleset`) so a
  mistake cannot lock you out. Loading the file twice replaces its two tables (no stacked rules).
- **The shipped file does not load until you set the relay addresses**: `define relay_v4`/`relay_v6` are commented out on purpose,
  so `nft -c -f` and `nft -f` fail with `unknown identifier 'relay_v4'` (a placeholder address would load and silently match
  nothing). Uncomment and set both. For a syntax check without editing (CI, `image-test`), substitute documentation addresses:
  `sed -e 's/^# define relay_v4 = .*/define relay_v4 = 203.0.113.10/' -e 's/^# define relay_v6 = .*/define relay_v6 = 2001:db8::10/'
  deploy/nftables.conf | nft -c -f -` (`tests/deploy.rs` checks the shipped file stays unloadable).
- **Containers with DNAT: `notrack` breaks a relay port published by rootful podman or docker** (`-p 7777:7777/udp`): the DNAT to
  the container needs conntrack, so untracked relay packets never arrive. With a published relay port run the relay with
  `--network host` or from the systemd install, or delete the four `notrack` lines (keep the fragment drops).
- **UDP relay port (7777)**: `notrack` in a chain at priority -450 (earlier than the conntrack defragmenter at -400), so a flood does not
  create a conntrack entry per packet. **Fragments:** IPv4 fragments are reassembled before the normal input hook and a non-first
  fragment has no UDP header, so a port match there is inert. The file therefore drops fragmented UDP by **destination address**
  (`define relay_v4`/`relay_v6`, set them to the relay's address) in that early chain; the relay's datagrams are at most 1200 bytes, so a
  legitimate fragment cannot exist. This drops all fragmented UDP to that address: do not share it with a service that needs them.
  A loose per-source meter (2000 packets/s, IPv6 per /64) catches one source wildly above any player. The server's own per-source
  sketches (section 18, Relay) are the exact limits.
- **API port (8080)**: only on loopback; the input rule drops it on other interfaces as a second line (ports published by a container
  runtime are DNATed and take the forward path, not this rule). A commented new-connection limit for the proxy's port is included.
- **Spoofed-source floods** are not stopped by `notrack` or the cookies: they still reach the worker and compete with real
  handshakes in the slow lane. If HELLO/JOIN answers stall under such a flood, filter upstream (the provider's UDP rate limits).
- **sysctl**: `net.core.rmem_max` and `net.core.wmem_max` at least 4194304 (the relay asks for `relay_socket_buffer_bytes`, 4 MiB;
  the kernel silently caps it; in a container these are the host's settings), `net.core.somaxconn` at least 4096 (the listen
  backlog `http_listen_backlog`; older kernels default to 128; `ss -ltn` shows the effective backlog as Send-Q).
- `LimitNOFILE=65536` (unit) or `--ulimit nofile=65536:65536` (container).

## 7. Secrets and file permissions

The server has exactly one long-lived secret on disk: the **resume secret**, `resume.key` next to the store (or `resume_secret_path`).
It is 32 random bytes, created on first start with mode 0600 (temporary file, sync, rename, sync of the directory). It must be a
regular file (no symbolic link), readable only by its owner, exactly 32 bytes. An empty file (a crash while creating it) is replaced
(logged). If it cannot be used (or the store is `:memory:`) the server logs a warning and starts with a random per-process secret:
rooms then do not survive a restart. It is never logged.

- Store, `-wal`, `-shm`, `resume.key`: owned by the service user, directory 0700.
- `config.toml` holds no secret (every key is a limit or a name); keep it root-owned and group-readable by the service user.
- The registration challenge secret and the relay cookie secrets are made at each start and exist in memory only.
- Nothing in the repository or the image holds a secret. The admin tool refuses a store file owned by another user: run it as the
  service user (`sudo -u skypc skypc-server --config /etc/skypc/config.toml admin ...`), so no root-owned `-wal` file appears.
- Back up `resume.key` with the store if rooms should survive a restore. **Rotating it** (revoking every room credential): stop the
  server, delete the file, start it (section 16).

## 8. First start

1. Edit the config (`audience` first). A bad config shows at start as `skypc-server: config: <reason>` with exit code 1.
2. Start the service. The log shows `API on http://127.0.0.1:8080, relay on udp 0.0.0.0:7777`.
3. **Warm-up:** for one clock skew (about 60 s) after every start the server answers every signed request `401` with error `clock`,
   `X-Server-Time` and `Retry-After` (deliberate: the previous process's nonce memory is gone). Clients wait and retry.
4. `curl -fsS http://127.0.0.1:8080/healthz` answers `ok`; `GET /v1/register/challenge` answers a JSON challenge.
5. Create the schema by starting once; the file appears at `store_path` (the admin tool never creates it).

## 9. Health, metrics, logs and privacy

- **Health route:** `GET /healthz` answers `200 ok` without authentication, without a store access, without any per-address charge. It
  says the HTTP side accepts and answers, nothing more. Use it for the proxy upstream check and the supervisor
  (`curl -fsS http://127.0.0.1:8080/healthz`). The image has no `HEALTHCHECK` (nothing to run one with).
- **Status line:** every 60 s the sweep logs one line (target `skypc::status`): `keys N of keys_max (never used, expired)` (the
  key cache's gauge and bound), `sweep_failures` (store sweeps failed in a row: CLI bans wait for a good one), `proxy_no_header`
  (section 5; must stay 0), `presence`, `deferred_dropped` (held-back "came online" notices dropped because the table was full),
  `events_queued`, `waiters`, `dropped_notices`, `listings`, `rooms`. Counters only.
- **Metrics:** there is no metrics endpoint. Every `relay_log_every_s` (60 s) the relay logs one counter line (target
  `skypc::relay`): hello, refused, bad_mac, conn_limited, over_budget, forwarded, egress_limited, conns, rooms, shed_fast,
  shed_slow, shed_demoted and more. Watch `shed_*` (queues full), `egress_limited` (uplink cap hit), `refused`. Other warnings
  are single lines with counters only (for example when the automatic-mute ceiling is reached; `Hub::dropped_notices()` counts
  `FriendOnline` fan-outs dropped because the store writer queue was full).
- **Logs:** stderr, one line per event (`LEVEL target: message`), INFO and above; journald (`journalctl -u skypc-server`) or the
  container log. **No client address, port, key, key id or tag is ever logged**: only the server's own bound addresses and counters.
  Keep it that way when adding log lines.
- **Privacy:** no IP address is stored on disk or logged. Presence, events, listings and rooms are in memory. The public key is a
  stable pseudonymous id. The proxy's access log is the only place addresses can exist: turn it off for `/v1/` or rotate it quickly
  (that is your policy, not the server's). What `DELETE /v1/me` keeps is in section 18 (Privacy note).
- `main` supervises the sweep, the HTTP server and the relay worker: if any ends or panics the process logs which one and exits
  non-zero, so the restart policy brings it back.

## 10. Backups

The store is the only thing that cannot be rebuilt: **losing it loses every tag**. Everything else is in memory.

```sh
sudo -u skypc skypc-server --config /etc/skypc/config.toml admin backup /var/backups/skypc/skypc-$(date +%F).db
```

`admin backup <path>` writes a consistent copy with SQLite's `VACUUM INTO`, while the server runs (one snapshot; writers are not
blocked beyond SQLite's short locks). The target must not exist (it is created exclusively with mode 0600; an existing path is
refused and left alone); the copy has no `-wal` file and opens as a normal store of the same schema version. In the container:
`podman exec skypc-server /skypc-server --config /etc/skypc/config.toml admin backup /data/backups/x.db` (then `podman cp`; the tool creates the missing `/data/backups` with mode 0700, since the image has no shell to `mkdir` with; `deploy/image-test.sh` runs exactly this). SQLite's temporary data stays in memory (`temp_store=MEMORY`), so the read-only root needs no scratch space; the peak is of the order of the store's size (tens of MiB).
`sqlite3 <file> ".backup <copy>"` also works; **never plain `cp`** of a live store (it misses the WAL).

- Run it from cron or a systemd timer (daily is enough: an account lost since the last backup just re-registers with a new tag).
  Keep a few copies off the box; encrypt the off-site copy (it holds public keys, names and the report history).
- Restore: stop the server, replace `skypc.db` (and delete any stale `-wal`/`-shm`), restore `resume.key` if rooms should survive,
  start. The server mirrors banned and registered keys in memory at start, so **a file edited or replaced under a running server is
  not noticed until a restart**.
- Test a restore once before launch: `skypc-server --config ... admin show <tag>` on the restored file.

## 11. Upgrade and rollback

- **Schema version** is in `PRAGMA user_version` (now 6: the `accounts.used` column; a version 5 file marks every existing
  account used, so none of them expires as never used). A build refuses a file with a newer version (no silent downgrade). Older
  files (3, 4, 5) are upgraded on open in one `BEGIN IMMEDIATE` transaction (columns added only if missing, then the version written),
  so an interrupted upgrade is simply redone. Version 4 development files also get their report weights recomputed and their old
  mutes and automatic bans removed (see Moderation in section 18).
- **Upgrade:** take a backup (section 10), replace the binary or pull the new image, restart (drain, section 12). The first start
  after it has the 60 s warm-up. A newer build that upgrades the file under a still-running older server makes the old one stop at its
  next sweep (non-zero exit; the supervisor restarts it into the schema check), so do not run two versions on one file.
- **Rollback:** a rollback across a schema upgrade needs the pre-upgrade backup (the older binary refuses the newer file). Stop, restore
  the backup (and delete `-wal`/`-shm`), start the old binary. Accounts created after the backup are lost.
- Compatible changes only touch the config (new keys have defaults). Check `./dev server deny` and `audit` on the new `Cargo.lock`
  before release.
- **Client compatibility:** raise `min_build` when a release changes the wire format: older clients then get `426 upgrade_required`
  with a readable message on every finder route.
- Clients of the finder append to `PRESETS` and `TAGS` only (clients index them): never reorder or reuse an index.

## 12. Restart and drain

- **Stopping:** `systemctl stop skypc-server` or `podman stop -t 30` sends SIGTERM (SIGINT does the same). A second signal exits at
  once with code 1 and skips the rest of the drain. Give the supervisor a stop timeout above `drain_s` + 5 s (`TimeoutStopSec=30`,
  `--stop-timeout 30`).
- The drain is described in section 18 (Restart and drain): the API stops accepting, in-flight requests finish (at most `drain_s`),
  long-polls answer `[]`, the relay refuses new JOIN/RESUME, gives every member a fresh resume credential and a sealed DRAIN, relays
  for exactly `drain_s`, sends GONE(restart), then the sweep stops and the store is flushed (WAL checkpoint). Exit 0. With no relay
  members the stop is immediate (measured: 0 s).
- **What survives a restart:** the store (accounts, friends, blocks, bans, reports); relay rooms (through the resume credentials and
  `resume.key`, within `resume_credential_ttl_s` = 600 s). **What does not:** presence, event queues, listings, join requests, tickets
  (clients republish within 15 s and keep polling), nonce memory (hence the 60 s warm-up), registration challenges, relay cookies.
- Restart at a quiet time: every client reconnects at once afterwards; the listen backlog (4096) absorbs the burst.

## 13. Moderation CLI

Local only; the same config, run as the service user. `skypc-server [--config <file>] admin <command>`:

| Command | Effect |
| --- | --- |
| `ban <tag\|keyid\|key> [--days N] [--reason code]` | ban (permanent without `--days`; never shortens an existing ban; reason 1 harassment, 2 cheating, 3 inappropriate_name, 4 spam, 5 other, number or name) |
| `unban <target>` | lift the ban and any mute; earlier reports no longer count |
| `list-reports [--tag <tag> \| --pending]` | the newest 200 reports (first line `needs_review_count: N`); `--pending` lists keys marked "needs review" |
| `dismiss <target>` | the reports were wrong: earlier reports stop counting, mute and review mark go, audited |
| `unmute <target>` | lift the mute only (reports keep counting, review mark stays) |
| `show <target>` | account, ban, mute, reports, review state and the last 20 audit entries of one key |
| `purge-expired` | remove what has expired now (reports, ended bans and mutes, old audit rows) |
| `backup <path>` | consistent copy of the store (section 10) |

A target is a tag (`Name#1234`), a 16-digit key id or a 64-digit public key (lowercase hex). Exit codes: 0 done, 1 cannot start (no
store file, store owned by another user, bad config, in-memory store), 2 command error. A ban reaches the running server within about
30 s (its sweep checks `PRAGMA data_version`), then the key is refused at authentication, its rooms close and it is kicked from relay
rooms. The server's sweep reaches the store through its own priority lane (the writer empties it before every request job), so
a full request queue neither refuses nor delays it (`tests/moderation.rs` `cli_ban_lands_while_the_request_queue_is_full`); a
failing sweep shows as `sweep_failures` in the status line. `purge-expired` never deletes never-used accounts (only the server
does, so its key cache stays right). A busy error: run the command again (SQLite WAL, the CLI waits up to 5 s). Moderation policy, automatic mutes, appeals and the
audit table: section 18.


## 14. Capacity

Measured 2026-12-13 on one shared vCPU; table, memory and per-packet costs in section 18 (Capacity). Short form:

- 500 rooms of 4 (40k packets/s in, 60k out): 45 % of one thread, p99 2.7 ms, 100 % delivered. The thread tops out near 1200 rooms of
  that traffic profile (about ten times what co-op needs). 5000 presence sessions: about 7.5 % CPU. RSS 21 MiB at 500 rooms.
- Memory: at most about 32 KiB per online client with a held long-poll; 12000 waiters need at most about 380 MiB.
- Forged requests cost about 50 us each (about 30 % of a core at the 6000/s global cap). Ed25519 verify: about 35 000/s per core.
- **Set `relay_egress_bytes_per_s` to your uplink** (default 64 MiB/s = 537 Mbit/s; for 100 Mbit/s about 11 MiB/s =
  `11534336`). Watch `egress_limited` in the counter line.
- Defaults assume the targets: 5000 concurrent players, 500 rooms. Beyond that, raise `rooms_max`, `listings_max`, `events_waiters_max`
  together with RAM and `LimitNOFILE`, and re-run `./dev server load` on the target machine.

## 15. Known limits and next hardening

Known limits (accepted and measured, not bugs):

- **No address bans.** Bans are by key only; a determined player re-registers. The brakes are the 30-minute new-key gate, the
  per-address registration quota and the proof of work (a design decision: it would need an address on disk or a live control channel).
- **Spoofed-source UDP floods** reach the relay worker (filter upstream). **A distributed forged flood** needs about 1200 addresses
  (about 120 /24s and 20 /16s with the coarse tiers) to exhaust the global verify bucket; honest users then keep over 90 % (measured
  8/8 at 2000 sources, 4/8 at 12000 sources at 1/s).
- **The relay has no long-term key**: a client cannot authenticate the relay itself; a man in the middle of the handshake could stand in
  for it, but it cannot read or alter game data (end-to-end AEAD between players).
- **Residual with registered keys:** an attacker with about 600 registered keys from 120 addresses can drain the global bucket with
  valid requests (cost: proof of work each and at least 2 minutes of the registration bucket).
- **Registration from many networks.** The registration tiers cap one IPv4 /24 (IPv6 /48) at 2 and one /16 (IPv6 /32) at 4
  registrations a second, and refused attempts with a valid proof raise the proof of work (up to 28 bits, about 2^28 SHA-256 per
  registration, see 18.5). An attacker with addresses in five or more /16s still takes most of the global 5/s (measured: ten /16s
  at 1/s each leave an honest registrant 1 of 10 tries), and every success is an account. Bounds: an account never used expires
  after 14 days (`unused_account_ttl_days`); one name skeleton gets at most 60 new owners an hour, registrations and renames into it together (`name_new_owners_per_hour`, so
  its 9000 numbers need 150 hours, not 30 minutes); the key cache stops at `keys_max` (2 million, then `503`). An attacker who
  uses each account once keeps it: a squatted popular name stays possible over days (watch `keys` in the status line).
- **Shared addresses** (CGNAT, campus, family router) share per-address caps; raise `events_waiters_per_addr`, `relay_rooms_per_addr`,
  `relay_rooms_per_addr48`, `finder_pending_per_addr48` if players report `409 limit`/`409 busy`.
- **Single node**: no failover; in-memory state is lost at each restart. **JP names** are ASCII only for now (the port targets the EU ROM).
- **Timing**: an unknown key id and a known one differ in time (28 us verify); key ids are 64 bits of SHA-256, so this only confirms ids
  an attacker already has.
- **`JoinAccepted` and `Invite` are best effort** (event queue); a joiner that misses one asks again.

Next hardening (not done; the first is the reviewed design in `online-abuse-results.md` section 3a):

1. A reserve of the global verify bucket for (key id, source prefix) pairs seen recently, with a per-pair cap and demotion on any failure.
2. A metrics endpoint (counters of the relay line and request classes) on a separate loopback port.
3. A relay long-term public key that clients pin, to authenticate the relay itself.
3a. A dedicated loopback address (or a Unix socket) between proxy and server, so local processes cannot set the trusted header.
4. Scheduled backups with retention and an automatic restore check; log shipping without addresses.
5. A second node or warm standby (the room credentials already allow a restart without room state on disk).

## 16. Incident playbooks

**Flood (HTTP).** Symptoms: many `429`, rising latency. The per-source gate and the global bucket protect the CPU; a forged flood stores
nothing. Check CPU and the proxy's own rate limits first. If one network dominates, drop it in the proxy or nftables (the server has no
address ban). To tighten: lower `auth_fail_per_src_per_s` (5), `auth_global_per_s` (6000), `auth_register_per_s` (5); the proof-of-work
difficulty rises by itself above `pow_rate_threshold_per_min` (60) up to `pow_max_difficulty` (24). Raise `auth_global_per_s` only if
the CPU allows. Never loosen the generic `404` and `401` answers.

**Flood (UDP relay).** Symptoms: `shed_slow`/`shed_fast` rising, HELLO/JOIN answers slow, `egress_limited`. `notrack` and the fragment drop
(by relay address) should already be in place. Real clients are unaffected unless the slow lane is full (spoofed sources): filter upstream (provider
rate limit on the UDP port), tighten the nftables meter, or lower `relay_hello_per_s`. If egress is the limit, check
`relay_egress_bytes_per_s` against the uplink. As a last resort set `relay_enabled = false` and restart (the API and the finder keep
working; rooms end).

**Key compromise / secret rotation.** There is no admin secret. (a) A player's key is compromised: they `DELETE /v1/me` with the old key
(if still held) and register again, or you `ban` the key. (b) **The resume secret is suspected**: stop the server, delete `resume.key`
(or the file named by `resume_secret_path`), start; every room credential is void and all rooms end (players reconnect through the
finder). (c) Server host compromised: treat the store as exposed (public keys, names, friends, reports; no addresses); restore from a
backup on a clean host, rotate `resume.key`. The registration and cookie secrets rotate at every restart.

**Ban wave (many reports on one key or a coordinated report attack).** `admin list-reports --pending` (the first line is
`needs_review_count`), `admin show <target>`: reports from reporters younger than 3 days never mute; one reporter feeds at most 3 mutes
a day; at most 20 automatic mutes a day server-wide (a warning with a counter is logged past that). Dismiss wrong reports with `admin
dismiss <tag>` (clears mute and review mark, audited). Ban with `ban <tag> --days N --reason code` or permanently; a ban takes effect
within about 30 s. Appeals: the muted player's client shows `muted_until_ms`; the operator can `unmute` or `dismiss` by tag.
`admin_actions` keeps the audit (180 days, at most 5000 rows).

**Disk full.** SQLite writes fail, requests that write answer errors, the server stays up. Free space (rotate backups and logs), then
`admin purge-expired`; no restart is needed. Check the store directory and the journal. The store grows with accounts and the
30-day reports (at most `reports_max_rows` 50 000 rows, `admin_actions_max` 5000).

**Clock step.** A forward step is harmless (clients correct from `X-Server-Time`). A backward step after running more than 60 s ahead
makes every signed request answer `401 clock` for up to (step size - 60 s). Fix the clock, then **restart the server**; after the 60 s
warm-up all clients work. Run chrony in slewing mode and never step the clock while the server runs (`makestep` only at boot, before
the server). The per-second rate windows restart on a backward step of more than 30 s; token buckets simply refill later.

**The server will not start.** Read the first stderr line: `config: ...` (bad value or unknown key), `start: ...` (cannot bind: the
port is taken or below 1024 without a capability; the store is newer than this build; the tag limits differ from the ones the store was
made with; `name_denylist` is missing). The supervisor stops retrying after 10 starts in 300 s (`systemctl reset-failed skypc-server` after the fix).

## 17. Pre-launch checklist

- [ ] `audience` is the public host name the clients sign for; `store_path` and `resume.key` on a persistent, backed-up volume.
- [ ] `relay_enabled` decided; `relay_egress_bytes_per_s` set to the real uplink; relay port open on UDP, API port not reachable from outside.
- [ ] TLS at the proxy (valid certificate), HTTP redirects to HTTPS, `proxy_read_timeout` above 35 s, no retry, no buffering,
  `trusted_client_header` + `trusted_proxy_source` set and the proxy overwrites the header (verify with two clients that they get
  different per-address buckets: `GET /healthz` is not enough); after an hour of traffic the status line shows `proxy_no_header 0`.
  `allow_shared_client_address` is NOT set (unless clients connect directly).
- [ ] `nftables.conf` loaded with the relay addresses set (the shipped file refuses to load until then; `grep -c '^define relay_v' /etc/nftables.d/skypc.conf` is 2) and, for a relay published with DNAT, the `notrack` lines removed (`nft list table inet skypc_raw`): `notrack` on the relay port, fragmented UDP dropped; the host's own default-drop policy tested with a rollback timer; sysctl values applied (`sysctl net.core.rmem_max net.core.somaxconn`).
- [ ] `ulimit -n` / `LimitNOFILE` at least 65536; the start log has no `WARNING: open-file limit`.
- [ ] systemd install: `systemd-analyze verify /etc/systemd/system/skypc-server.service` is clean (in a checkout without the binary
  it only reports the missing `/usr/local/bin/skypc-server`), and one real `systemctl start` + `systemctl stop` of the unit on the
  target host: the log shows `draining` and the unit stops with exit 0 well before `TimeoutStopSec` (this proves the sandbox lets
  the signal driver work: `RestrictAddressFamilies` must include `AF_UNIX`).
- [ ] NTP in slewing mode on the host; the server was started after the clock was right.
- [ ] Threshold tuning reviewed: `new_key_wait_s` (1800), `report_mute_threshold` (6), `report_auto_mute_max_per_day` (20), `report_daily_cap`
  (20), `min_build`, `known_roms` (add a dump's hash if players report one), `name_denylist` file filled and loaded.
- [ ] `admin_label` set (a label, not a person); `admin show` and `admin ban` tried on a test account; a ban reaches the server in about 30 s.
- [ ] Backup job running; one restore tested on another host; `resume.key` included.
- [ ] `./dev server test`, `clippy`, `deny`, `audit` green on the release commit; `./dev server image-test` green if you ship the image.
- [ ] A test from the game client against the public name: register (waiting the 60 s warm-up), add a friend, publish a listing, join,
  play through the relay, SIGTERM the server during a session and watch the clients resume.
- [ ] Monitoring: an external probe of `https://<host>/healthz` through the proxy (alert after 2 misses); an alert on the failed unit (`systemctl is-failed skypc-server`, or OnFailure=, or a container restart-count alert); the 60 s relay counter line watched for `shed_*`, `egress_limited` and `refused` spikes (no metrics endpoint exists); disk space of the store directory and the backup target.
- [ ] Logs checked: no addresses (also in the proxy log policy), the counter line appears every 60 s.
- [ ] The privacy note (section 18) is what your player-facing text says.

---

## 18. Behaviour reference

What each part does and why its numbers are what they are. Written alongside the code; keep it in step with `src/`.

### 18.1 Clock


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

### 18.2 Store


- The store is one SQLite file (`store_path`; WAL mode). **Back it up regularly** (section 10): losing it loses every
  tag. Copy it with `skypc-server admin backup <path>` or `sqlite3 <file> ".backup <copy>"` (consistent while the server runs), not `cp`.
- All access goes through one writer thread; registered and banned keys are mirrored in memory at start and after each
  change. Edits made to the file while the server runs (for example with the `sqlite3` tool) are not seen by that
  cache until a restart: ban and unban through the server's own functions.
- No IP addresses are stored. Bans are by key only.
- The schema version (now 6) is in `PRAGMA user_version`; a build refuses a file with a newer version (no silent
  downgrade). A version 3, 4 or 5 file is upgraded on open (columns added only if missing, then the version written), so an
  interrupted upgrade is simply redone.
- The `admin` CLI (below) may open the same file while the server runs (WAL; its writes wait up to 5 s for the writer lock).
- The store must be opened with the same tag limits as the config; the server refuses to start otherwise.

### 18.3 Privacy note: what `DELETE /v1/me` keeps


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

### 18.4 Moderation: reports, bans, the admin CLI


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

### 18.5 Registration


- The proof-of-work challenge is signed with a secret made at each start and kept in memory only; challenges from
  before a restart are refused (clients fetch a new one, a few seconds of work at most).
- Difficulty: `pow_base_difficulty` bits (default 16) while successful registrations plus refused attempts that carried a
  valid proof (pressure: the /24, /16 or global bucket said no) stay at or below `pow_rate_threshold_per_min` (60), one more bit
  per doubling above it, at most `pow_max_difficulty` (28). Cost on one core of this box (release build, `tests/register.rs`
  `pow_cost`): about 13 million hashes a second (Ryzen 9 7900, SHA extensions), so 2^16 takes 5 ms, 2^24 1.3 s and
  2^28 about 20 s on average; a phone or an old CPU without SHA extensions is 5 to 10 times slower (up to a few minutes at 28
  bits, only while registrations run far above the threshold). An attacker pays the same per account: at 28 bits the global
  5/s needs about 100 such cores.
- Network tiers after the proof of work and before the global bucket: `auth_register_per_24_per_s` 2 per IPv4 /24 (IPv6 /48)
  and `auth_register_per_16_per_s` 4 per IPv4 /16 (IPv6 /32), so ten addresses in one network cannot take the global 5/s.
- One name skeleton gets at most `name_new_owners_per_hour` (60) new owners an hour (generic `429 rate_limited`), so nobody
  fills a popular name's 9000 numbers in minutes. A rename into the name counts as a new owner like a registration (one
  shared count: accounts created with it plus accounts renamed into it in the last hour), so registering under random names
  and renaming each into "Ash" does not get round the cap. A rename inside the same skeleton (case) is not counted. The
  admin CLI has no rename.
- "Appear offline" and a delete purge the notices they caused lazily: the purge is remembered (O(1), no queue walked under
  the hub lock) and the queued `FriendOnline` notices are dropped when they would be delivered. They count toward the queue
  caps until then (at most the 5-minute event lifetime).
- An account that never makes a signed request is deleted after `unused_account_ttl_days` (14) by the server's sweep (not by
  `admin purge-expired`); its number is free at once (it was never shown to anyone, so no quarantine). The first signed
  request marks it used (`accounts.used`).
- `keys_max` (2 000 000) bounds the in-memory key cache; past it registration answers `503 unavailable` (the status line's
  `keys N of keys_max` is the gauge).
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

### 18.6 Signed requests (all `/v1` routes but `register`)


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

### 18.7 Friends and blocks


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
- Schema version 2 added the tables `request_cooldowns` and `request_daily` (now version 6); an older file is upgraded on open. The
  periodic sweep also removes expired cooldowns and old daily counters.
- Open requests older than 30 days are dead at once and deleted by the periodic `sweep_async`; make sure the sweep job runs.
- Friendships, requests and blocks are the only friend data on disk; presence stays in memory (see below).

### 18.8 Presence and events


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
- **The periodic sweep** (`skypc_server::sweep::spawn`, every 30 s) runs in the server process and is supervised (if it ends the
  process exits non-zero); it sweeps presence, event queues, the finder and `Store::sweep_async`. Tests do not start it.
- Put the reverse proxy's read timeout above 30 s for `/v1/events` (a poll holds 25 s).


### 18.9 Serving (`main`, `src/run.rs`, `src/http.rs`)


- `skypc-server --config <file.toml>` (no argument: all defaults, store `skypc.db` in the working directory). It opens the store at `store_path`, starts the periodic
  sweep, serves the API on `http_bind` (plain HTTP/1.1; TLS ends at the reverse proxy) and, with `relay_enabled = true`,
  the relay on `relay_bind` (UDP). It prints only its own bound addresses.
- Every connection carries its peer address (`into_make_service_with_connect_info::<SocketAddr>()`).
- Slow requests: headers within `http_header_timeout_s` (10), an answer within `http_request_timeout_s` (15, `408`);
  `GET /v1/events` gets `events_wait_max_s + 10` (35) instead. Keep the reverse proxy's read timeout above 35 s.
- At most `http_max_connections` (16384) connections; more are closed at accept. Keep it below the file-descriptor
  limit (`LimitNOFILE` of the unit) with room for the store and the relay socket.
  At start the server reads its soft open-file limit (`/proc/self/limits`) and logs one `WARNING: open-file limit
  ...` line if it is below `http_max_connections` + 256. The unit file is `deploy/skypc-server.service` (section 3b).
- Listen backlog `http_listen_backlog` (4096, 1 to 65535): connections the kernel completes and queues before the
  server accepts them, so a burst of reconnects (after a restart, all clients at once) is not reset. Linux caps it at
  `net.core.somaxconn` (4096 by default since kernel 5.4; older kernels 128): check `sysctl net.core.somaxconn` and
  raise it to at least the configured backlog, or the smaller value silently applies. `ss -ltn` shows the backlog in
  effect as Send-Q of the listening socket.
- **Stopping: send SIGTERM** (or SIGINT); the server drains and exits 0. A second signal exits at once (code 1).
  See "Restart and drain" below.
- Watch `dropped_notices` and `deferred_dropped` in the status line (section 9): `FriendOnline` fan-outs dropped because
  the store writer queue was full, and held-back ones dropped because the deferred table was full (counters only).
- Events lose their source with it: `DELETE /v1/me`, a ban, a block or a removed friendship purges the queued events of that
  key, and a notice built before the purge (a "came online" whose store read was in flight) is dropped on push. Going hidden
  or offline purges the "came online" notices still queued about the key.
- A request, accept or mutual request pushes an event only when it changes something (repeats push nothing); removing or
  blocking a friend, or hiding from one, purges the events each side had queued about the other.
- **Client address.** The per-address caps (`events_waiters_per_addr`, default 8 long-polls per address, IPv6 by /64) and the
  auth address buckets use the connection's peer address. Behind a reverse proxy without `trusted_client_header` /
  `trusted_proxy_source` configured, every client shares the proxy's address and the per-address caps starve everyone: set
  both. Players behind one shared IPv4 (CGNAT, campus, family router) also share these caps; raise
  `events_waiters_per_addr` if that shows up (each client holds at most 2 polls, normally 1).
- A held-back `FriendOnline` (cooldown) is sent by the periodic sweep in its own task (one batch at a time, so slow store
  reads never delay the next sweep), so it can lag the cooldown end by up to one sweep interval.

### 18.10 Party finder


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
  the next sweep; `DELETE /v1/me` drops everything at once and blocks the deleted key in **every** room it was in
  (host, member, pending ticket or invitation), so its credential cannot bring it back. A room's block list (keys kept
  out by bans, blocks, deletes and kicks, also the host's RESUME roster and kicked list) holds at most 4096 entries: one
  more closes the room (fail closed; the host makes a new one). A deleted key can no longer redeem a ticket or resume.

### 18.11 Relay (UDP)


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

#### Logs and supervision

- Logs go to stderr as one line per event (`LEVEL target: message`), INFO and above. Every `relay_log_every_s`
  (60) the relay logs its counters (`target skypc::relay`: hello, refused, bad_mac, conn_limited, over_budget,
  forwarded, ..., conns, rooms, shed_fast, shed_slow). Counters only: never an address, port, key or id.
- `main` supervises the sweep, the HTTP server and the relay worker: if any of them ends or panics the process logs
  which and exits non-zero, so the restart policy brings it back. If the relay worker ends its socket reader is
  aborted; if the reader ends the worker fails.

### 18.12 Capacity (load runs, `./dev server load`)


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

### 18.13 Restart and drain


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

