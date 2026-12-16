//! Registration: stateless proof-of-work challenge, `POST /v1/register`, rename and delete.
//!
//! # Challenge and proof of work
//!
//! `GET /v1/register/challenge` answers `{"server_ms", "difficulty", "mac"}`, where `mac` is
//! HMAC-SHA-256 (hex) with a secret made at process start (in memory only) over
//! `"SKYPC-CHAL\0" || 0x01 || u64be(server_ms) || u8(difficulty)`. Nothing is stored per
//! challenge. A challenge is valid for `pow_challenge_ttl_s` (5 minutes) and only in the process
//! that made it.
//!
//! The proof is a `u64` `pow` such that `SHA-256(mac (32 bytes) || public key (32 bytes) ||
//! u64be(pow))` starts with `difficulty` zero bits: it covers the challenge and the key, so it
//! cannot be precomputed (the challenge expires) or reused for another key. The difficulty is
//! `pow_base_difficulty` while successful registrations plus attempts with a valid proof that the
//! network tiers or the global bucket refused (pressure) stay at or below
//! `pow_rate_threshold_per_min`, plus one bit per doubling above it, up to
//! `pow_max_difficulty` (28 by default: about 2^28 SHA-256 per registration, see the RUNBOOK). A challenge whose difficulty is more than 2 bits below the current one
//! is refused (so a stock of cheap challenges fetched before a rise cannot be spent during it).
//! It is a speed bump, not a wall: the 30-minute new-key wait is the real brake.
//!
//! # `POST /v1/register`
//!
//! Signed by the key being registered (the signature headers of [`crate::auth`]; proof of
//! possession). Body (JSON, unknown fields refused):
//! `{"public_key": hex32, "name": str, "region": "eu"|"us"|"jp", "challenge": {..}, "pow": u64}`.
//! Order: per-address buckets ([`Auth::gate_register_addr`]), body size, parse, challenge and
//! proof, name (charset and deny list: probing it costs a proof), then the /24 and /16 tiers and
//! the global registration and verify buckets
//! ([`Auth::gate_register_global`], so junk without a valid proof never takes a global token),
//! signature and nonce ([`Auth::verify_register`]), ban, store. Success:
//! `200 {"tag": "Name#1234", "name", "number"}`.
//!
//! # Errors (generic, `{"error", "server_ms"}` plus `X-Server-Time`)
//!
//! | Status | `error` | When |
//! | --- | --- | --- |
//! | 400 | `invalid` | body not parseable |
//! | 400 | `invalid_name` | name refused by [`normalise_name`] |
//! | 403 | `pow` | challenge forged, expired or from another process, or wrong proof: fetch a new challenge |
//! | 401 | `unauthorized` / `clock` | signature, key id, replay, ban / timestamp |
//! | 409 | `name_full` | every number of the name is taken or quarantined |
//! | 409 | `conflict` | key already has a tag, or its key id is taken |
//! | 409 | `name_taken` | rename: the new name with this number is taken |
//! | 429 | `rate_limited` / `too_soon` | buckets, or the name got `name_new_owners_per_hour` new owners in the last hour / rename within 30 days |
//! | 503 | `unavailable` | store busy, or `keys_max` keys are registered |
use std::net::SocketAddr;
use std::sync::{Mutex, PoisonError};

use axum::Json;
use axum::body::{Bytes, to_bytes};
use axum::extract::{ConnectInfo, OriginalUri, Request, State};
use axum::http::{StatusCode, header};
use axum::response::{IntoResponse, Response};
use hmac::{Hmac, KeyInit, Mac};
use rand::Rng;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

use crate::auth::{Auth, AuthError, AuthedKey, error_response, error_with, hex_array};
use crate::config::{Config, ConfigError};
use crate::server::AppState;
use crate::tags::{Region, RenameError, TagError, normalise_name};

type HmacSha256 = Hmac<Sha256>;

/// Domain prefix of the challenge MAC.
const CHAL_DOMAIN: &[u8] = b"SKYPC-CHAL\0";
const CHAL_VERSION: u8 = 1;
const MINUTE_MS: u64 = 60_000;
/// A challenge may be at most this many bits easier than the current difficulty.
const STALE_BITS: u8 = 2;

