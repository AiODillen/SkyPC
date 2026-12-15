//! Server-to-client events: per-key queues and the `GET /v1/events` long-poll.
//!
//! `GET /v1/events?wait=25` (signed) answers a JSON array of queued [`Event`]s at once if there
//! are any, and otherwise waits up to `wait` seconds (clamped to `1..=events_wait_max_s`) and
//! answers `[]` on timeout. An event is delivered once: the poll that answers it removes it.
//!
//! | Status | `error` | When |
//! | --- | --- | --- |
//! | 400 | `invalid` | `wait` is not a number |
//! | 429 | `rate_limited` | the key's `events_key_*` bucket is empty |
//! | 503 | `unavailable` | `events_waiters_max` polls are already held (or the key table is full) |
//!
//! # Bounds
//!
//! - A key's queue holds `events_queue_cap` (64) events; the oldest is dropped past it.
//! - An event older than `events_ttl_s` (5 minutes) is dropped, on delivery and by [`Hub::sweep`].
//! - At most [`MAX_POLLS_PER_KEY`] (2) polls wait per key; a newer poll answers the oldest with `[]`.
//! - At most `events_waiters_max` polls wait in all; excess polls get `503`. A poll that replaces the
//!   same key's older one needs no room. One address (IPv6 by /64) holds at most `events_waiters_per_addr`
//!   polls, and `events_reserved_aged_pct` of the cap is kept for keys older than `new_key_wait_s`.
//! - `FriendOnline` events coalesce per tag and `Invite` events per inviter; at most `events_total_max` events are queued in all.
//! - Each event remembers the key that caused it; [`Hub::purge_from`] drops them when a
//!   friendship, request or hide ends.
//! - At most `events_max_keys` keys hold a queue or a waiting poll. Events for any other key are
//!   dropped, as are events for keys that are not registered or are banned (so a deleted key
//!   cannot collect events).
//!
//! Nothing here is written to disk.
use std::collections::{HashMap, VecDeque};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::net::{IpAddr, SocketAddr};
use std::time::Duration;

use axum::Json;
use axum::extract::{ConnectInfo, State};
use axum::http::{HeaderMap, StatusCode, Uri};
use axum::response::{IntoResponse, Response};
use serde::{Deserialize, Serialize};
use tokio::sync::Notify;

use crate::auth::{AuthError, AuthedKey, BanCheck, KeyLookup, bucket_ip, error_response, error_with, key_id};
use crate::clock::Clock;
use crate::config::Config;
use crate::limits::KeyedLimiter;
use crate::server::AppState;

/// Long-polls that may wait at once for one key.
pub const MAX_POLLS_PER_KEY: usize = 2;
/// Least time between two sweeps triggered by a full table, milliseconds.
const SWEEP_RETRY_MS: u64 = 1000;
/// Tracked keys in the poll bucket.
const LIMITER_KEYS: usize = 1 << 16;
/// A purge is remembered this long: a notice computed from a store read made before it (still
/// in flight) is dropped when it arrives ([`Hub::push_since`]).
const PURGE_MEMORY_MS: u64 = 120_000;
/// Purges remembered at most (pairs and sources each); past it the oldest is forgotten.
const PURGE_MEMORY_MAX: usize = 100_000;

/// Something to tell a client. JSON: `{"type": "friend_request", "tag": "Ash#1234"}`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum Event {
    /// `tag` asked to be your friend.
    FriendRequest {
        /// The sender.
        tag: String,
    },
    /// `tag` accepted your request (or asked you back).
    FriendAccepted {
        /// The new friend.
        tag: String,
    },
    /// A friend came online.
    FriendOnline {
        /// The friend.
        tag: String,
    },
    /// Somebody wants to join your listed game ([`crate::finder`]).
    JoinRequest {
        /// The pending join id (32 hex digits), for `POST /v1/joins/{id}/answer`.
        id: String,
        /// The asker's tag.
        tag: String,
    },
    /// Your join request was accepted ([`crate::finder`]).
    JoinAccepted {
        /// The relay ticket, 32 hex digits.
        #[serde(with = "hex16")]
        ticket: [u8; 16],
    },
    /// Your join request will not be answered: refused, lapsed or the listing went away. The
    /// same event for every reason ([`crate::finder`]).
    JoinDeclined {
        /// The pending join id.
        id: String,
    },
    /// A friend invites you to a room ([`crate::finder`]).
    Invite {
        /// The room id, 32 hex digits, for `POST /v1/rooms/{room}/invite/accept`.
        room: String,
        /// The inviting friend.
        tag: String,
    },
}

