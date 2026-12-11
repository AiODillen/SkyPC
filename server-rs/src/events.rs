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
//! - At most `events_waiters_max` polls wait in all; excess polls get `503`.
//! - At most `events_max_keys` keys hold a queue or a waiting poll. Events for any other key are
//!   dropped, as are events for keys that are not registered or are banned (so a deleted key
//!   cannot collect events).
//!
//! Nothing here is written to disk.
use std::collections::{HashMap, VecDeque};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::time::Duration;

use axum::Json;
use axum::extract::State;
use axum::http::{StatusCode, Uri};
use axum::response::{IntoResponse, Response};
use serde::{Deserialize, Serialize};
use tokio::sync::Notify;

use crate::auth::{AuthError, AuthedKey, BanCheck, KeyLookup, error_response, error_with, key_id};
use crate::clock::Clock;
use crate::config::Config;
use crate::limits::KeyedLimiter;
use crate::server::AppState;

/// Long-polls that may wait at once for one key.
pub const MAX_POLLS_PER_KEY: usize = 2;
/// Tracked keys in the poll bucket.
const LIMITER_KEYS: usize = 1 << 16;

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
    /// Somebody wants to join your room (Task 7).
    JoinRequest {
        /// Request id, to answer it.
        id: u64,
        /// The asker, when it is a friend.
        tag: Option<String>,
    },
    /// Your join request was accepted (Task 7).
    JoinAccepted {
        /// The relay ticket, 32 hex digits.
        #[serde(with = "hex16")]
        ticket: [u8; 16],
    },
    /// A friend invites you to a room (Task 7).
    Invite {
        /// The room.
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
}

struct Slot {
    queue: VecDeque<(u64, Event)>,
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
    max_waiters: usize,
    next_id: AtomicU64,
    poll_limit: KeyedLimiter<[u8; 32]>,
}

impl Hub {
    /// A hub with the limits of `config`. Events are accepted only for keys `keys` knows and
    /// `bans` does not ban.
    #[must_use]
    pub fn new(config: &Config, clock: Arc<dyn Clock>, keys: Arc<dyn KeyLookup>, bans: Arc<dyn BanCheck>) -> Self {
        Self {
            inner: Mutex::new(Inner::default()),
            clock,
            keys,
            bans,
            ttl_ms: config.events_ttl_s.saturating_mul(1000),
            queue_cap: config.events_queue_cap.max(1),
            max_keys: config.events_max_keys.max(1),
            max_waiters: config.events_waiters_max.max(1),
            next_id: AtomicU64::new(0),
            poll_limit: KeyedLimiter::new(
                f64::from(config.events_key_per_min) / 60.0,
                f64::from(config.events_key_burst),
                LIMITER_KEYS,
            ),
        }
    }

