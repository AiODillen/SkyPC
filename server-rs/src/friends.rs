//! Friends and blocks.
//!
//! | Route | Answer |
//! | --- | --- |
//! | `POST /v1/friends/request {tag}` | `200 {"status": "pending" \| "friends"}` |
//! | `POST /v1/friends/accept {tag}` | `200 {"ok": true}` |
//! | `POST /v1/friends/remove {tag}` | `200 {"ok": true}`, always (idempotent; also cancels or declines a request) |
//! | `POST /v1/friends/block {tag}` | `200 {"ok": true}`; removes the friendship and requests both ways |
//! | `POST /v1/friends/unblock {tag}` | `200 {"ok": true}`, always |
//! | `GET /v1/friends` | `[{"tag", "status", "last_seen_s"}]`, accepted friends only |
//! | `GET /v1/friends/requests` | `{"incoming": [tag], "outgoing": [tag]}` |
//!
//! All routes are signed ([`crate::auth::require_signed`]). A tag is `Name#1234`; one that
//! cannot be parsed is `400 invalid`.
//!
//! # Generic answers
//!
//! `request`, `accept` and `block` answer `404 not_found` for an unknown tag, your own tag, a
//! tag blocked in either direction, an accept without an open request, and a request to
//! someone whose inbox is full, so the answer says nothing about whether a tag exists or who
//! blocked whom. `remove` and `unblock` never answer anything but `200`. Statuses that only
//! describe the caller's own state may differ:
//!
//! | Status | `error` | When |
//! | --- | --- | --- |
//! | 400 | `invalid` | body or tag malformed |
//! | 404 | `not_found` | see above |
//! | 409 | `limit` | the caller's own friends (200), requests sent (50) or blocks are full |
//! | 429 | `too_soon` | the key is younger than `new_key_wait_s` (request only) |
//! | 429 | `rate_limited` | per-key bucket, then per-address bucket (request only) |
//! | 503 | `unavailable` | store busy |
//!
//! # Rules
//!
//! - A friendship is one row `(a, b)` with `a < b`; both sides see it at once.
//! - A request is only visible to its sender and target. If the target already asked the
//!   sender, the new request makes them friends. Requests older than
//!   `friend_request_ttl_days` (30) are dead (never accepted or counted) and removed by
//!   [`crate::Store::sweep_async`].
//! - Accepting is not held back by the new-key wait; only sending a request is.
//! - A block removes the friendship and both requests and hides each from the other: friends
//!   lists and request lists skip blocked keys even if an old row survived. Presence status is
//!   only ever looked up for friends that pass that filter.
//! - Limits per key come first (the bucket in `friend_req_key_*`), then the looser
//!   per-address bucket (`friend_req_addr_*`).
use std::net::SocketAddr;

use axum::Json;
use axum::body::Bytes;
use axum::extract::{ConnectInfo, State};
use axum::http::{HeaderMap, StatusCode};
use axum::response::{IntoResponse, Response};
use serde::{Deserialize, Serialize};

use crate::auth::{AuthError, AuthedKey, error_response, error_with};
use crate::config::Config;
use crate::limits::KeyedLimiter;
use crate::server::AppState;
use crate::store::{FriendError, RequestOutcome};

/// Longest tag string accepted, bytes.
const MAX_TAG_LEN: usize = 64;
/// Tracked keys and addresses in the friend-request buckets.
const LIMITER_KEYS: usize = 1 << 16;

/// What a friend is doing, as reported by the presence heartbeat (Task 6).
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

/// The friend-request buckets: per key first, then per address.
pub struct FriendLimits {
    by_key: KeyedLimiter<[u8; 32]>,
    by_addr: KeyedLimiter<std::net::IpAddr>,
}

