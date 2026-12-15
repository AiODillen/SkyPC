//! Presence: who is online, in memory only.
//!
//! `POST /v1/presence {"status": ..., "hidden": bool}` (signed) is a heartbeat. `status` is
//! `"offline"`, `"online"`, `"town"`, `{"dungeon": 0..=255}` or `"joinable"`. An entry lives
//! `presence_ttl_s` (45) seconds after the last heartbeat; `offline` removes it at once.
//! `hidden` ("appear offline") makes the player show as offline to everybody; per-friend hiding
//! is `POST /v1/friends/hide` (see [`crate::friends`]).
//!
//! | Status | `error` | When |
//! | --- | --- | --- |
//! | 400 | `invalid` | body malformed (unknown status, missing or extra field, dungeon above 255) |
//! | 429 | `rate_limited` | the key's bucket (`presence_key_per_min` 12, burst 3) is empty |
//! | 503 | `unavailable` | the table holds `presence_max_entries` live keys |
//!
//! Nothing is written to disk. Presence is only ever read for the accepted, unblocked friends of
//! the asker (the friends list, [`crate::friends::list`]); there is no other route that shows it.
//! When a player goes from not-visible to visible (offline or lapsed to online and not hidden),
//! (at most once per `presence_announce_cooldown_s`, 30) each friend that is online itself, not blocked and not hidden from gets a
//! [`crate::events::Event::FriendOnline`]; heartbeats and status changes do not.
use std::collections::HashMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, PoisonError};

use axum::Json;
use axum::body::Bytes;
use axum::extract::State;
use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use serde::Deserialize;

use crate::auth::{AuthError, AuthedKey, error_response, error_with};
use crate::clock::Clock;
use crate::config::Config;
use crate::events::Event;
use crate::friends::{PresenceView, Status};
use crate::limits::KeyedLimiter;
use crate::server::AppState;

/// Tracked keys in the heartbeat bucket.
const LIMITER_KEYS: usize = 1 << 16;

/// The status a heartbeat reports.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum PresenceStatus {
    /// Gone: removes the entry.
    Offline,
    /// Online, nothing special.
    Online,
    /// In town.
    Town,
    /// In the dungeon with this id.
    Dungeon(u8),
    /// Hosting an open game with a free slot.
    Joinable,
}

impl PresenceStatus {
    fn shown(self) -> Option<Status> {
        match self {
            Self::Offline => None,
            Self::Online => Some(Status::Online),
            Self::Town => Some(Status::InTown),
            Self::Dungeon(d) => Some(Status::InDungeon(u16::from(d))),
            Self::Joinable => Some(Status::Joinable),
        }
    }
}

/// The table is full of live entries.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct TableFull;

struct Entry {
    status: Status,
    hidden: bool,
    seen_ms: u64,
}

/// The in-memory presence table.
pub struct Presence {
    map: Mutex<HashMap<[u8; 32], Entry>>,
    clock: Arc<dyn Clock>,
    ttl_ms: u64,
    max_entries: usize,
    limit: KeyedLimiter<[u8; 32]>,
    announce: KeyedLimiter<[u8; 32]>,
    cooldown_ms: u64,
    /// Keys whose "came online" notice the cooldown held back, with the time it may go out.
    deferred: Mutex<HashMap<[u8; 32], u64>>,
    /// Held-back notices not remembered because the table was full (for the status line).
    deferred_dropped: AtomicU64,
}

impl Presence {
    /// An empty table with the limits of `config`.
    #[must_use]
    pub fn new(config: &Config, clock: Arc<dyn Clock>) -> Self {
        Self {
            map: Mutex::new(HashMap::new()),
            clock,
            ttl_ms: config.presence_ttl_s.saturating_mul(1000),
            max_entries: config.presence_max_entries.max(1),
            limit: KeyedLimiter::new(
                f64::from(config.presence_key_per_min) / 60.0,
                f64::from(config.presence_key_burst),
                LIMITER_KEYS,
            ),
            // One token, refilled over the cooldown: one fan-out per source per cooldown.
            announce: KeyedLimiter::new(1.0 / config.presence_announce_cooldown_s.max(1) as f64, 1.0, LIMITER_KEYS),
            cooldown_ms: config.presence_announce_cooldown_s.saturating_mul(1000),
            deferred: Mutex::new(HashMap::new()),
            deferred_dropped: AtomicU64::new(0),
        }
    }