mod hex16 {
    use serde::{Deserialize, Deserializer, Serializer};

    pub fn serialize<S: Serializer>(v: &[u8; 16], s: S) -> Result<S::Ok, S::Error> {
        let mut out = String::with_capacity(32);
        for b in v {
            out.push_str(&format!("{b:02x}"));
        }
        s.serialize_str(&out)
    }

    pub fn deserialize<'de, D: Deserializer<'de>>(d: D) -> Result<[u8; 16], D::Error> {
        let s = String::deserialize(d)?;
        let bad = || serde::de::Error::custom("ticket must be 32 lowercase hex digits");
        if s.len() != 32 {
            return Err(bad());
        }
        let mut out = [0u8; 16];
        for (o, pair) in out.iter_mut().zip(s.as_bytes().chunks(2)) {
            let digit = |c: u8| match c {
                b'0'..=b'9' => Some(c - b'0'),
                b'a'..=b'f' => Some(c - b'a' + 10),
                _ => None,
            };
            match pair {
                [h, l] => *o = digit(*h).ok_or_else(bad)? << 4 | digit(*l).ok_or_else(bad)?,
                _ => return Err(bad()),
            }
        }
        Ok(out)
    }
}

/// The hub cannot take another waiting poll.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct HubFull;

struct Waiter {
    id: u64,
    kick: Arc<Notify>,
    addr: IpAddr,
}

struct Queued {
    at: u64,
    /// The key the event is about (who caused it), for [`Hub::purge_from`].
    from: Option<[u8; 32]>,
    event: Event,
}

struct Slot {
    queue: VecDeque<Queued>,
    notify: Arc<Notify>,
    waiters: Vec<Waiter>,
}

impl Slot {
    fn new() -> Self {
        Self { queue: VecDeque::new(), notify: Arc::new(Notify::new()), waiters: Vec::new() }
    }

    fn unused(&self) -> bool {
        self.queue.is_empty() && self.waiters.is_empty()
    }
}

#[derive(Default)]
struct Inner {
    slots: HashMap<[u8; 32], Slot>,
    waiters: usize,
    by_addr: HashMap<IpAddr, usize>,
    /// Events queued over all slots.
    total: usize,
    /// When the last sweep ran (ms) and how many ran.
    last_sweep: Option<u64>,
    sweeps: u64,
    /// (target, source) pairs purged recently: the purge's mark and time ([`Hub::purge_from`]).
    severed: HashMap<([u8; 32], [u8; 32]), (u64, u64)>,
    /// Sources purged from every queue recently: mark and time ([`Hub::purge_source`]).
    quiet: HashMap<[u8; 32], (u64, u64)>,
    /// Purges so far: a [`Hub::mark`] taken before a purge is below that purge's number, one taken
    /// after it is not (a counter, so two things in the same millisecond still have an order).
    purges: u64,
}

/// Remember `k` with the purge number `mark` at `now` in a purge memory: entries older than
/// [`PURGE_MEMORY_MS`] go first; a still full memory forgets its oldest entry.
fn remember<K: std::hash::Hash + Eq + Copy>(
    m: &mut HashMap<K, (u64, u64)>,
    k: K,
    mark: u64,
    now: u64,
) {
    if !m.contains_key(&k) && m.len() >= PURGE_MEMORY_MAX {
        m.retain(|_, (_, t)| now.saturating_sub(*t) < PURGE_MEMORY_MS);
        if m.len() >= PURGE_MEMORY_MAX
            && let Some(old) = m.iter().min_by_key(|(_, (_, t))| *t).map(|(k, _)| *k)
        {
            m.remove(&old);
        }
    }
    m.insert(k, (mark, now));
}