/// A registration challenge as sent to and returned by the client.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Challenge {
    /// Server time when the challenge was made, ms.
    pub server_ms: u64,
    /// Leading zero bits the proof needs.
    pub difficulty: u8,
    /// HMAC over the two fields above (64 lowercase hex chars).
    pub mac: String,
}

impl Challenge {
    /// The MAC as bytes, if it is well-formed hex.
    #[must_use]
    pub fn mac_bytes(&self) -> Option<[u8; 32]> {
        hex_array(&self.mac)
    }
}

/// True if SHA-256(mac || public key || u64be(nonce)) starts with `difficulty` zero bits.
#[must_use]
pub fn pow_ok(mac: &[u8; 32], public_key: &[u8; 32], nonce: u64, difficulty: u8) -> bool {
    let mut h = Sha256::new();
    h.update(mac);
    h.update(public_key);
    h.update(nonce.to_be_bytes());
    leading_zero_bits(&h.finalize()) >= u32::from(difficulty)
}

fn leading_zero_bits(d: &[u8]) -> u32 {
    let mut n = 0;
    for b in d {
        if *b == 0 {
            n += 8;
        } else {
            return n + b.leading_zeros();
        }
    }
    n
}

/// Find a proof for `ch` and `public_key` (tests and tools; the client does this in C++).
/// Returns 0 for a malformed MAC.
#[must_use]
pub fn solve_pow(ch: &Challenge, public_key: &[u8; 32]) -> u64 {
    solve_pow_from(ch, public_key, 0)
}

/// As [`solve_pow`], trying nonces from `start` upwards.
#[must_use]
pub fn solve_pow_from(ch: &Challenge, public_key: &[u8; 32], start: u64) -> u64 {
    let Some(mac) = ch.mac_bytes() else { return 0 };
    let mut n = start;
    while !pow_ok(&mac, public_key, n, ch.difficulty) && n < u64::MAX {
        n += 1;
    }
    n
}

/// Successful registrations in the current and the previous minute (sliding estimate).
#[derive(Debug, Default)]
struct RateWindow {
    minute: u64,
    cur: u32,
    prev: u32,
}

impl RateWindow {
    fn roll(&mut self, now: u64) {
        let m = now / MINUTE_MS;
        if m == self.minute {
            return;
        }
        self.prev = if m == self.minute.saturating_add(1) { self.cur } else { 0 };
        self.cur = 0;
        self.minute = m;
    }

    fn estimate(&mut self, now: u64) -> f64 {
        self.roll(now);
        let frac = (now % MINUTE_MS) as f64 / MINUTE_MS as f64;
        f64::from(self.prev) * (1.0 - frac) + f64::from(self.cur)
    }
}

/// Challenge secret, difficulty policy and the registration rate.
pub struct Registrar {
    secret: [u8; 32],
    base: u8,
    max: u8,
    threshold: f64,
    ttl_ms: u64,
    rate: Mutex<RateWindow>,
}

impl Registrar {
    /// A registrar with a fresh secret from the OS generator.
    ///
    /// # Errors
    /// [`ConfigError`] if the config is invalid.
    pub fn new(config: &Config) -> Result<Self, ConfigError> {
        config.validate()?;
        let bits = |v: u32| u8::try_from(v).map_err(|_| ConfigError("pow difficulty out of range".into()));
        let mut secret = [0u8; 32];
        rand::rng().fill_bytes(&mut secret);
        Ok(Self {
            secret,
            base: bits(config.pow_base_difficulty)?,
            max: bits(config.pow_max_difficulty)?,
            threshold: f64::from(config.pow_rate_threshold_per_min),
            ttl_ms: config.pow_challenge_ttl_s.saturating_mul(1000),
            rate: Mutex::new(RateWindow::default()),
        })
    }

    /// The difficulty a challenge made at `now` gets.
    #[must_use]
    pub fn difficulty(&self, now: u64) -> u8 {
        let est = self
            .rate
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .estimate(now);
        let mut extra: u8 = 0;
        let mut limit = self.threshold;
        while est > limit && self.base.saturating_add(extra) < self.max {
            extra += 1;
            limit *= 2.0;
        }
        self.base.saturating_add(extra).min(self.max)
    }

    /// Count a successful registration (raises the difficulty under load).
    pub fn record_success(&self, now: u64) {
        let mut r = self.rate.lock().unwrap_or_else(PoisonError::into_inner);
        r.roll(now);
        r.cur = r.cur.saturating_add(1);
    }

