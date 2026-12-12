//! Friends and blocks.
//!
//! | Route | Answer |
//! | --- | --- |
//! | `POST /v1/friends/request {tag}` | `200 {"status": "pending" \| "friends"}` |
//! | `POST /v1/friends/accept {tag}` | `200 {"ok": true}` |
//! | `POST /v1/friends/remove {tag}` | `200 {"ok": true}`, always (idempotent; also cancels or declines a request) |
//! | `POST /v1/friends/block {tag}` | `200 {"ok": true}`; removes the friendship and requests both ways |
//! | `POST /v1/friends/unblock {tag}` | `200 {"ok": true}`, always |
//! | `POST /v1/friends/requests/clear` | `200 {"cleared": n}`: drops all open requests to the caller, free of block slots |
//! | `POST /v1/friends/hide {tag, hidden}` | `200 {"ok": true}`; appear offline to that friend only (`404 not_found` unless an unblocked friend; `hidden: false` is always `200`) |
//! | `GET /v1/friends` | `[{"tag", "status", "last_seen_s"}]`, accepted friends only (a banned friend stays listed as `offline`; decision recorded in the RUNBOOK) |
//! | `GET /v1/friends/requests` | `{"incoming": [tag], "outgoing": [tag]}` |
//!
//! All routes are signed ([`crate::auth::require_signed`]). A tag is `Name#1234`; one that
//! cannot be parsed is `400 invalid`.
//!
//! # Generic answers
//!
//! `request` and `accept` answer `404 not_found` for an unknown tag, your own tag, a banned key,
//! a tag blocked in either direction, an accept without an open request, a sender on cooldown
//! and a target whose inbox or daily intake is full, so the answer says nothing about whether
//! a tag exists, who blocked whom or what state the target is in. `remove`, `unblock` and
//! `block` answer `200` for any tag, known or not (`block` answers `409 limit` for every tag
//! that is not yet blocked once the block list is full, known or not). Statuses that only
//! describe the caller's own state may differ:
//!
//! | Status | `error` | When |
//! | --- | --- | --- |
//! | 400 | `invalid` | body or tag malformed |
//! | 404 | `not_found` | see above |
//! | 409 | `limit` | the caller's own friends (200), requests sent (50) or blocks are full |
//! | 429 | `too_soon` | the key is younger than `new_key_wait_s` (request only) |
//! | 429 | `rate_limited` | writes: per-address bucket, then the key's (`friend_req_*` for request, `friend_write_*` for the rest); reads: the key's (`friend_read_*`) |
//! | 503 | `unavailable` | store busy |
//!
//! # Rules
//!
//! - A friendship is one row `(a, b)` with `a < b`; both sides see it at once.
//! - A request is only visible to its sender and target. If the target already asked the
//!   sender, the new request makes them friends. Requests older than
//!   `friend_request_ttl_days` (30) are dead (never accepted or counted) and removed by
//!   [`crate::Store::sweep_async`].
//! - A declined or removed request, a block and `requests/clear` start a cooldown
//!   (`friend_cooldown_days`, 30): that sender cannot ask that target again. A target takes at
//!   most `friend_requests_per_target_per_day` (20) new requests per UTC day, so an attacker
//!   cannot keep an inbox full; `requests/clear` empties it in one call.
//! - Accepting is not held back by the new-key wait; only sending a request is.
//! - A block removes the friendship and both requests and hides each from the other: friends
//!   lists and request lists skip blocked keys even if an old row survived. Presence status is
//!   only ever looked up for friends that pass that filter.
//! - Writes take the loose per-address bucket first (`friend_req_addr_*`), and the key's bucket
//!   only if the address passed, so rejected addresses do not burn key tokens.
use std::net::SocketAddr;

use axum::Json;
use axum::body::Bytes;
use axum::extract::{ConnectInfo, State};
use axum::http::{HeaderMap, StatusCode};
use axum::response::{IntoResponse, Response};
use serde::{Deserialize, Serialize};

use crate::auth::{AuthError, BanCheck, AuthedKey, error_response, error_with};
use crate::config::Config;
use crate::limits::KeyedLimiter;
use crate::server::AppState;
use crate::events::Event;
use crate::store::{FriendError, RequestOutcome};

/// Longest tag string accepted, bytes.
const MAX_TAG_LEN: usize = 64;
/// Tracked keys and addresses in the friend-request buckets.
const LIMITER_KEYS: usize = 1 << 16;

/// What a friend is doing, as reported by the presence heartbeat ([`crate::presence`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Status {
    /// Online, nothing special.
    Online,
    /// In town.
    InTown,
    /// In a dungeon (the number is the dungeon id).
    InDungeon(u16),
    /// Hosting an open game with a free slot.
    Joinable,
}