impl Inner {
    /// Forget a waiter's counts (it left or was replaced).
    fn release(&mut self, w: &Waiter) {
        self.waiters = self.waiters.saturating_sub(1);
        if let Some(n) = self.by_addr.get_mut(&w.addr) {
            *n = n.saturating_sub(1);
            if *n == 0 {
                self.by_addr.remove(&w.addr);
            }
        }
    }

    /// Remove a whole slot: its queue count and its waiters (they answer `[]`).
    fn remove_slot(&mut self, key: &[u8; 32]) {
        if let Some(slot) = self.slots.remove(key) {
            self.total = self.total.saturating_sub(slot.queue.len());
            for w in &slot.waiters {
                self.release(w);
                w.kick.notify_one();
            }
        }
    }

    /// A sweep from a full table, at most once per [`SWEEP_RETRY_MS`]: a flood of pushes that
    /// find the table full must not each walk it.
    fn try_sweep(&mut self, now: u64, ttl_ms: u64) {
        if self.last_sweep.is_some_and(|l| now.abs_diff(l) < SWEEP_RETRY_MS) {
            return;
        }
        self.sweep(now, ttl_ms);
    }

    fn sweep(&mut self, now: u64, ttl_ms: u64) {
        self.last_sweep = Some(now);
        self.sweeps += 1;
        let mut total = 0;
        for slot in self.slots.values_mut() {
            slot.queue.retain(|q| now.saturating_sub(q.at) < ttl_ms);
            total += slot.queue.len();
        }
        self.total = total;
        self.slots.retain(|_, s| !s.unused());
        self.severed
            .retain(|_, (_, t)| now.saturating_sub(*t) < PURGE_MEMORY_MS);
        self.quiet
            .retain(|_, (_, t)| now.saturating_sub(*t) < PURGE_MEMORY_MS);
    }
}

/// The per-key event queues and the waiting polls.
pub struct Hub {
    inner: Mutex<Inner>,
    clock: Arc<dyn Clock>,
    keys: Arc<dyn KeyLookup>,
    bans: Arc<dyn BanCheck>,
    ttl_ms: u64,
    queue_cap: usize,
    max_keys: usize,
    max_total: usize,
    max_waiters: usize,
    reserved_waiters: usize,
    per_addr: usize,
    next_id: AtomicU64,
    dropped_notices: AtomicU64,
    poll_limit: KeyedLimiter<[u8; 32]>,
    closing: AtomicBool,
}

impl Hub {
    /// A hub with the limits of `config`. Events are accepted only for keys `keys` knows and
    /// `bans` does not ban.
    #[must_use]
    pub fn new(config: &Config, clock: Arc<dyn Clock>, keys: Arc<dyn KeyLookup>, bans: Arc<dyn BanCheck>) -> Self {
        let max_waiters = config.events_waiters_max.max(1);
        let pct = usize::try_from(config.events_reserved_aged_pct.min(90)).unwrap_or(0);
        Self {
            inner: Mutex::new(Inner::default()),
            clock,
            keys,
            bans,
            ttl_ms: config.events_ttl_s.saturating_mul(1000),
            queue_cap: config.events_queue_cap.max(1),
            max_keys: config.events_max_keys.max(1),
            max_total: config.events_total_max.max(1),
            max_waiters,
            reserved_waiters: max_waiters.saturating_mul(pct) / 100,
            per_addr: config.events_waiters_per_addr.max(1),
            next_id: AtomicU64::new(0),
            dropped_notices: AtomicU64::new(0),
            closing: AtomicBool::new(false),
            poll_limit: KeyedLimiter::new(
                f64::from(config.events_key_per_min) / 60.0,
                f64::from(config.events_key_burst),
                LIMITER_KEYS,
            ),
        }
    }

    /// The server drains: every waiting poll answers now (with what is queued, usually `[]`)
    /// and later polls do not wait.
    pub fn close(&self) {
        self.closing.store(true, Ordering::SeqCst);
        let g = self.lock();
        for slot in g.slots.values() {
            for w in &slot.waiters {
                w.kick.notify_one();
            }
        }
    }

