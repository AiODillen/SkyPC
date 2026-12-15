# Online server: final whole-branch review record (2026-12-15)

Status of branch `online` (server-rs/): all 12 plan tasks done and reviewed; final review and one fix wave (b9aec4c) done.
Nothing pushed or deployed at the time of writing.

## Results
- Full suite 396 passed / 0 failed / 11 ignored (load, image, pow-cost measurements). Clippy and cargo-deny clean.
- 500-room load: 100% delivered, ~45% of one core, p99 1.3 ms.
- Fixed in the wave: C1 (account delete blocked the key in every room: unbounded memory), C2 (trusted header off by default:
  the whole service shared one address; the server now refuses to start without `trusted_client_header` unless
  `allow_shared_client_address = true`), I2 (priority writer lane for sweep and moderation), I3 (nftables placeholders fail loudly,
  notrack/DNAT warning), registration /24 and /16 tiers, pressure-driven PoW up to 28 bits, per-skeleton cap, 14-day expiry of
  never-used accounts, `keys_max`, plus ten minors.

## Open launch blockers found by the scoped re-review
- N1: `Hub::purge_source` (events.rs) walks every queue under the global hub lock on each visible-to-hidden transition; `remember()`
  is O(n) at capacity. Thousands of sybil accounts can stall events for everyone.
- N2: the per-skeleton new-owner cap counts only created accounts; rename into a skeleton bypasses it (squat a popular name in minutes).
- Minor: `image-test.sh` refusal check can hang and does not check the error text; `expire_unused` batch stall and a 14-day race.

## Residual risks the owner must know before launch
- `keys_max` can lock out all new users (used-once accounts are kept; ~5 days at the global 5/s fills 2 M); no bulk purge tool.
- Registration from 5+ separate /16 networks still starves honest users (measured 1 in 10); PoW rises for everyone under pressure.
- With `trusted_proxy_source = 127.0.0.1` any local process can spoof the client address; keep the host single-purpose.
- Room griefing: ~4096 admitted keys later deleted close a public auto-accept room (fails closed).
- systemd start/stop and the nftables load with real addresses were never run (checklist items); a DNAT-published relay needs the notrack lines removed.
- CLI bans apply at the next ~30 s sweep.
- No client exists yet: nothing was played end to end (plan 2).

## Rulings made during execution (with cost if wrong)
1. Dev image/`dev` live in the workspace-root repo. Cost: rebuild.
2. Auth key/ban lookups are in-memory caches (no SQLite on the request path). Cost: seconds of staleness.
3. Backward clock step = operational outage (up to ~9 min of 401), replay floor kept.
4. Per-address registration bucket (1/s) before the global one. Cost: shared networks register slower.
5. JP charset unsupported; EU/US ASCII + Latin-1/Ext-A with confusable skeleton. Cost: JP names later.
6. Friends: 30-day cooldown after decline/remove/block; 20 incoming requests per target per UTC day.
7. Relay wire hardening frozen before release (per-connection MAC, sealed relay-to-client messages, WELCOME key confirmation).
8. No automatic bans (24 h mute + needs-review; reporters need key age >= 3 days); address bans not implemented.
9. Abuse fix: per-source fair-share sketch, egress 64 MiB/s, 12000 waiters, backlog 4096.
10. Final fix wave scope: header pair active, start refusal, unused-account expiry, `keys_max`; pair reservation, client, CDN and
    threshold tuning out of scope.
11. Plan workspace kept (review not clean).