/// Read access to the in-memory presence table.
pub trait PresenceView: Send + Sync {
    /// Status and seconds since the last heartbeat, or `None` for a key that is offline.
    /// Only ever asked for accepted, unblocked friends of the viewer.
    fn status_of(&self, key: &[u8; 32]) -> Option<(Status, u64)>;
}

/// No presence yet: everybody is offline.
#[derive(Debug, Default, Clone, Copy)]
pub struct NoPresence;

impl PresenceView for NoPresence {
    fn status_of(&self, _key: &[u8; 32]) -> Option<(Status, u64)> {
        None
    }
}

/// The friend buckets. Writes: the address bucket first, then the key's (so a rejected address
/// does not burn key tokens). Reads: the key's bucket only (the address is already limited by
/// [`crate::Auth`], and polling friends behind one shared address must not starve each other).
pub struct FriendLimits {
    request_by_key: KeyedLimiter<[u8; 32]>,
    write_by_key: KeyedLimiter<[u8; 32]>,
    read_by_key: KeyedLimiter<[u8; 32]>,
    by_addr: KeyedLimiter<std::net::IpAddr>,
}

impl FriendLimits {
    /// Buckets from the config.
    #[must_use]
    pub fn new(c: &Config) -> Self {
        fn keyed<K: std::hash::Hash + Eq + Clone>(per_min: u32, burst: u32) -> KeyedLimiter<K> {
            KeyedLimiter::new(f64::from(per_min) / 60.0, f64::from(burst), LIMITER_KEYS)
        }
        Self {
            request_by_key: keyed(c.friend_req_key_per_min, c.friend_req_key_burst),
            write_by_key: keyed(c.friend_write_per_min, c.friend_write_burst),
            read_by_key: keyed(c.friend_read_per_min, c.friend_read_burst),
            by_addr: keyed(c.friend_req_addr_per_min, c.friend_req_addr_burst),
        }
    }

    fn request(&self, key: &[u8; 32], addr: std::net::IpAddr, now: u64) -> bool {
        self.by_addr.allow(&addr, now, 1.0) && self.request_by_key.allow(key, now, 1.0)
    }

    fn write(&self, key: &[u8; 32], addr: std::net::IpAddr, now: u64) -> bool {
        self.by_addr.allow(&addr, now, 1.0) && self.write_by_key.allow(key, now, 1.0)
    }

    fn read(&self, key: &[u8; 32], now: u64) -> bool {
        self.read_by_key.allow(key, now, 1.0)
    }
}

/// Which bucket a route takes from.
#[derive(Clone, Copy)]
enum Gate {
    Request,
    Write,
}