    fn fresh(&self, e: &Entry, now: u64) -> bool {
        now.saturating_sub(e.seen_ms) < self.ttl_ms
    }

    /// Spend a heartbeat token of `key`.
    #[must_use]
    pub fn allow(&self, key: &[u8; 32], now: u64) -> bool {
        self.limit.allow(key, now, 1.0)
    }

    /// May `key` tell its friends it came online now (once per `presence_announce_cooldown_s`)?
    #[must_use]
    pub fn allow_announce(&self, key: &[u8; 32], now: u64) -> bool {
        self.announce.allow(key, now, 1.0)
    }

    /// Remember that `key`'s notice was held back until `now` plus the cooldown. Bounded by
    /// `presence_max_entries`.
    fn defer_announce(&self, key: [u8; 32], now: u64) {
        let mut d = self.deferred.lock().unwrap_or_else(PoisonError::into_inner);
        if d.len() < self.max_entries || d.contains_key(&key) {
            d.insert(key, now.saturating_add(self.cooldown_ms));
        } else {
            self.deferred_dropped.fetch_add(1, Ordering::Relaxed);
        }
    }

    /// Held-back "came online" notices dropped because the deferred table was full.
    #[must_use]
    pub fn deferred_dropped(&self) -> u64 {
        self.deferred_dropped.load(Ordering::Relaxed)
    }

    /// Keys whose held-back notice is due at `now` and that are still visible (online, not
    /// hidden). Due entries are removed either way.
    pub fn take_due_announces(&self, now: u64) -> Vec<[u8; 32]> {
        let due: Vec<[u8; 32]> = {
            let mut d = self.deferred.lock().unwrap_or_else(PoisonError::into_inner);
            let due: Vec<[u8; 32]> = d.iter().filter(|&(_, &t)| t <= now).map(|(k, _)| *k).collect();
            for k in &due {
                d.remove(k);
            }
            due
        };
        due.into_iter().filter(|k| self.status_of(k).is_some()).collect()
    }

    /// Record a heartbeat. Returns whether the player just became visible (it was offline,
    /// lapsed or hidden before, and is online and not hidden now).
    ///
    /// # Errors
    /// [`TableFull`] for a new key when `presence_max_entries` live keys are held.
    pub fn update(&self, key: [u8; 32], status: PresenceStatus, hidden: bool, now: u64) -> Result<bool, TableFull> {
        let mut m = self.map.lock().unwrap_or_else(PoisonError::into_inner);
        let was_visible = m.get(&key).is_some_and(|e| self.fresh(e, now) && !e.hidden);
        let Some(shown) = status.shown() else {
            m.remove(&key);
            self.deferred.lock().unwrap_or_else(PoisonError::into_inner).remove(&key);
            return Ok(false);
        };
        if !m.contains_key(&key) && m.len() >= self.max_entries {
            let ttl = self.ttl_ms;
            m.retain(|_, e| now.saturating_sub(e.seen_ms) < ttl);
            if m.len() >= self.max_entries {
                return Err(TableFull);
            }
        }
        m.insert(key, Entry { status: shown, hidden, seen_ms: now });
        Ok(!was_visible && !hidden)
    }

    /// Is `key` online (fresh entry), hidden or not? For deciding who hears about a friend.
    #[must_use]
    pub fn is_online(&self, key: &[u8; 32]) -> bool {
        let now = self.clock.now_ms();
        self.map
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .get(key)
            .is_some_and(|e| self.fresh(e, now))
    }

    /// Forget `key` (deleted account).
    pub fn remove(&self, key: &[u8; 32]) {
        self.map.lock().unwrap_or_else(PoisonError::into_inner).remove(key);
        self.deferred.lock().unwrap_or_else(PoisonError::into_inner).remove(key);
    }