impl FriendLimits {
    /// Buckets from the config.
    #[must_use]
    pub fn new(c: &Config) -> Self {
        Self {
            by_key: KeyedLimiter::new(
                f64::from(c.friend_req_key_per_min) / 60.0,
                f64::from(c.friend_req_key_burst),
                LIMITER_KEYS,
            ),
            by_addr: KeyedLimiter::new(
                f64::from(c.friend_req_addr_per_min) / 60.0,
                f64::from(c.friend_req_addr_burst),
                LIMITER_KEYS,
            ),
        }
    }

    /// Take a token from the key's bucket, then from the address's.
    fn check(&self, key: &[u8; 32], addr: std::net::IpAddr, now: u64) -> bool {
        self.by_key.allow(key, now, 1.0) && self.by_addr.allow(&addr, now, 1.0)
    }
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
fn parse_tag(s: &str) -> Option<(&str, u16)> {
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
    let Some(addr) = auth.client_addr(&headers, Some(peer.ip())) else {
        return error_response(AuthError::Limited, now);
    };
    if !st.friend_limits().check(&me, addr, now) {
        return error_response(AuthError::Limited, now);
    }
    match st
        .store()
        .call_async(move |db| db.friend_request(me, &name, number, now))
        .await
    {
        Ok(Ok(RequestOutcome::Pending)) => Json(serde_json::json!({ "status": "pending" })).into_response(),
        Ok(Ok(RequestOutcome::Friends)) => Json(serde_json::json!({ "status": "friends" })).into_response(),
        Ok(Err(e)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `POST /v1/friends/accept {tag}`.
pub async fn accept(State(st): State<AppState>, AuthedKey(me): AuthedKey, body: Bytes) -> Response {
    let now = st.auth().now_ms();
    let (name, number) = match parse_body(&body, now) {
        Ok(t) => t,
        Err(r) => return r,
    };
    match st
        .store()
        .call_async(move |db| db.friend_accept(me, &name, number, now))
        .await
    {
        Ok(Ok(())) => ok(),
        Ok(Err(e)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `POST /v1/friends/remove {tag}`.
pub async fn remove(State(st): State<AppState>, AuthedKey(me): AuthedKey, body: Bytes) -> Response {
    let now = st.auth().now_ms();
    let (name, number) = match parse_body(&body, now) {
        Ok(t) => t,
        Err(r) => return r,
    };
    match st
        .store()
        .call_async(move |db| db.friend_remove(me, &name, number))
        .await
    {
        Ok(Ok(())) => ok(),
        Ok(Err(e)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `POST /v1/friends/block {tag}`.
pub async fn block(State(st): State<AppState>, AuthedKey(me): AuthedKey, body: Bytes) -> Response {
    let now = st.auth().now_ms();
    let (name, number) = match parse_body(&body, now) {
        Ok(t) => t,
        Err(r) => return r,
    };
    match st
        .store()
        .call_async(move |db| db.friend_block(me, &name, number, now))
        .await
    {
        Ok(Ok(())) => ok(),
        Ok(Err(e)) => failure(e, now),
        Err(_) => unavailable(now),
    }
}

/// `POST /v1/friends/unblock {tag}`.
pub async fn unblock(State(st): State<AppState>, AuthedKey(me): AuthedKey, body: Bytes) -> Response {
    let now = st.auth().now_ms();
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

/// `GET /v1/friends`: accepted friends (never anyone blocked either way) with their presence.
pub async fn list(State(st): State<AppState>, AuthedKey(me): AuthedKey) -> Response {
    let now = st.auth().now_ms();
    match st.store().call_async(move |db| db.friends_of(me)).await {
        Ok(Ok(friends)) => {
            let out: Vec<FriendEntry> = friends
                .into_iter()
                .map(|(key, tag)| {
                    let (status, last_seen_s, dungeon) = match st.presence().status_of(&key) {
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
    match st.store().call_async(move |db| db.requests_of(me, now)).await {
        Ok(Ok((incoming, outgoing))) => {
            let s = |v: Vec<crate::tags::Tag>| v.iter().map(ToString::to_string).collect::<Vec<_>>();
            Json(serde_json::json!({ "incoming": s(incoming), "outgoing": s(outgoing) })).into_response()
        }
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