    /// Count an attempt with a valid proof of work that the network tiers or the global
    /// registration bucket refused: pressure raises the difficulty as a success does, so a flood
    /// that keeps the bucket empty pays more per attempt (up to `pow_max_difficulty`). Junk
    /// without a valid proof never gets here.
    pub fn record_pressure(&self, now: u64) {
        self.record_success(now);
    }

    fn mac(&self, server_ms: u64, difficulty: u8) -> Option<HmacSha256> {
        let mut m = <HmacSha256 as KeyInit>::new_from_slice(&self.secret).ok()?;
        m.update(CHAL_DOMAIN);
        m.update(&[CHAL_VERSION]);
        m.update(&server_ms.to_be_bytes());
        m.update(&[difficulty]);
        Some(m)
    }

    /// A new challenge at `now`.
    #[must_use]
    pub fn challenge(&self, now: u64) -> Option<Challenge> {
        let difficulty = self.difficulty(now);
        let tag: [u8; 32] = self.mac(now, difficulty)?.finalize().into_bytes().into();
        Some(Challenge { server_ms: now, difficulty, mac: hex(&tag) })
    }

    /// True if `ch` was made by this process less than the TTL ago and `pow` solves it for
    /// `public_key`. The MAC is compared in constant time.
    #[must_use]
    pub fn check(&self, ch: &Challenge, public_key: &[u8; 32], pow: u64, now: u64) -> bool {
        let Some(given) = ch.mac_bytes() else { return false };
        let Some(m) = self.mac(ch.server_ms, ch.difficulty) else { return false };
        if m.verify_slice(&given).is_err() {
            return false;
        }
        if ch.server_ms > now || now - ch.server_ms > self.ttl_ms {
            return false;
        }
        if ch.difficulty.saturating_add(STALE_BITS) < self.difficulty(now) {
            return false;
        }
        pow_ok(&given, public_key, pow, ch.difficulty)
    }
}