    /// Drop lapsed entries. Run periodically ([`crate::sweep::spawn`]).
    pub fn sweep(&self, now: u64) {
        let ttl = self.ttl_ms;
        self.map
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .retain(|_, e| now.saturating_sub(e.seen_ms) < ttl);
        // A held-back notice nobody can send any more (the key lapsed) is forgotten.
        let m = self.map.lock().unwrap_or_else(PoisonError::into_inner);
        self.deferred
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .retain(|k, _| m.contains_key(k));
    }

    /// Entries held (lapsed ones until swept).
    #[must_use]
    pub fn len(&self) -> usize {
        self.map.lock().unwrap_or_else(PoisonError::into_inner).len()
    }

    /// True when no entry is held.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
}

impl PresenceView for Presence {
    /// `None` for a lapsed or hidden player.
    fn status_of(&self, key: &[u8; 32]) -> Option<(Status, u64)> {
        let now = self.clock.now_ms();
        let m = self.map.lock().unwrap_or_else(PoisonError::into_inner);
        let e = m.get(key)?;
        if !self.fresh(e, now) || e.hidden {
            return None;
        }
        Some((e.status, now.saturating_sub(e.seen_ms) / 1000))
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Heartbeat {
    status: PresenceStatus,
    hidden: bool,
}

/// `POST /v1/presence`.
pub async fn update(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    body: Bytes,
) -> Response {
    let now = st.auth().now_ms();
    let table = st.presence_table();
    if !table.allow(&me, now) {
        return error_response(AuthError::Limited, now);
    }
    let Ok(hb) = serde_json::from_slice::<Heartbeat>(&body) else {
        return error_with(StatusCode::BAD_REQUEST, "invalid", now);
    };
    // "Appear offline" turned on (or the player went offline): its queued "came online"
    // notices go from every friend's queue, and one in flight is dropped.
    let was_visible = table.status_of(&me).is_some();
    let visible_now = !hb.hidden && hb.status != PresenceStatus::Offline;
    if was_visible && !visible_now {
        st.hub().purge_source(&me, true);
    }
    match table.update(me, hb.status, hb.hidden, now) {
        Err(TableFull) => return error_with(StatusCode::SERVICE_UNAVAILABLE, "unavailable", now),
        Ok(true) => announce(&st, me, now, false).await,
        Ok(false) => {}
    }
    Json(serde_json::json!({ "ok": true })).into_response()
}

/// Tell the online friends of `me` that it came online (best effort). The announce token is
/// spent only when somebody is there to hear it; when the cooldown holds the notice back it is
/// sent by the periodic sweep once the cooldown ends, if `me` is still visible (`retry` is
/// that second go: it is not held back again).
pub(crate) async fn announce(st: &AppState, me: [u8; 32], now: u64, retry: bool) {
    let table = st.presence_table();
    let hub = st.hub();
    // The store read below may be older than a block, removal or hide that lands while it runs:
    // push_since drops what was purged after this moment.
    let read_at = hub.mark();
    let (tag, friends) = match st.store().call_async(move |db| db.online_targets(me)).await {
        Ok(Ok(Some(t))) => t,
        Ok(Ok(None)) => return,
        // The writer queue was full or the query failed: count it, nothing else.
        Ok(Err(_)) | Err(_) => {
            hub.note_dropped_notice();
            return;
        }
    };
    let listening: Vec<[u8; 32]> = friends.into_iter().filter(|f| table.is_online(f)).collect();
    if listening.is_empty() {
        return;
    }
    if !table.allow_announce(&me, now) {
        if !retry {
            table.defer_announce(me, now);
        }
        return;
    }
    for f in listening {
        hub.push_since(
            f,
            me,
            Event::FriendOnline {
                tag: tag.to_string(),
            },
            read_at,
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::clock::TestClock;

    #[test]
    fn a_full_deferred_table_counts_what_it_drops() {
        let config = Config {
            presence_max_entries: 2,
            ..Config::default()
        };
        let p = Presence::new(&config, Arc::new(TestClock::new(0)));
        for n in 0..5u8 {
            p.defer_announce([n; 32], 0);
        }
        p.defer_announce([0; 32], 1);
        assert_eq!(
            p.deferred_dropped(),
            3,
            "3 of 5 keys did not fit; a refresh of a held key is no drop"
        );
    }
}