    fn lock(&self) -> MutexGuard<'_, Inner> {
        self.inner.lock().unwrap_or_else(PoisonError::into_inner)
    }

    fn registered(&self, key: &[u8; 32]) -> bool {
        self.keys.known(&key_id(key)) == Some(*key) && !self.bans.banned(key)
    }

    /// Queue `event` for `key` and wake a waiting poll. Dropped (silently) for an unregistered
    /// or banned key and when `events_max_keys` keys are already in use; the oldest event of a
    /// full queue is dropped.
    pub fn push(&self, key: [u8; 32], event: Event) {
        if !self.registered(&key) {
            return;
        }
        let now = self.clock.now_ms();
        let mut g = self.lock();
        if !g.slots.contains_key(&key) && g.slots.len() >= self.max_keys {
            Self::sweep_locked(&mut g, now, self.ttl_ms);
            if g.slots.len() >= self.max_keys {
                return;
            }
        }
        let slot = g.slots.entry(key).or_insert_with(Slot::new);
        while slot.queue.len() >= self.queue_cap {
            slot.queue.pop_front();
        }
        slot.queue.push_back((now, event));
        slot.notify.notify_one();
    }

    /// Events waiting for `key` (expired ones included until they are dropped).
    #[must_use]
    pub fn queued(&self, key: &[u8; 32]) -> usize {
        self.lock().slots.get(key).map_or(0, |s| s.queue.len())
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

    /// Forget everything about `key` (deleted account); its waiting polls answer `[]`.
    pub fn drop_key(&self, key: &[u8; 32]) {
        let mut g = self.lock();
        if let Some(slot) = g.slots.remove(key) {
            g.waiters = g.waiters.saturating_sub(slot.waiters.len());
            for w in &slot.waiters {
                w.kick.notify_one();
            }
        }
    }

    /// Drop expired events and keys that hold nothing, and the queues of keys that are no
    /// longer registered. Run periodically ([`crate::sweep::spawn`]).
    pub fn sweep(&self, now: u64) {
        let mut g = self.lock();
        Self::sweep_locked(&mut g, now, self.ttl_ms);
        let gone: Vec<[u8; 32]> = g.slots.keys().filter(|k| !self.registered(k)).copied().collect();
        for k in gone {
            if let Some(slot) = g.slots.remove(&k) {
                g.waiters = g.waiters.saturating_sub(slot.waiters.len());
                for w in &slot.waiters {
                    w.kick.notify_one();
                }
            }
        }
    }

    fn sweep_locked(g: &mut Inner, now: u64, ttl_ms: u64) {
        for slot in g.slots.values_mut() {
            slot.queue.retain(|(t, _)| now.saturating_sub(*t) < ttl_ms);
        }
        g.slots.retain(|_, s| !s.unused());
    }

    /// Take the live events of `key`.
    fn drain(&self, key: &[u8; 32]) -> Vec<Event> {
        let now = self.clock.now_ms();
        let mut g = self.lock();
        let Some(slot) = g.slots.get_mut(key) else { return Vec::new() };
        let ttl = self.ttl_ms;
        let out: Vec<Event> = slot
            .queue
            .drain(..)
            .filter(|(t, _)| now.saturating_sub(*t) < ttl)
            .map(|(_, e)| e)
            .collect();
        if slot.unused() {
            g.slots.remove(key);
        }
        out
    }

    /// Answer the queued events of `key` or wait up to `wait` for one. At most
    /// [`MAX_POLLS_PER_KEY`] polls wait per key (the oldest is answered with an empty list).
    ///
    /// # Errors
    /// [`HubFull`] when `events_waiters_max` polls wait already, or the key table is full.
    pub async fn poll(&self, key: [u8; 32], wait: Duration) -> Result<Vec<Event>, HubFull> {
        let first = self.drain(&key);
        if !first.is_empty() {
            return Ok(first);
        }
        let id = self.next_id.fetch_add(1, Ordering::Relaxed);
        let kick = Arc::new(Notify::new());
        let notify = {
            let now = self.clock.now_ms();
            let mut g = self.lock();
            if g.waiters >= self.max_waiters {
                return Err(HubFull);
            }
            if !g.slots.contains_key(&key) && g.slots.len() >= self.max_keys {
                Self::sweep_locked(&mut g, now, self.ttl_ms);
                if g.slots.len() >= self.max_keys {
                    return Err(HubFull);
                }
            }
            let slot = g.slots.entry(key).or_insert_with(Slot::new);
            let mut dropped = 0;
            while slot.waiters.len() >= MAX_POLLS_PER_KEY {
                let old = slot.waiters.remove(0);
                old.kick.notify_one();
                dropped += 1;
            }
            slot.waiters.push(Waiter { id, kick: kick.clone() });
            let notify = slot.notify.clone();
            g.waiters = (g.waiters + 1).saturating_sub(dropped);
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
        let Some(slot) = g.slots.get_mut(&self.key) else { return };
        let before = slot.waiters.len();
        slot.waiters.retain(|w| w.id != self.id);
        let removed = before - slot.waiters.len();
        if slot.unused() {
            g.slots.remove(&self.key);
        }
        g.waiters = g.waiters.saturating_sub(removed);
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
pub async fn poll(State(st): State<AppState>, AuthedKey(me): AuthedKey, uri: Uri) -> Response {
    let now = st.auth().now_ms();
    let hub = st.hub();
    if !hub.allow_poll(&me, now) {
        return error_response(AuthError::Limited, now);
    }
    let Some(wait) = wait_param(&uri, st.events_wait_max_s()) else {
        return error_with(StatusCode::BAD_REQUEST, "invalid", now);
    };
    match hub.poll(me, Duration::from_secs(wait)).await {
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

    #[test]
    fn event_json_shape() {
        let e = Event::JoinAccepted { ticket: [0xab; 16] };
        let s = serde_json::to_string(&e).unwrap();
        assert_eq!(s, format!("{{\"type\":\"join_accepted\",\"ticket\":\"{}\"}}", "ab".repeat(16)));
        assert_eq!(serde_json::from_str::<Event>(&s).unwrap(), e);
        let e = Event::JoinRequest { id: 3, tag: None };
        assert_eq!(serde_json::to_string(&e).unwrap(), r#"{"type":"join_request","id":3,"tag":null}"#);
    }
}