fn hex(b: &[u8]) -> String {
    use std::fmt::Write;
    b.iter().fold(String::with_capacity(b.len() * 2), |mut s, x| {
        let _ = write!(s, "{x:02x}");
        s
    })
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct RegisterBody {
    public_key: String,
    name: String,
    region: Region,
    challenge: Challenge,
    pow: u64,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct RenameBody {
    display_name: String,
    region: Region,
}

/// The normalised name if it is allowed for the region and passes the deny list.
fn checked_name(st: &AppState, raw: &str, region: Region) -> Option<String> {
    let name = normalise_name(raw, region).ok()?;
    st.name_filter().allows(&name).then_some(name)
}

fn peer(req: &Request) -> Option<std::net::IpAddr> {
    req.extensions()
        .get::<ConnectInfo<SocketAddr>>()
        .map(|c| c.0.ip())
}

/// `GET /v1/register/challenge`.
pub async fn challenge(State(st): State<AppState>, req: Request) -> Response {
    let auth = st.auth();
    let now = auth.now_ms();
    let Some(addr) = auth.client_addr(req.headers(), peer(&req)) else {
        return error_response(AuthError::Limited, now);
    };
    if let Err(e) = auth.address_limit(addr) {
        return error_response(e, now);
    }
    match st.registrar().challenge(now) {
        Some(c) => Json(c).into_response(),
        None => error_with(StatusCode::SERVICE_UNAVAILABLE, "unavailable", now),
    }
}

/// `POST /v1/register`.
pub async fn register(State(st): State<AppState>, req: Request) -> Response {
    let auth = st.auth();
    let now = auth.now_ms();
    let Some(addr) = auth.client_addr(req.headers(), peer(&req)) else {
        return error_response(AuthError::Limited, now);
    };
    let addr_gate = match auth.gate_register_addr(addr) {
        Ok(g) => g,
        Err(e) => return error_response(e, now),
    };
    let pq = req
        .extensions()
        .get::<OriginalUri>()
        .map_or(req.uri(), |o| &o.0)
        .path_and_query()
        .map_or("/", |p| p.as_str())
        .to_string();
    let (parts, body) = req.into_parts();
    let limit = auth.body_limit();
    let declared = parts
        .headers
        .get(header::CONTENT_LENGTH)
        .and_then(|v| v.to_str().ok())
        .and_then(|v| v.parse::<u64>().ok());
    if declared.is_some_and(|n| n > u64::try_from(limit).unwrap_or(u64::MAX)) {
        return error_response(AuthError::TooLarge, now);
    }
    let Ok(bytes) = to_bytes(body, limit).await else {
        return error_response(AuthError::TooLarge, now);
    };
    let Ok(rb) = serde_json::from_slice::<RegisterBody>(&bytes) else {
        return error_with(StatusCode::BAD_REQUEST, "invalid", now);
    };
    let Some(public_key) = hex_array::<32>(&rb.public_key) else {
        return error_with(StatusCode::BAD_REQUEST, "invalid", now);
    };
    let registrar = st.registrar();
    if !registrar.check(&rb.challenge, &public_key, rb.pow, now) {
        return error_with(StatusCode::FORBIDDEN, "pow", now);
    }
    // After the proof: probing the deny list costs a solved challenge per name.
    let Some(name) = checked_name(&st, &rb.name, rb.region) else {
        return error_with(StatusCode::BAD_REQUEST, "invalid_name", now);
    };
    let gate = match Auth::gate_register_global(&auth, addr_gate) {
        Ok(g) => g,
        Err(e) => {
            registrar.record_pressure(now);
            return error_response(e, now);
        }
    };
    let key = match auth.verify_register(gate, &parts.headers, parts.method.as_str(), &pq, &bytes, &public_key) {
        Ok(k) => k,
        // (with `Retry-After` in the start-up warm-up, as every signed route)
        Err(e) => return auth.refusal(e),
    };
    let store = st.store();
    if crate::auth::BanCheck::banned(&*store.cache(), &key) {
        return error_response(AuthError::Banned, now);
    }
    match store.assign_tag_async(key, &name, now).await {
        Ok(tag) => {
            registrar.record_success(now);
            Json(serde_json::json!({
                "tag": tag.to_string(),
                "name": tag.name,
                "number": tag.number,
            }))
            .into_response()
        }
        Err(TagError::NameFull) => error_with(StatusCode::CONFLICT, "name_full", now),
        Err(TagError::NameBusy) => error_response(AuthError::Limited, now),
        Err(TagError::KeyHasTag | TagError::KeyIdTaken) => {
            error_with(StatusCode::CONFLICT, "conflict", now)
        }
        Err(TagError::Invalid) => error_with(StatusCode::BAD_REQUEST, "invalid_name", now),
        Err(TagError::Banned) => error_response(AuthError::Banned, now),
        Err(TagError::Unavailable) => error_with(StatusCode::SERVICE_UNAVAILABLE, "unavailable", now),
    }
}

/// `POST /v1/me/rename {"display_name", "region"}` (signed): `200 {"tag"}`.
pub async fn rename(State(st): State<AppState>, AuthedKey(key): AuthedKey, body: Bytes) -> Response {
    let now = st.auth().now_ms();
    let Ok(rb) = serde_json::from_slice::<RenameBody>(&body) else {
        return error_with(StatusCode::BAD_REQUEST, "invalid", now);
    };
    let Some(display) = checked_name(&st, &rb.display_name, rb.region) else {
        return error_with(StatusCode::BAD_REQUEST, "invalid_name", now);
    };
    match st.store().rename_async(key, &display, now).await {
        Ok(tag) => Json(serde_json::json!({ "tag": tag.to_string() })).into_response(),
        Err(RenameError::TooSoon) => error_with(StatusCode::TOO_MANY_REQUESTS, "too_soon", now),
        Err(RenameError::Taken) => error_with(StatusCode::CONFLICT, "name_taken", now),
        Err(RenameError::NameBusy) => error_response(AuthError::Limited, now),
        Err(RenameError::Invalid) => error_with(StatusCode::BAD_REQUEST, "invalid_name", now),
        Err(RenameError::NoTag) => error_response(AuthError::UnknownKey, now),
        Err(RenameError::Unavailable) => error_with(StatusCode::SERVICE_UNAVAILABLE, "unavailable", now),
    }
}

/// `DELETE /v1/me` (signed): removes everything about the key except reports; `204`.
pub async fn delete_me(State(st): State<AppState>, AuthedKey(key): AuthedKey) -> Response {
    let now = st.auth().now_ms();
    match st.store().delete_key_async(key, now).await {
        Ok(_) => {
            // Nothing in memory may outlive the account, neither its own queue nor what it
            // caused in others' queues.
            st.hub().drop_key(&key);
            st.hub().purge_source(&key, false);
            st.presence_table().remove(&key);
            st.finder().drop_key(&key, now);
            StatusCode::NO_CONTENT.into_response()
        }
        Err(_) => error_with(StatusCode::SERVICE_UNAVAILABLE, "unavailable", now),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn reg() -> Registrar {
        Registrar::new(&Config {
            pow_base_difficulty: 4,
            pow_max_difficulty: 6,
            pow_rate_threshold_per_min: 10,
            ..Config::default()
        })
        .unwrap()
    }

    #[test]
    fn difficulty_rises_with_registration_rate() {
        let r = reg();
        let t = 1_800_000_000_000 - (1_800_000_000_000 % MINUTE_MS);
        assert_eq!(r.difficulty(t), 4);
        for _ in 0..10 {
            r.record_success(t);
        }
        assert_eq!(r.difficulty(t), 4, "at the threshold");
        r.record_success(t);
        assert_eq!(r.difficulty(t), 5, "above it");
        for _ in 0..10 {
            r.record_success(t);
        }
        assert_eq!(r.difficulty(t), 6, "above twice the threshold");
        for _ in 0..100 {
            r.record_success(t);
        }
        assert_eq!(r.difficulty(t), 6, "capped");
        // The previous minute fades out; after two quiet minutes it is back to base.
        assert_eq!(r.difficulty(t + 2 * MINUTE_MS), 4);
        // Challenges carry the difficulty under their MAC.
        let c = r.challenge(t).unwrap();
        let pk = [9u8; 32];
        let pow = solve_pow(&c, &pk);
        assert!(r.check(&c, &pk, pow, t));
        assert!(!r.check(&Challenge { difficulty: 0, ..c.clone() }, &pk, pow, t));
        assert!(!r.check(&Challenge { server_ms: t + 1, ..c.clone() }, &pk, pow, t + 1));
        assert!(!r.check(&c, &pk, pow, t - 1), "from the future");
        assert!(r.check(&c, &pk, pow, t + 300_000));
        assert!(!r.check(&c, &pk, pow, t + 300_001));
    }

    #[test]
    fn stale_low_difficulty_challenge_refused() {
        let r = Registrar::new(&Config {
            pow_base_difficulty: 2,
            pow_max_difficulty: 10,
            pow_rate_threshold_per_min: 1,
            ..Config::default()
        })
        .unwrap();
        let t = 1_800_000_000_000 - (1_800_000_000_000 % MINUTE_MS);
        let c = r.challenge(t).unwrap();
        assert_eq!(c.difficulty, 2);
        let pk = [3u8; 32];
        let pow = solve_pow(&c, &pk);
        // 4 successes in the minute: 2 + 2 bits (threshold 1, doubled twice). Still accepted.
        for _ in 0..4 {
            r.record_success(t);
        }
        assert_eq!(r.difficulty(t), 4);
        assert!(r.check(&c, &pk, pow, t));
        // 8: 2 + 3 bits; the old challenge is now more than 2 bits too easy.
        for _ in 0..4 {
            r.record_success(t);
        }
        assert_eq!(r.difficulty(t), 5);
        assert!(!r.check(&c, &pk, pow, t));
    }

    #[test]
    fn refused_valid_attempts_raise_the_difficulty_to_the_cap() {
        let r = Registrar::new(&Config::default()).unwrap();
        let t = 1_800_000_000_000 - (1_800_000_000_000 % MINUTE_MS);
        assert_eq!(r.difficulty(t), 16);
        // 60/min threshold; 12 doublings above it reach 28.
        for _ in 0..(60u32 << 12) + 1 {
            r.record_pressure(t);
        }
        assert_eq!(r.difficulty(t), 28);
        assert_eq!(Config::default().pow_max_difficulty, 28);
    }

    #[test]
    fn leading_zero_bits_counts() {
        assert_eq!(leading_zero_bits(&[0, 0x80]), 8);
        assert_eq!(leading_zero_bits(&[0, 0x01]), 15);
        assert_eq!(leading_zero_bits(&[0xff]), 0);
        assert_eq!(leading_zero_bits(&[0, 0]), 16);
    }
}