/// The rate limits of a friend write; `Err` is the `429` to send.
fn gate(st: &AppState, me: &[u8; 32], peer: SocketAddr, headers: &HeaderMap, now: u64, kind: Gate) -> Result<(), Response> {
    let limited = || error_response(AuthError::Limited, now);
    let addr = st
        .auth()
        .client_addr(headers, Some(peer.ip()))
        .ok_or_else(limited)?;
    let l = st.friend_limits();
    let ok = match kind {
        Gate::Request => l.request(me, addr, now),
        Gate::Write => l.write(me, addr, now),
    };
    if ok { Ok(()) } else { Err(limited()) }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct TagBody {
    tag: String,
}

#[derive(Serialize)]
struct FriendEntry {
    tag: String,
    status: &'static str,
    last_seen_s: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    dungeon: Option<u16>,
}

/// Split `Name#1234` into the name and the number.
pub(crate) fn parse_tag(s: &str) -> Option<(&str, u16)> {
    if s.len() > MAX_TAG_LEN {
        return None;
    }
    let (name, num) = s.rsplit_once('#')?;
    if name.is_empty() || num.len() != 4 || !num.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    Some((name, num.parse().ok()?))
}

fn parse_body(body: &[u8], now: u64) -> Result<(String, u16), Response> {
    let invalid = || error_with(StatusCode::BAD_REQUEST, "invalid", now);
    let b = serde_json::from_slice::<TagBody>(body).map_err(|_| invalid())?;
    let (name, number) = parse_tag(&b.tag).ok_or_else(invalid)?;
    Ok((name.to_string(), number))
}

fn failure(e: FriendError, now: u64) -> Response {
    match e {
        FriendError::NotFound => error_with(StatusCode::NOT_FOUND, "not_found", now),
        FriendError::TooNew => error_with(StatusCode::TOO_MANY_REQUESTS, "too_soon", now),
        FriendError::Limit => error_with(StatusCode::CONFLICT, "limit", now),
        FriendError::Unavailable => error_with(StatusCode::SERVICE_UNAVAILABLE, "unavailable", now),
    }
}

fn unavailable(now: u64) -> Response {
    failure(FriendError::Unavailable, now)
}

/// A relationship with `other` ended: neither side may keep news about the other.
fn purge_both(st: &AppState, me: &[u8; 32], other: Option<[u8; 32]>) {
    if let Some(o) = other {
        st.hub().purge_from(&o, me);
        st.hub().purge_from(me, &o);
    }
}

fn ok() -> Response {
    Json(serde_json::json!({ "ok": true })).into_response()
}

/// `POST /v1/friends/request {tag}`.
pub async fn request(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    body: Bytes,
) -> Response {
    let auth = st.auth();
    let now = auth.now_ms();
    let (name, number) = match parse_body(&body, now) {
        Ok(t) => t,
        Err(r) => return r,
    };
    if let Err(r) = gate(&st, &me, peer, &headers, now, Gate::Request) {
        return r;
    }
    let done = st
        .store()
        .call_async(move |db| {
            let r = db.friend_request(me, &name, number, now);
            let peer = if r.is_ok() { db.event_peer(me, &name, number).ok().flatten() } else { None };
            (r, peer)
        })
        .await;
    match done {
        Ok((Ok(outcome), peer)) => {
            // Only a change is news: repeats must not refill the target's queue.
            if let Some((to, mine)) = peer {
                let tag = mine.to_string();
                match outcome {
                    RequestOutcome::Created => st.hub().push_from(to, Some(me), Event::FriendRequest { tag }),
                    RequestOutcome::BecameFriends => st.hub().push_from(to, Some(me), Event::FriendAccepted { tag }),
                    RequestOutcome::AlreadyPending | RequestOutcome::AlreadyFriends => {}
                }
            }
            let word = match outcome {
                RequestOutcome::Created | RequestOutcome::AlreadyPending => "pending",
                RequestOutcome::BecameFriends | RequestOutcome::AlreadyFriends => "friends",
            };
            Json(serde_json::json!({ "status": word })).into_response()
        }
        Ok((Err(e), _)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `POST /v1/friends/accept {tag}`.
pub async fn accept(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    body: Bytes,
) -> Response {
    let now = st.auth().now_ms();
    if let Err(r) = gate(&st, &me, peer, &headers, now, Gate::Write) {
        return r;
    }
    let (name, number) = match parse_body(&body, now) {
        Ok(t) => t,
        Err(r) => return r,
    };
    let done = st
        .store()
        .call_async(move |db| {
            let r = db.friend_accept(me, &name, number, now);
            let peer = if r.is_ok() { db.event_peer(me, &name, number).ok().flatten() } else { None };
            (r, peer)
        })
        .await;
    match done {
        Ok((Ok(()), peer)) => {
            if let Some((to, mine)) = peer {
                st.hub().push_from(to, Some(me), Event::FriendAccepted { tag: mine.to_string() });
            }
            ok()
        }
        Ok((Err(e), _)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `POST /v1/friends/remove {tag}`.
pub async fn remove(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    body: Bytes,
) -> Response {
    let now = st.auth().now_ms();
    if let Err(r) = gate(&st, &me, peer, &headers, now, Gate::Write) {
        return r;
    }
    let (name, number) = match parse_body(&body, now) {
        Ok(t) => t,
        Err(r) => return r,
    };
    let done = st
        .store()
        .call_async(move |db| {
            let other = db.key_of_tag(&name, number).ok().flatten();
            (db.friend_remove(me, &name, number, now), other)
        })
        .await;
    match done {
        Ok((Ok(()), other)) => {
            purge_both(&st, &me, other);
            ok()
        }
        Ok((Err(e), _)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `POST /v1/friends/block {tag}`.
pub async fn block(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    body: Bytes,
) -> Response {
    let now = st.auth().now_ms();
    if let Err(r) = gate(&st, &me, peer, &headers, now, Gate::Write) {
        return r;
    }
    let (name, number) = match parse_body(&body, now) {
        Ok(t) => t,
        Err(r) => return r,
    };
    let done = st
        .store()
        .call_async(move |db| {
            let other = db.key_of_tag(&name, number).ok().flatten();
            (db.friend_block(me, &name, number, now), other)
        })
        .await;
    match done {
        Ok((Ok(()), other)) => {
            purge_both(&st, &me, other);
            // Join requests between them end, and they no longer share a room.
            if let Some(o) = other {
                st.finder().on_block(&me, &o, now);
            }
            ok()
        }
        Ok((Err(e), _)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `POST /v1/friends/unblock {tag}`.
pub async fn unblock(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    body: Bytes,
) -> Response {
    let now = st.auth().now_ms();
    if let Err(r) = gate(&st, &me, peer, &headers, now, Gate::Write) {
        return r;
    }
    let (name, number) = match parse_body(&body, now) {
        Ok(t) => t,
        Err(r) => return r,
    };
    match st
        .store()
        .call_async(move |db| db.friend_unblock(me, &name, number))
        .await
    {
        Ok(Ok(())) => ok(),
        Ok(Err(e)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct HideBody {
    tag: String,
    hidden: bool,
}

/// `POST /v1/friends/hide {tag, hidden}`: appear offline to that friend only (`hidden: true`),
/// or show yourself to it again. Hiding needs an accepted, unblocked friend (`404 not_found`
/// otherwise); showing again is always `200`. The setting is forgotten when the friendship ends.
pub async fn hide(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    body: Bytes,
) -> Response {
    let now = st.auth().now_ms();
    if let Err(r) = gate(&st, &me, peer, &headers, now, Gate::Write) {
        return r;
    }
    let invalid = || error_with(StatusCode::BAD_REQUEST, "invalid", now);
    let Ok(b) = serde_json::from_slice::<HideBody>(&body) else { return invalid() };
    let Some((name, number)) = parse_tag(&b.tag) else { return invalid() };
    let name = name.to_string();
    let done = st
        .store()
        .call_async(move |db| {
            let other = db.key_of_tag(&name, number).ok().flatten();
            (db.friend_hide(me, &name, number, b.hidden), other)
        })
        .await;
    match done {
        Ok((Ok(()), other)) => {
            // Hiding from a friend: what it was told about me already must not outlive that.
            if let (true, Some(o)) = (b.hidden, other) {
                st.hub().purge_from(&o, &me);
            }
            ok()
        }
        Ok((Err(e), _)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `GET /v1/friends`: accepted friends (never anyone blocked either way) with their presence.
pub async fn list(State(st): State<AppState>, AuthedKey(me): AuthedKey) -> Response {
    let now = st.auth().now_ms();
    if !st.friend_limits().read(&me, now) {
        return error_response(AuthError::Limited, now);
    }
    let cache = st.store().cache();
    let both = st
        .store()
        .call_async(move |db| db.friends_of(me).and_then(|f| Ok((f, db.hidden_from(me)?))))
        .await;
    match both {
        Ok(Ok((friends, hidden_from_me))) => {
            let out: Vec<FriendEntry> = friends
                .into_iter()
                .map(|(key, tag)| {
                    // A banned key never shows as online.
                    // Nor does a friend that hides from the asker (the global "appear offline"
                    // flag is applied by the presence table itself).
                    let seen = if cache.banned(&key) || hidden_from_me.contains(&key) {
                        None
                    } else {
                        st.presence().status_of(&key)
                    };
                    let (status, last_seen_s, dungeon) = match seen {
                        None => ("offline", None, None),
                        Some((s, secs)) => {
                            let (name, dungeon) = match s {
                                Status::Online => ("online", None),
                                Status::InTown => ("in_town", None),
                                Status::InDungeon(d) => ("in_dungeon", Some(d)),
                                Status::Joinable => ("joinable", None),
                            };
                            (name, Some(secs), dungeon)
                        }
                    };
                    FriendEntry { tag: tag.to_string(), status, last_seen_s, dungeon }
                })
                .collect();
            Json(out).into_response()
        }
        Ok(Err(e)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `GET /v1/friends/requests`: open requests to and from the caller.
pub async fn requests(State(st): State<AppState>, AuthedKey(me): AuthedKey) -> Response {
    let now = st.auth().now_ms();
    if !st.friend_limits().read(&me, now) {
        return error_response(AuthError::Limited, now);
    }
    match st.store().call_async(move |db| db.requests_of(me, now)).await {
        Ok(Ok((incoming, outgoing))) => {
            let s = |v: Vec<crate::tags::Tag>| v.iter().map(ToString::to_string).collect::<Vec<_>>();
            Json(serde_json::json!({ "incoming": s(incoming), "outgoing": s(outgoing) })).into_response()
        }
        Ok(Err(e)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `POST /v1/friends/requests/clear` (body ignored): drops every open request to the caller and
/// starts a cooldown for each sender. `200 {"cleared": n}`.
pub async fn clear_requests(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
) -> Response {
    let now = st.auth().now_ms();
    if let Err(r) = gate(&st, &me, peer, &headers, now, Gate::Write) {
        return r;
    }
    match st
        .store()
        .call_async(move |db| db.friend_clear_requests(me, now))
        .await
    {
        Ok(Ok(n)) => Json(serde_json::json!({ "cleared": n })).into_response(),
        Ok(Err(e)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parse_tag_splits_at_the_last_hash() {
        assert_eq!(parse_tag("Ash#1234"), Some(("Ash", 1234)));
        assert_eq!(parse_tag("A b.c#9999"), Some(("A b.c", 9999)));
        for bad in ["", "#", "Ash", "Ash#", "Ash#123", "Ash#12345", "Ash#12a4", "#1234", "Ash#+123", "Ash#-123"] {
            assert_eq!(parse_tag(bad), None, "{bad:?}");
        }
        assert_eq!(parse_tag(&format!("{}#1234", "x".repeat(64))), None);
    }
}