    fn lock(&self) -> MutexGuard<'_, Inner> {
        self.inner.lock().unwrap_or_else(PoisonError::into_inner)
    }

    fn registered(&self, key: &[u8; 32]) -> bool {
        self.keys.known(&key_id(key)) == Some(*key) && !self.bans.banned(key)
    }

    /// Queue `event` for `key` and wake a waiting poll; see [`Hub::push_from`].
    pub fn push(&self, key: [u8; 32], event: Event) {
        self.push_from(key, None, event);
    }

    /// Queue `event` for `key`, caused by `source`, and wake a waiting poll.
    ///
    /// Dropped (silently) for an unregistered or banned key and when `events_max_keys` keys are
    /// in use. A `FriendOnline` replaces a queued one for the same tag (moved to the back). Past
    /// the per-key cap the oldest event goes; past `events_total_max` in all, the oldest of this
    /// key's queue goes first (and the event is dropped if the key has none).
    pub fn push_from(&self, key: [u8; 32], source: Option<[u8; 32]>, event: Event) {
        self.push_inner(key, source, event, None);
    }

    /// The current purge mark: take it before a store read whose result is pushed with
    /// [`Hub::push_since`].
    pub fn mark(&self) -> u64 {
        self.lock().purges
    }

    /// As [`Hub::push_from`] for a notice computed from a store read made after [`Hub::mark`]
    /// returned `since`: it is dropped if `key`'s events from `source` were purged since then ([`Hub::purge_from`]: a
    /// block, a removal, a hide) or `source` was purged everywhere ([`Hub::purge_source`]:
    /// "appear offline", a delete). Closes the race of a read before and a push after a purge.
    pub fn push_since(&self, key: [u8; 32], source: [u8; 32], event: Event, since: u64) {
        self.push_inner(key, Some(source), event, Some(since));
    }

    fn push_inner(
        &self,
        key: [u8; 32],
        source: Option<[u8; 32]>,
        event: Event,
        since: Option<u64>,
    ) {
        // A deleted (or banned) source causes nothing any more, also when its push was in flight.
        if !self.registered(&key) || source.is_some_and(|s| !self.registered(&s)) {
            return;
        }
        let now = self.clock.now_ms();
        let mut g = self.lock();
        let g = &mut *g;
        if let (Some(since), Some(src)) = (since, source)
            && (g.severed.get(&(key, src)).is_some_and(|(m, _)| *m > since)
                || g.quiet.get(&src).is_some_and(|(m, _)| *m > since))
        {
            return;
        }
        if !g.slots.contains_key(&key) && g.slots.len() >= self.max_keys {
            g.try_sweep(now, self.ttl_ms);
            if g.slots.len() >= self.max_keys {
                return;
            }
        }
        // A repeated notice replaces its older twin first, so it never costs another event.
        if let (Event::FriendOnline { tag }, Some(slot)) = (&event, g.slots.get_mut(&key)) {
            let before = slot.queue.len();
            slot.queue
                .retain(|q| !matches!(&q.event, Event::FriendOnline { tag: t } if t == tag));
            g.total -= before - slot.queue.len();
        }
        // One open invitation per inviter: a newer one replaces the older.
        if let (Event::Invite { .. }, Some(src), Some(slot)) = (&event, source, g.slots.get_mut(&key)) {
            let before = slot.queue.len();
            slot.queue
                .retain(|q| !(matches!(q.event, Event::Invite { .. }) && q.from == Some(src)));
            g.total -= before - slot.queue.len();
        }
        if g.total >= self.max_total {
            g.try_sweep(now, self.ttl_ms);
        }
        if g.total >= self.max_total {
            if g.slots.get_mut(&key).and_then(|s| s.queue.pop_front()).is_none() {
                return;
            }
            g.total -= 1;
        }
        let slot = g.slots.entry(key).or_insert_with(Slot::new);
        while slot.queue.len() >= self.queue_cap {
            slot.queue.pop_front();
            g.total -= 1;
        }
        slot.queue.push_back(Queued { at: now, from: source, event });
        g.total += 1;
        slot.notify.notify_one();
    }

    /// Drop the events queued for `target` that `source` caused (the relationship ended); a
    /// notice from a store read before now is dropped too ([`Hub::push_since`]).
    pub fn purge_from(&self, target: &[u8; 32], source: &[u8; 32]) {
        let now = self.clock.now_ms();
        let mut g = self.lock();
        let g = &mut *g;
        g.purges += 1;
        let mark = g.purges;
        remember(&mut g.severed, (*target, *source), mark, now);
        let Some(slot) = g.slots.get_mut(target) else {
            return;
        };
        let before = slot.queue.len();
        slot.queue.retain(|q| q.from.as_ref() != Some(source));
        g.total -= before - slot.queue.len();
        if slot.unused() {
            g.slots.remove(target);
        }
    }

    /// Drop what `source` caused from every queue: only its `FriendOnline` notices if
    /// `online_only` (it turned "appear offline" on), else everything (its account was deleted).
    /// A notice from a store read before now is dropped too ([`Hub::push_since`]). Walks every
    /// queue: call it on such a transition only, not per heartbeat.
    pub fn purge_source(&self, source: &[u8; 32], online_only: bool) {
        let now = self.clock.now_ms();
        let mut g = self.lock();
        let g = &mut *g;
        g.purges += 1;
        let mark = g.purges;
        remember(&mut g.quiet, *source, mark, now);
        let mut dropped = 0;
        for slot in g.slots.values_mut() {
            let before = slot.queue.len();
            slot.queue.retain(|q| {
                q.from.as_ref() != Some(source)
                    || (online_only && !matches!(q.event, Event::FriendOnline { .. }))
            });
            dropped += before - slot.queue.len();
        }
        g.total = g.total.saturating_sub(dropped);
        g.slots.retain(|_, s| !s.unused());
    }

    /// Drop the events queued for `target` that match `pred` (a join request that was answered
    /// or lapsed, so stale notices never pile up in the host's queue).
    pub fn retract(&self, target: &[u8; 32], pred: impl Fn(&Event) -> bool) {
        let mut g = self.lock();
        let g = &mut *g;
        let Some(slot) = g.slots.get_mut(target) else { return };
        let before = slot.queue.len();
        slot.queue.retain(|q| !pred(&q.event));
        g.total -= before - slot.queue.len();
        if slot.unused() {
            g.slots.remove(target);
        }
    }

    /// Events waiting for `key` (expired ones included until they are dropped).
    #[must_use]
    pub fn queued(&self, key: &[u8; 32]) -> usize {
        self.lock().slots.get(key).map_or(0, |s| s.queue.len())
    }

    /// Events queued over all keys.
    #[must_use]
    pub fn total_queued(&self) -> usize {
        self.lock().total
    }

    /// Keys holding a queue or a waiting poll.
    #[must_use]
    pub fn key_count(&self) -> usize {
        self.lock().slots.len()
    }

    /// Polls waiting right now.
    #[must_use]
    pub fn waiters(&self) -> usize {
        self.lock().waiters
    }

    /// Sweeps run so far (periodic and from a full table).
    #[must_use]
    pub fn sweeps(&self) -> u64 {
        self.lock().sweeps
    }

    /// Addresses with a waiting poll.
    #[must_use]
    pub fn addr_tracked(&self) -> usize {
        self.lock().by_addr.len()
    }

    /// Have the polls of keys younger than `new_key_wait_s` used up their share (the rest of the
    /// waiter cap is kept for older keys)?
    #[must_use]
    pub fn fresh_full(&self) -> bool {
        self.lock().waiters >= self.max_waiters.saturating_sub(self.reserved_waiters)
    }

    /// Count a `FriendOnline` that could not be sent because the store queue was full.
    pub fn note_dropped_notice(&self) {
        self.dropped_notices.fetch_add(1, Ordering::Relaxed);
    }

    /// `FriendOnline` fan-outs dropped so far (no identities; for the operator's metrics).
    #[must_use]
    pub fn dropped_notices(&self) -> u64 {
        self.dropped_notices.load(Ordering::Relaxed)
    }

    /// Forget everything about `key` (deleted account); its waiting polls answer `[]`.
    pub fn drop_key(&self, key: &[u8; 32]) {
        self.lock().remove_slot(key);
    }

    /// Drop expired events and keys that hold nothing, and the queues of keys that are no
    /// longer registered. Run periodically ([`crate::sweep::spawn`]).
    pub fn sweep(&self, now: u64) {
        let keys: Vec<[u8; 32]> = {
            let mut g = self.lock();
            g.sweep(now, self.ttl_ms);
            g.slots.keys().copied().collect()
        };
        // The key and ban lookups take their own locks: not under ours.
        let gone: Vec<[u8; 32]> = keys.into_iter().filter(|k| !self.registered(k)).collect();
        if gone.is_empty() {
            return;
        }
        let mut g = self.lock();
        for k in &gone {
            g.remove_slot(k);
        }
    }

    /// Take the live events of `key`.
    fn drain(&self, key: &[u8; 32]) -> Vec<Event> {
        let now = self.clock.now_ms();
        let mut g = self.lock();
        let g = &mut *g;
        let Some(slot) = g.slots.get_mut(key) else { return Vec::new() };
        g.total = g.total.saturating_sub(slot.queue.len());
        let ttl = self.ttl_ms;
        let out: Vec<Event> = slot
            .queue
            .drain(..)
            .filter(|q| now.saturating_sub(q.at) < ttl)
            .map(|q| q.event)
            .collect();
        if slot.unused() {
            g.slots.remove(key);
        }
        out
    }

    /// Answer the queued events of `key` or wait up to `wait` for one. At most
    /// [`MAX_POLLS_PER_KEY`] polls wait per key (the oldest is answered with an empty list, and
    /// that replacement is never refused for a cap). `addr` is the client address (IPv6 is
    /// counted by /64); `aged` says the key is older than the new-key wait and may use the
    /// share of the waiter cap kept for such keys.
    ///
    /// # Errors
    /// [`HubFull`] when the waiter cap (or this address's, or the fresh keys' share) is used up,
    /// or the key table is full.
    pub async fn poll(&self, key: [u8; 32], addr: IpAddr, aged: bool, wait: Duration) -> Result<Vec<Event>, HubFull> {
        let first = self.drain(&key);
        if !first.is_empty() || self.closing.load(Ordering::SeqCst) {
            return Ok(first);
        }
        let addr = bucket_ip(addr);
        let id = self.next_id.fetch_add(1, Ordering::Relaxed);
        let kick = Arc::new(Notify::new());
        let notify = {
            let now = self.clock.now_ms();
            let mut g = self.lock();
            let g = &mut *g;
            // A client that reconnects replaces its own oldest poll: that needs no new room.
            let oldest = g
                .slots
                .get(&key)
                .filter(|s| s.waiters.len() >= MAX_POLLS_PER_KEY)
                .and_then(|s| s.waiters.first())
                .map(|w| w.addr);
            if oldest.is_none() {
                let limit = if aged { self.max_waiters } else { self.max_waiters.saturating_sub(self.reserved_waiters) };
                if g.waiters >= limit {
                    return Err(HubFull);
                }
            }
            let mine = g.by_addr.get(&addr).copied().unwrap_or(0);
            if mine.saturating_sub(usize::from(oldest == Some(addr))) >= self.per_addr {
                return Err(HubFull);
            }
            if !g.slots.contains_key(&key) && g.slots.len() >= self.max_keys {
                g.try_sweep(now, self.ttl_ms);
                if g.slots.len() >= self.max_keys {
                    return Err(HubFull);
                }
            }
            let slot = g.slots.entry(key).or_insert_with(Slot::new);
            let mut replaced = Vec::new();
            while slot.waiters.len() >= MAX_POLLS_PER_KEY {
                replaced.push(slot.waiters.remove(0));
            }
            slot.waiters.push(Waiter { id, kick: kick.clone(), addr });
            // A close between the check above and here still reaches this poll.
            if self.closing.load(Ordering::SeqCst) {
                kick.notify_one();
            }
            let notify = slot.notify.clone();
            for old in &replaced {
                old.kick.notify_one();
                g.release(old);
            }
            g.waiters += 1;
            *g.by_addr.entry(addr).or_insert(0) += 1;
            notify
        };
        let _guard = WaitGuard { hub: self, key, id };
        let sleep = tokio::time::sleep(wait);
        tokio::pin!(sleep);
        loop {
            let events = self.drain(&key);
            if !events.is_empty() {
                return Ok(events);
            }
            tokio::select! {
                () = notify.notified() => {}
                () = kick.notified() => return Ok(Vec::new()),
                () = &mut sleep => return Ok(Vec::new()),
            }
        }
    }

    /// Spend a poll token of `key`.
    #[must_use]
    pub fn allow_poll(&self, key: &[u8; 32], now: u64) -> bool {
        self.poll_limit.allow(key, now, 1.0)
    }
}

