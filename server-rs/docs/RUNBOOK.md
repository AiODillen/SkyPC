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
