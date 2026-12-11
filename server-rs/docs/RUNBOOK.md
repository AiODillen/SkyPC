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

## Store

- The store is one SQLite file (path set when the server is wired up; WAL mode). **Back it up regularly**: losing it
  loses every tag. Copy it with `sqlite3 <file> ".backup <copy>"` (consistent while the server runs), not `cp`.
- All access goes through one writer thread; registered and banned keys are mirrored in memory at start and after each
  change. Edits made to the file while the server runs (for example with the `sqlite3` tool) are not seen by that
  cache until a restart: ban and unban through the server's own functions.
- No IP addresses are stored. Bans are by key only.
- `DELETE /v1/me` removes the key's account, friends, requests and blocks; reports about it stay until their 30-day
  retention ends, and its tag number stays quarantined for 60 days.

## Registration

- The proof-of-work challenge is signed with a secret made at each start and kept in memory only; challenges from
  before a restart are refused (clients fetch a new one, a few seconds of work at most).
- Difficulty: `pow_base_difficulty` bits (default 16) while successful registrations stay at or below
  `pow_rate_threshold_per_min` (60), one more bit per doubling above it, at most `pow_max_difficulty` (24).
- Per-address registration bucket (`auth_register_addr_per_s` 1/s, burst 5) is checked before the global one
  (`auth_register_per_s` 5/s, burst 20), so one address cannot use up the global allowance.