/// Removes a poll from its slot when the request ends, however it ends (answer, timeout,
/// client gone).
struct WaitGuard<'a> {
    hub: &'a Hub,
    key: [u8; 32],
    id: u64,
}

impl Drop for WaitGuard<'_> {
    fn drop(&mut self) {
        let mut g = self.hub.lock();
        let g = &mut *g;
        let Some(slot) = g.slots.get_mut(&self.key) else { return };
        let mut gone = Vec::new();
        let mut i = 0;
        while let Some(w) = slot.waiters.get(i) {
            if w.id == self.id {
                gone.push(slot.waiters.remove(i));
            } else {
                i += 1;
            }
        }
        if slot.unused() {
            g.slots.remove(&self.key);
        }
        for w in &gone {
            g.release(w);
        }
    }
}

/// `wait` from a query string: absent is the maximum, junk is `None`.
fn wait_param(uri: &Uri, max_s: u64) -> Option<u64> {
    let Some(q) = uri.query() else { return Some(max_s) };
    let mut wait = max_s;
    for pair in q.split('&') {
        if let Some(v) = pair.strip_prefix("wait=") {
            if v.is_empty() || v.len() > 10 || !v.bytes().all(|b| b.is_ascii_digit()) {
                return None;
            }
            wait = v.parse().ok()?;
        }
    }
    Some(wait.clamp(1, max_s.max(1)))
}

/// `GET /v1/events?wait=25`.
pub async fn poll(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    uri: Uri,
) -> Response {
    let now = st.auth().now_ms();
    let hub = st.hub();
    if !hub.allow_poll(&me, now) {
        return error_response(AuthError::Limited, now);
    }
    let Some(wait) = wait_param(&uri, st.events_wait_max_s()) else {
        return error_with(StatusCode::BAD_REQUEST, "invalid", now);
    };
    let Some(addr) = st.auth().client_addr(&headers, Some(peer.ip())) else {
        return error_response(AuthError::Limited, now);
    };
    // The age of the key only matters when fresh keys have used up their share of the polls.
    let aged = !hub.fresh_full()
        || st
            .store()
            .cache()
            .created_ms(&me)
            .is_some_and(|c| now >= c.saturating_add(st.new_key_wait_ms()));
    match hub.poll(me, addr, aged, Duration::from_secs(wait)).await {
        Ok(events) => Json(events).into_response(),
        Err(HubFull) => error_with(StatusCode::SERVICE_UNAVAILABLE, "unavailable", now),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn wait_is_clamped_and_strict() {
        let u = |s: &str| s.parse::<Uri>().unwrap();
        assert_eq!(wait_param(&u("/v1/events"), 25), Some(25));
        assert_eq!(wait_param(&u("/v1/events?wait=10"), 25), Some(10));
        assert_eq!(wait_param(&u("/v1/events?wait=0"), 25), Some(1));
        assert_eq!(wait_param(&u("/v1/events?wait=99999"), 25), Some(25));
        assert_eq!(wait_param(&u("/v1/events?wait=-1"), 25), None);
        assert_eq!(wait_param(&u("/v1/events?wait="), 25), None);
        assert_eq!(wait_param(&u("/v1/events?wait=99999999999999"), 25), None);
        assert_eq!(wait_param(&u("/v1/events?x=1"), 25), Some(25));
    }

    fn hub() -> (
        Hub,
        Arc<crate::clock::TestClock>,
        Arc<crate::auth::MemoryKeys>,
    ) {
        let clock = Arc::new(crate::clock::TestClock::new(1_000));
        let keys = Arc::new(crate::auth::MemoryKeys::default());
        for k in 1..=4u8 {
            keys.insert([k; 32]);
        }
        let hub = Hub::new(
            &Config::default(),
            clock.clone(),
            keys.clone(),
            Arc::new(crate::auth::NoBans),
        );
        (hub, clock, keys)
    }

    fn online(n: u8) -> Event {
        Event::FriendOnline {
            tag: format!("F#{n}"),
        }
    }

    /// Minor 1: a "came online" notice computed from a store read made before a block (or a
    /// removal, or a hide) is dropped when it arrives after the purge.
    #[test]
    fn a_notice_from_before_a_purge_is_dropped() {
        let (hub, _, _) = hub();
        let (me, friend) = ([1u8; 32], [2u8; 32]);
        // Same millisecond throughout: the order comes from the mark, not the clock.
        let read_at = hub.mark();
        hub.purge_from(&friend, &me);
        hub.push_since(friend, me, online(1), read_at);
        assert_eq!(hub.queued(&friend), 0, "read before the purge: dropped");
        hub.push_since(friend, me, online(1), hub.mark());
        assert_eq!(hub.queued(&friend), 1, "read after it: delivered");
    }

    /// Minor 1: "appear offline" and a delete purge what the key caused in every queue, and a
    /// notice in flight from before is dropped.
    #[test]
    fn purge_source_clears_every_queue() {
        let (hub, clock, keys) = hub();
        let (me, f1, f2, other) = ([1u8; 32], [2u8; 32], [3u8; 32], [4u8; 32]);
        let read_at = hub.mark();
        hub.push_from(f1, Some(me), online(1));
        hub.push_from(f2, Some(me), online(1));
        hub.push_from(f2, Some(me), Event::FriendRequest { tag: "A#1".into() });
        hub.push_from(f2, Some(other), online(4));
        clock.advance(1);
        hub.purge_source(&me, true);
        assert_eq!(
            (hub.queued(&f1), hub.queued(&f2)),
            (0, 2),
            "only my FriendOnline notices go"
        );
        hub.push_since(f1, me, online(1), read_at);
        assert_eq!(
            hub.queued(&f1),
            0,
            "in flight from before the hide: dropped"
        );
        hub.purge_source(&me, false);
        assert_eq!(hub.queued(&f2), 1, "a delete takes everything I caused");
        assert_eq!(hub.total_queued(), 1);
        // Events caused by a key that is no longer registered are not queued at all.
        keys.remove(&me);
        hub.push_from(f1, Some(me), Event::FriendRequest { tag: "A#1".into() });
        assert_eq!(hub.queued(&f1), 0);
    }

    #[test]
    fn event_json_shape() {
        let e = Event::JoinAccepted { ticket: [0xab; 16] };
        let s = serde_json::to_string(&e).unwrap();
        assert_eq!(s, format!("{{\"type\":\"join_accepted\",\"ticket\":\"{}\"}}", "ab".repeat(16)));
        assert_eq!(serde_json::from_str::<Event>(&s).unwrap(), e);
        let e = Event::JoinRequest { id: "ab".repeat(16), tag: "Ash#1234".into() };
        assert_eq!(
            serde_json::to_string(&e).unwrap(),
            format!(r#"{{"type":"join_request","id":"{}","tag":"Ash#1234"}}"#, "ab".repeat(16))
        );
        let e = Event::JoinDeclined { id: "cd".repeat(16) };
        assert_eq!(serde_json::to_string(&e).unwrap(), format!(r#"{{"type":"join_declined","id":"{}"}}"#, "cd".repeat(16)));
    }
}
