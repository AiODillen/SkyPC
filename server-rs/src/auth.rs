//! Signed requests: every API call carries an Ed25519 signature by the player's key.
//!
//! # Wire format (version 1)
//!
//! Request headers (values are lowercase hex unless noted; each must appear exactly once):
//!
//! | Header | Value |
//! | --- | --- |
//! | `X-Skypc-Key-Id` | key id: first 8 bytes of SHA-256 of the 32-byte public key (16 hex chars) |
//! | `X-Skypc-Ts` | client time, milliseconds since the Unix epoch, decimal digits only |
//! | `X-Skypc-Nonce` | 16 random bytes (32 hex chars), never reused |
//! | `X-Skypc-Sig` | Ed25519 signature over [`canonical`] (128 hex chars) |
//!
//! The signed string ([`canonical`]) is binary and unambiguous:
//!
//! ```text
//! "SKYPC-REQ\0" || 0x01 (version)
//! || u64be(len) || audience          (the server's public host name, from Config::audience)
//! || u64be(len) || method            (upper case, e.g. "POST")
//! || u64be(len) || path_and_query    (exactly as sent, e.g. "/v1/listings?build=abc")
//! || SHA-256(body)                   (32 bytes)
//! || u64be(ts_ms) || nonce (16 bytes) || key_id (8 bytes)
//! ```
//!
//! # Checks, in order
//!
//! 1. Address buckets, before any parsing: per address (IPv4) or /64 (IPv6), then for IPv6 a
//!    coarser per-/48 bucket so cycling through the /64s of one site gains nothing: `429`.
//!    The address is the connection peer; `trusted_client_header` is used only when configured
//!    together with `trusted_proxy_source` and only for requests from that peer.
//! 2. Header parse (`401`) and the time check against the real clock, before the body is read:
//!    within `clock_skew_s` of server time and later than process start + skew (`401`, error
//!    `clock`). The nonce memory is in RAM only and the old process may have accepted timestamps
//!    up to one skew ahead, so for about 60 s after each start every request gets `401 clock`.
//!    These warm-up answers also carry `Retry-After` (seconds until the warm-up ends), which
//!    tells them apart from a wrong client clock.
//! 3. A declared `Content-Length` over `Config::body_limit_bytes`: `413`, nothing charged.
//! 4. The source gate (`auth_fail_*`, a fixed-size, allocation-free keyed sketch, window moving
//!    forward only): every request is charged to its source here and refunded only when it is
//!    accepted (after the ban, per-key and nonce checks), so junk signatures, unknown key ids,
//!    banned keys, replays, aborted or stalled bodies and time in flight count against the
//!    source, never against the key a request names. The fine
//!    tier (/64, IPv4 /32) always applies, with `auth_fail_shared_per_s` for a loopback or
//!    private peer when no trusted client header is set; the coarse tiers (/48 and /32, IPv4 /24
//!    and /16) only while the global bucket is below half full. Past it: `429`.
//! 5. Global bucket (`auth_global_*`): `429`, taken before the key lookup shows anything, so an
//!    empty bucket answers known and unknown key ids alike. Then the key lookup ([`KeyLookup`]):
//!    an unknown key id gets `401` (the same answer as a bad signature; no verify, the token is
//!    given back), the body (`413` past the limit) and `verify_strict` (rejects small-order keys
//!    and non-canonical signatures): `401`.
//! 6. Ban ([`BanCheck`], `401`) and per-key bucket (`429`), before anything is stored.
//! 7. Nonce window (replay, `401`) with a per-key quota of live nonces
//!    ([`Config::auth_nonce_quota_per_key`], `429`) so one key cannot fill the shared memory.
//!
//! `register` cannot use the middleware (the key is not known yet). It goes through
//! [`Auth::gate_register`] (address, /48, per-address registration, global registration and
//! global buckets), which returns the [`RegisterGate`]; [`Auth::verify_register`] consumes it
//! (by value, so one gate allows one verification) and does the header parse, key id match, time
//! check, `verify_strict` and nonce in one place. Its nonces count against the new-key share of
//! the window (`auth_new_key_nonce_share_pct`). The lower-level pair [`verify_with_key`] (consumes
//! the gate, returns [`KeyProven`]) and [`Auth::check_nonce`] (consumes the proof) is single-use
//! the same way.
//!
//! Every error answer has a JSON body `{"error": <code>, "server_ms": <server time>}` and an
//! `X-Server-Time` header (decimal ms), so a client with a wrong clock can correct itself and
//! retry. Codes are `clock`, `unauthorized` (bad signature, unknown key, replay and ban are not
//! told apart), `rate_limited` and `too_large`. Nothing here logs; addresses only live in the
//! in-memory rate-limit buckets.
//!
//! The [`require_signed`] middleware does the checks, then puts the verified body back and adds
//! [`AuthedKey`] to the request; handlers take `AuthedKey` as an extractor. A handler reached
//! without the middleware refuses with `401` (fail closed).
use std::collections::{BTreeSet, HashMap};
use std::net::{IpAddr, Ipv6Addr, SocketAddr};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, PoisonError};

use axum::Json;
use axum::body::{Body, to_bytes};
use axum::extract::{ConnectInfo, FromRef, FromRequestParts, OriginalUri, Request, State};
use axum::http::request::Parts;
use axum::http::{HeaderMap, HeaderName, HeaderValue, StatusCode, header};
use axum::middleware::Next;
use axum::response::{IntoResponse, Response};
use ed25519_dalek::{Signature, VerifyingKey};
use sha2::{Digest, Sha256};

use crate::clock::Clock;
use crate::config::{Config, ConfigError};
use crate::limits::{KeyedLimiter, TokenBucket};
use crate::relay::sketch::SourceLimit;

/// Header carrying the key id (16 lowercase hex chars).
pub const HDR_KEY_ID: &str = "x-skypc-key-id";
/// Header carrying the client timestamp in ms (decimal).
pub const HDR_TS: &str = "x-skypc-ts";
/// Header carrying the 16-byte nonce (32 lowercase hex chars).
pub const HDR_NONCE: &str = "x-skypc-nonce";
/// Header carrying the 64-byte signature (128 lowercase hex chars).
pub const HDR_SIG: &str = "x-skypc-sig";
/// Response header with the server time in ms (decimal), on every error.
pub const HDR_SERVER_TIME: &str = "x-server-time";

/// Domain separation prefix of the signed string.
pub const DOMAIN: &[u8] = b"SKYPC-REQ\0";
/// Version byte of the signed string.
pub const SIG_VERSION: u8 = 1;

/// Default cap of remembered nonces; when full and nothing has expired, requests get `429`.
pub const DEFAULT_NONCE_CAPACITY: usize = 1 << 18;
/// Tracked addresses in the per-address limiter.
const ADDR_LIMITER_KEYS: usize = 1 << 16;
/// Tracked keys in the per-key limiter.
const KEY_LIMITER_KEYS: usize = 1 << 16;

/// Why a signed request was refused.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AuthError {
    /// Signature, headers or audience wrong.
    BadSignature,
    /// Timestamp too far from server time.
    Skew {
        /// Server time when the request was checked.
        server_ms: u64,
    },
    /// Nonce seen before inside the window.
    Replay,
    /// Timestamp from before the process started.
    TooOld,
    /// No key with that id.
    UnknownKey,
    /// The key is banned.
    Banned,
    /// A rate limit (address, key, or the nonce memory) is exhausted.
    Limited,
    /// Body larger than the configured limit.
    TooLarge,
}

impl AuthError {
    /// HTTP status and the public error code. Bad signature, unknown key, replay and ban share
    /// one code so an answer never tells whether a key exists or is banned.
    #[must_use]
    pub fn status_and_code(self) -> (StatusCode, &'static str) {
        match self {
            Self::Skew { .. } | Self::TooOld => (StatusCode::UNAUTHORIZED, "clock"),
            Self::BadSignature | Self::Replay | Self::UnknownKey | Self::Banned => {
                (StatusCode::UNAUTHORIZED, "unauthorized")
            }
            Self::Limited => (StatusCode::TOO_MANY_REQUESTS, "rate_limited"),
            Self::TooLarge => (StatusCode::PAYLOAD_TOO_LARGE, "too_large"),
        }
    }
}

impl std::fmt::Display for AuthError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(self.status_and_code().1)
    }
}

impl std::error::Error for AuthError {}

/// The generic error answer: status, `{"error", "server_ms"}` body and `X-Server-Time`.
#[must_use]
pub fn error_response(err: AuthError, server_ms: u64) -> Response {
    let (status, code) = err.status_and_code();
    error_with(status, code, server_ms)
}

/// An error answer with any status and code, in the same shape as [`error_response`].
#[must_use]
pub fn error_with(status: StatusCode, code: &str, server_ms: u64) -> Response {
    let mut r = (
        status,
        Json(serde_json::json!({ "error": code, "server_ms": server_ms })),
    )
        .into_response();
    r.headers_mut().insert(
        HeaderName::from_static(HDR_SERVER_TIME),
        HeaderValue::from(server_ms),
    );
    r
}

/// The bytes a client signs. See the module docs for the layout.
#[must_use]
pub fn canonical(
    audience: &str,
    method: &str,
    path_and_query: &str,
    body: &[u8],
    ts_ms: u64,
    nonce: &[u8; 16],
    key_id: &[u8; 8],
) -> Vec<u8> {
    let fields = [
        audience.as_bytes(),
        method.as_bytes(),
        path_and_query.as_bytes(),
    ];
    let var: usize = fields.iter().map(|f| f.len() + 8).sum();
    let mut out = Vec::with_capacity(DOMAIN.len() + 1 + var + 32 + 8 + 16 + 8);
    out.extend_from_slice(DOMAIN);
    out.push(SIG_VERSION);
    for f in fields {
        out.extend_from_slice(&u64::try_from(f.len()).unwrap_or(u64::MAX).to_be_bytes());
        out.extend_from_slice(f);
    }
    out.extend_from_slice(&Sha256::digest(body));
    out.extend_from_slice(&ts_ms.to_be_bytes());
    out.extend_from_slice(nonce);
    out.extend_from_slice(key_id);
    out
}

/// Key id: the first 8 bytes of SHA-256 of the public key.
#[must_use]
pub fn key_id(public_key: &[u8; 32]) -> [u8; 8] {
    let d = Sha256::digest(public_key);
    let mut id = [0u8; 8];
    for (o, i) in id.iter_mut().zip(d.iter()) {
        *o = *i;
    }
    id
}

/// Verify `sig` over `msg` with an explicitly given public key using `verify_strict`: the proof
/// of possession for `register`, where the key comes in the request. Consumes the
/// [`RegisterGate`] from [`Auth::gate_register`] (so the rate limits were applied, once per
/// verification) and returns the [`KeyProven`] that [`Auth::check_nonce`] needs. Prefer
/// [`Auth::verify_register`], which does every step.
///
/// # Errors
/// [`AuthError::BadSignature`] for an invalid key encoding, a small-order key, a
/// non-canonical signature or a wrong signature.
pub fn verify_with_key(
    gate: RegisterGate,
    msg: &[u8],
    public_key: &[u8; 32],
    sig: &[u8; 64],
) -> Result<KeyProven, AuthError> {
    let RegisterGate { _private: () } = gate;
    verify_strict(msg, public_key, sig)?;
    Ok(KeyProven { key: *public_key })
}

/// Proof that [`Auth::gate_register`] let a registration attempt through (address, /48,
/// per-address registration, global registration and global verify buckets). Only that function
/// makes one; it is neither `Clone` nor `Copy`, and everything that uses it takes it by value.
#[derive(Debug)]
pub struct RegisterGate {
    _private: (),
}

/// Proof that a registration attempt passed the per-address buckets
/// ([`Auth::gate_register_addr`]); consumed by [`Auth::gate_register_global`]. Neither `Clone`
/// nor `Copy`.
#[derive(Debug)]
pub struct AddrGate {
    addr: IpAddr,
}

/// Proof that a registering key signed its request ([`verify_with_key`]); consumed by
/// [`Auth::check_nonce`]. Neither `Clone` nor `Copy`.
#[derive(Debug)]
pub struct KeyProven {
    key: [u8; 32],
}

impl KeyProven {
    /// The verified public key.
    #[must_use]
    pub fn key(&self) -> &[u8; 32] {
        &self.key
    }
}

fn verify_strict(msg: &[u8], public_key: &[u8; 32], sig: &[u8; 64]) -> Result<(), AuthError> {
    let vk = VerifyingKey::from_bytes(public_key).map_err(|_| AuthError::BadSignature)?;
    vk.verify_strict(msg, &Signature::from_bytes(sig))
        .map_err(|_| AuthError::BadSignature)
}

/// The stateless time check against the real clock: within `skew_ms` of `now_ms`, and later
/// than `started_ms + skew_ms`.
///
/// The second rule closes replays across a restart: the previous process may have accepted a
/// request stamped up to one skew ahead of its clock, and its nonce memory is gone. So for about
/// one skew (60 s) after each start every signed request gets `401 clock`; the answer carries the
/// server time and clients retry.
///
/// # Errors
/// [`AuthError::Skew`] (carrying `now_ms`, the time compared) or [`AuthError::TooOld`].
pub fn check_time(ts_ms: u64, now_ms: u64, skew_ms: u64, started_ms: u64) -> Result<(), AuthError> {
    if ts_ms.abs_diff(now_ms) > skew_ms {
        return Err(AuthError::Skew { server_ms: now_ms });
    }
    if ts_ms <= started_ms.saturating_add(skew_ms) {
        return Err(AuthError::TooOld);
    }
    Ok(())
}

/// Remembers nonces for as long as their timestamp passes the skew check, so a replay inside
/// the window is caught and one outside it fails the time check.
///
/// Bounded three ways: a global capacity; a per-key quota so one key can never fill the shared
/// memory; and a share of the capacity for keys never seen before ([`NonceWindow::check_new_key`],
/// the `register` path, where keys are free to mint). When full and nothing has expired, new
/// requests are refused ([`AuthError::Limited`]) rather than forgetting a live nonce (which would
/// allow a replay).
///
/// Clock steps: the skew check always uses the real clock. Sweeping uses it too, and the window
/// remembers the newest timestamp it ever swept (`floor`); any timestamp at or below the floor is
/// refused ([`AuthError::TooOld`]), so a clock that jumps ahead and back can never revive a swept
/// nonce. A forward jump alone is harmless: once the clock is back, honest requests are stamped
/// after the swept ones and work again.
///
/// **Known limitation (accepted, replay-safe):** if the clock is stepped ahead by more than one
/// skew, *serves traffic long enough for those requests to be swept*, and is then stepped back,
/// the floor sits up to (step - skew) ahead of real time. Until real time passes the floor every
/// honest request gets `401 clock`. Recovery: correct the clock and restart the process (about
/// 60 s of warm-up). Operators must slew the clock (chrony/NTP), never step it; see
/// `server-rs/docs/RUNBOOK.md`, section "Clock".
#[derive(Debug)]
pub struct NonceWindow {
    skew_ms: u64,
    started_ms: u64,
    capacity: usize,
    per_key: usize,
    new_cap: usize,
    new_live: usize,
    floor: Option<u64>,
    seen: HashMap<[u8; 16], Holder>,
    order: BTreeSet<(u64, [u8; 16])>,
    live: HashMap<[u8; 32], usize>,
}

/// Who holds a remembered nonce.
#[derive(Debug, Clone, Copy)]
struct Holder {
    key: Option<[u8; 32]>,
    new_key: bool,
}

impl NonceWindow {
    /// A window accepting timestamps within `skew_ms` of now and later than `started_ms + skew_ms`.
    #[must_use]
    pub fn new(skew_ms: u64, started_ms: u64) -> Self {
        Self::with_capacity(skew_ms, started_ms, DEFAULT_NONCE_CAPACITY)
    }

    /// As [`NonceWindow::new`] with an explicit cap on remembered nonces (at least 1).
    #[must_use]
    pub fn with_capacity(skew_ms: u64, started_ms: u64, capacity: usize) -> Self {
        Self::with_limits(skew_ms, started_ms, capacity, capacity)
    }

    /// As [`NonceWindow::with_capacity`] plus a cap of live nonces per key (at least 1) for
    /// [`NonceWindow::check_key`].
    #[must_use]
    pub fn with_limits(skew_ms: u64, started_ms: u64, capacity: usize, per_key: usize) -> Self {
        Self {
            skew_ms,
            started_ms,
            capacity: capacity.max(1),
            per_key: per_key.max(1),
            new_cap: capacity.max(1),
            new_live: 0,
            floor: None,
            seen: HashMap::new(),
            order: BTreeSet::new(),
            live: HashMap::new(),
        }
    }

    /// Let keys never seen before ([`NonceWindow::check_new_key`]) hold together at most `pct`
    /// percent (clamped to 1..=100) of the capacity; at least one entry.
    #[must_use]
    pub fn new_key_share_pct(mut self, pct: u32) -> Self {
        let pct = usize::try_from(pct.clamp(1, 100)).unwrap_or(100);
        self.new_cap = (self.capacity.saturating_mul(pct) / 100).max(1);
        self
    }

    /// Check the timestamp and record the nonce, without a per-key quota.
    ///
    /// # Errors
    /// [`AuthError::Skew`], [`AuthError::TooOld`], [`AuthError::Replay`] or
    /// [`AuthError::Limited`] (memory full).
    pub fn check(&mut self, ts_ms: u64, nonce: &[u8; 16], now_ms: u64) -> Result<(), AuthError> {
        self.record(None, false, ts_ms, nonce, now_ms)
    }

    /// As [`NonceWindow::check`], counted against `key`'s quota of live nonces.
    ///
    /// # Errors
    /// As [`NonceWindow::check`]; [`AuthError::Limited`] also when `key` is at its quota.
    pub fn check_key(
        &mut self,
        key: &[u8; 32],
        ts_ms: u64,
        nonce: &[u8; 16],
        now_ms: u64,
    ) -> Result<(), AuthError> {
        self.record(Some(*key), false, ts_ms, nonce, now_ms)
    }

    /// As [`NonceWindow::check_key`] for a key never seen before (registration): also counted
    /// against the shared share of new keys.
    ///
    /// # Errors
    /// As [`NonceWindow::check_key`]; [`AuthError::Limited`] also when the new-key share is used up.
    pub fn check_new_key(
        &mut self,
        key: &[u8; 32],
        ts_ms: u64,
        nonce: &[u8; 16],
        now_ms: u64,
    ) -> Result<(), AuthError> {
        self.record(Some(*key), true, ts_ms, nonce, now_ms)
    }

    fn record(
        &mut self,
        key: Option<[u8; 32]>,
        new_key: bool,
        ts_ms: u64,
        nonce: &[u8; 16],
        now_ms: u64,
    ) -> Result<(), AuthError> {
        check_time(ts_ms, now_ms, self.skew_ms, self.started_ms)?;
        self.sweep(now_ms);
        if self.floor.is_some_and(|f| ts_ms <= f) {
            return Err(AuthError::TooOld);
        }
        if self.seen.contains_key(nonce) {
            return Err(AuthError::Replay);
        }
        if self.seen.len() >= self.capacity {
            return Err(AuthError::Limited);
        }
        if new_key && self.new_live >= self.new_cap {
            return Err(AuthError::Limited);
        }
        if let Some(k) = key {
            let n = self.live.get(&k).copied().unwrap_or(0);
            if n >= self.per_key {
                return Err(AuthError::Limited);
            }
            self.live.insert(k, n + 1);
        }
        if new_key {
            self.new_live += 1;
        }
        self.seen.insert(*nonce, Holder { key, new_key });
        self.order.insert((ts_ms, *nonce));
        Ok(())
    }

    /// Drop nonces whose timestamp can no longer pass the skew check; raise the floor.
    fn sweep(&mut self, now: u64) {
        while let Some(&(ts, n)) = self.order.first() {
            if ts.saturating_add(self.skew_ms) >= now {
                break;
            }
            self.order.pop_first();
            self.floor = Some(self.floor.map_or(ts, |f| f.max(ts)));
            let Some(h) = self.seen.remove(&n) else {
                continue;
            };
            if h.new_key {
                self.new_live = self.new_live.saturating_sub(1);
            }
            if let Some(k) = h.key
                && let Some(c) = self.live.get_mut(&k)
            {
                *c = c.saturating_sub(1);
                if *c == 0 {
                    self.live.remove(&k);
                }
            }
        }
    }

    /// Number of remembered nonces.
    #[must_use]
    pub fn len(&self) -> usize {
        self.seen.len()
    }

    /// True when no nonce is remembered.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.seen.is_empty()
    }
}

/// Maps a key id to the registered public key. The store implements this (with a cache).
pub trait KeyLookup: Send + Sync {
    /// The full public key registered under `key_id`, if any.
    fn known(&self, key_id: &[u8; 8]) -> Option<[u8; 32]>;
}

/// In-memory [`KeyLookup`] for tests and tools.
#[derive(Debug, Default)]
pub struct MemoryKeys {
    map: Mutex<HashMap<[u8; 8], [u8; 32]>>,
}

impl MemoryKeys {
    /// Register `public_key` under its key id.
    pub fn insert(&self, public_key: [u8; 32]) {
        self.map
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .insert(key_id(&public_key), public_key);
    }

    /// Forget `public_key` (a deleted account).
    pub fn remove(&self, public_key: &[u8; 32]) {
        let mut m = self.map.lock().unwrap_or_else(PoisonError::into_inner);
        if m.get(&key_id(public_key)) == Some(public_key) {
            m.remove(&key_id(public_key));
        }
    }
}

impl KeyLookup for MemoryKeys {
    fn known(&self, key_id: &[u8; 8]) -> Option<[u8; 32]> {
        self.map
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .get(key_id)
            .copied()
    }
}

/// Tells whether a key is banned.
pub trait BanCheck: Send + Sync {
    /// True if `key` is banned.
    fn banned(&self, key: &[u8; 32]) -> bool;

    /// True if `key` is muted: its public listings are hidden (moderation, temporary). Friends
    /// and invitations are not affected. Nobody is muted by default.
    fn muted(&self, _key: &[u8; 32]) -> bool {
        false
    }
}

/// A [`BanCheck`] that bans nobody.
#[derive(Debug, Default, Clone, Copy)]
pub struct NoBans;

impl BanCheck for NoBans {
    fn banned(&self, _key: &[u8; 32]) -> bool {
        false
    }
}

/// The verified public key of a signed request. Only [`require_signed`] can set it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct AuthedKey(pub [u8; 32]);

/// Needs `Arc<Auth>` in the router state (for the server time in the rejection).
impl<S> FromRequestParts<S> for AuthedKey
where
    S: Send + Sync,
    Arc<Auth>: FromRef<S>,
{
    type Rejection = Response;

    async fn from_request_parts(parts: &mut Parts, state: &S) -> Result<Self, Self::Rejection> {
        match parts.extensions.get::<AuthedKey>() {
            Some(k) => Ok(*k),
            None => {
                let auth = Arc::<Auth>::from_ref(state);
                Err(error_response(AuthError::BadSignature, auth.now_ms()))
            }
        }
    }
}

/// Shared state of the signed-request check.
pub struct Auth {
    audience: String,
    skew_ms: u64,
    body_limit: usize,
    started_ms: u64,
    clock: Arc<dyn Clock>,
    keys: Arc<dyn KeyLookup>,
    bans: Arc<dyn BanCheck>,
    nonces: Mutex<NonceWindow>,
    by_addr: KeyedLimiter<IpAddr>,
    by_48: KeyedLimiter<Ipv6Addr>,
    global: Mutex<TokenBucket>,
    register: Mutex<TokenBucket>,
    register_by_addr: KeyedLimiter<IpAddr>,
    /// Registrations per second per IPv4 /24 and /16 (IPv6 /48 and /32), before the global bucket.
    register_nets: Mutex<SourceLimit>,
    by_key: KeyedLimiter<[u8; 32]>,
    failures: Mutex<SourceLimit>,
    fail_shared_per_s: u32,
    shared_cgnat: bool,
    verifies: AtomicU64,
    client_header: Option<HeaderName>,
    proxy_source: Option<IpAddr>,
    /// Requests from `trusted_proxy_source` without the client header (a misconfigured proxy).
    proxy_no_header: AtomicU64,
}

impl Auth {
    /// Build from config. The process start time is taken from `clock` now.
    ///
    /// # Errors
    /// [`ConfigError`] if the config is invalid, the audience is the placeholder `localhost`,
    /// or the per-key nonce quota is not well below the global nonce capacity.
    pub fn new(
        config: &Config,
        clock: Arc<dyn Clock>,
        keys: Arc<dyn KeyLookup>,
        bans: Arc<dyn BanCheck>,
    ) -> Result<Self, ConfigError> {
        config.validate()?;
        if config.audience == "localhost" {
            return Err(ConfigError(
                "audience must be the public host name, not the default localhost".into(),
            ));
        }
        let quota = config.auth_nonce_quota_per_key();
        if quota.saturating_mul(4) > DEFAULT_NONCE_CAPACITY {
            return Err(ConfigError(
                "per-key nonce quota (auth_key_per_s x clock_skew_s x 2 + auth_key_burst) too large".into(),
            ));
        }
        let client_header = config
            .trusted_client_header
            .as_deref()
            .map(|h| {
                HeaderName::try_from(h)
                    .map_err(|_| ConfigError("trusted_client_header is not a header name".into()))
            })
            .transpose()?;
        let proxy_source = config
            .trusted_proxy_source
            .as_deref()
            .map(|p| {
                p.parse::<IpAddr>()
                    .map_err(|_| ConfigError("trusted_proxy_source is not an IP address".into()))
            })
            .transpose()?;
        let skew_ms = config.clock_skew_s.saturating_mul(1000);
        let started_ms = clock.now_ms();
        Ok(Self {
            audience: config.audience.clone(),
            skew_ms,
            body_limit: config.body_limit_bytes,
            started_ms,
            clock,
            keys,
            bans,
            nonces: Mutex::new(
                NonceWindow::with_limits(skew_ms, started_ms, DEFAULT_NONCE_CAPACITY, quota)
                    .new_key_share_pct(config.auth_new_key_nonce_share_pct),
            ),
            by_addr: KeyedLimiter::new(
                f64::from(config.auth_addr_per_s),
                f64::from(config.auth_addr_burst),
                ADDR_LIMITER_KEYS,
            ),
            by_48: KeyedLimiter::new(
                f64::from(config.auth_addr48_per_s),
                f64::from(config.auth_addr48_burst),
                ADDR_LIMITER_KEYS,
            ),
            global: Mutex::new(TokenBucket::new(
                f64::from(config.auth_global_per_s),
                f64::from(config.auth_global_burst),
            )),
            register: Mutex::new(TokenBucket::new(
                f64::from(config.auth_register_per_s),
                f64::from(config.auth_register_burst),
            )),
            register_by_addr: KeyedLimiter::new(
                f64::from(config.auth_register_addr_per_s),
                f64::from(config.auth_register_addr_burst),
                ADDR_LIMITER_KEYS,
            ),
            register_nets: Mutex::new(SourceLimit::new(
                u32::MAX,
                config.auth_register_per_24_per_s,
                config.auth_register_per_16_per_s,
            )),
            by_key: KeyedLimiter::new(
                f64::from(config.auth_key_per_s),
                f64::from(config.auth_key_burst),
                KEY_LIMITER_KEYS,
            ),
            failures: Mutex::new(SourceLimit::new(
                config.auth_fail_per_src_per_s,
                config.auth_fail_per_48_per_s,
                config.auth_fail_per_32_per_s,
            )),
            fail_shared_per_s: config.auth_fail_shared_per_s,
            shared_cgnat: config.auth_shared_include_cgnat,
            verifies: AtomicU64::new(0),
            client_header,
            proxy_source,
            proxy_no_header: AtomicU64::new(0),
        })
    }

    /// Ed25519 verifications done by [`require_signed`] since start (a counter for tests and
    /// metrics).
    #[must_use]
    pub fn verifies(&self) -> u64 {
        self.verifies.load(Ordering::Relaxed)
    }

    /// Number of nonces in the replay window.
    #[must_use]
    pub fn remembered_nonces(&self) -> usize {
        self.nonces
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .len()
    }

    /// Server time in ms.
    #[must_use]
    pub fn now_ms(&self) -> u64 {
        self.clock.now_ms()
    }

    /// The audience every request must be signed for.
    #[must_use]
    pub fn audience(&self) -> &str {
        &self.audience
    }

    /// Process start time in ms; timestamps up to one skew after it are refused.
    #[must_use]
    pub fn started_ms(&self) -> u64 {
        self.started_ms
    }

    /// Rate limits for a registration attempt, applied before any verify: the address bucket,
    /// the IPv6 /48 bucket, the per-address registration bucket (before the global one, so one
    /// address cannot drain it), the global registration bucket and the global verify bucket.
    /// The returned gate is consumed by [`Auth::verify_register`]. Use [`Auth::client_addr`] to
    /// find `addr`.
    ///
    /// # Errors
    /// [`AuthError::Limited`] when a bucket is empty.
    pub fn gate_register(&self, addr: IpAddr) -> Result<RegisterGate, AuthError> {
        let g = self.gate_register_addr(addr)?;
        self.gate_register_global(g)
    }

    /// First stage of [`Auth::gate_register`]: the per-address buckets only (address, IPv6
    /// /48, per-address registration, which counts an IPv6 /48 as one address). The `register`
    /// handler does the cheap checks (body, name, challenge MAC and proof of work) after this
    /// stage and takes the global tokens
    /// ([`Auth::gate_register_global`]) only when they pass, so junk without a valid proof
    /// cannot drain the global registration bucket.
    ///
    /// # Errors
    /// [`AuthError::Limited`] when a bucket is empty.
    pub fn gate_register_addr(&self, addr: IpAddr) -> Result<AddrGate, AuthError> {
        let now = self.now_ms();
        self.address_buckets(addr, now)?;
        // Keyed by the IPv6 /48 (one site), not the /64: a site rotating through its 65536
        // /64s must not take the global registration allowance from everyone else.
        if !self.register_by_addr.allow(&bucket_ip48(addr), now, 1.0) {
            return Err(AuthError::Limited);
        }
        Ok(AddrGate { addr })
    }

    /// Second stage of [`Auth::gate_register`], consuming the first: the network tiers
    /// (`auth_register_per_24_per_s` per IPv4 /24 or IPv6 /48, `auth_register_per_16_per_s` per
    /// IPv4 /16 or IPv6 /32, so a handful of addresses cannot take every global token), the
    /// global registration bucket, then the global verify bucket.
    ///
    /// # Errors
    /// [`AuthError::Limited`] when a tier or bucket is empty.
    pub fn gate_register_global(&self, gate: AddrGate) -> Result<RegisterGate, AuthError> {
        let AddrGate { addr } = gate;
        let now = self.now_ms();
        if !self
            .register_nets
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .allow(bucket_ip(addr), now)
        {
            return Err(AuthError::Limited);
        }
        take(&self.register, now)?;
        take(&self.global, now)?;
        Ok(RegisterGate { _private: () })
    }

    /// The per-address buckets alone (address, IPv6 /48), for unsigned endpoints such as the
    /// registration challenge.
    ///
    /// # Errors
    /// [`AuthError::Limited`] when a bucket is empty.
    pub fn address_limit(&self, addr: IpAddr) -> Result<(), AuthError> {
        self.address_buckets(addr, self.now_ms())
    }

    /// Record the nonce of a registration (a key never seen before), consuming the proof from
    /// [`verify_with_key`]. Counted against the key's quota and the shared new-key share of the
    /// window. Returns the key.
    ///
    /// # Errors
    /// As [`NonceWindow::check_new_key`].
    pub fn check_nonce(
        &self,
        proven: KeyProven,
        ts_ms: u64,
        nonce: &[u8; 16],
    ) -> Result<[u8; 32], AuthError> {
        let now = self.now_ms();
        self.nonces
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .check_new_key(&proven.key, ts_ms, nonce, now)?;
        Ok(proven.key)
    }

    /// The whole check of a `register` request in one place, consuming the gate: parse the
    /// signature headers, require the header key id to be the id of `public_key` (the key sent
    /// in the body), the time check, `verify_strict` over [`canonical`] (`path_and_query` as
    /// sent), then the nonce. Returns the verified key.
    ///
    /// One gate, one use:
    ///
    /// ```no_run
    /// # use skypc_server::auth::{Auth, RegisterGate};
    /// # fn f(auth: &Auth, gate: RegisterGate, h: &axum::http::HeaderMap, pk: &[u8; 32]) {
    /// let _ = auth.verify_register(gate, h, "POST", "/v1/register", b"", pk);
    /// # }
    /// ```
    ///
    /// A gate cannot be used twice:
    ///
    /// ```compile_fail
    /// # use skypc_server::auth::{Auth, RegisterGate};
    /// # fn f(auth: &Auth, gate: RegisterGate, h: &axum::http::HeaderMap, pk: &[u8; 32]) {
    /// let _ = auth.verify_register(gate, h, "POST", "/v1/register", b"", pk);
    /// let _ = auth.verify_register(gate, h, "POST", "/v1/register", b"", pk);
    /// # }
    /// ```
    ///
    /// # Errors
    /// [`AuthError::BadSignature`] (headers, key id, signature), [`AuthError::Skew`],
    /// [`AuthError::TooOld`], [`AuthError::Replay`] or [`AuthError::Limited`].
    pub fn verify_register(
        &self,
        gate: RegisterGate,
        headers: &HeaderMap,
        method: &str,
        path_and_query: &str,
        body: &[u8],
        public_key: &[u8; 32],
    ) -> Result<[u8; 32], AuthError> {
        let h = SignedHeaders::parse(headers).ok_or(AuthError::BadSignature)?;
        if key_id(public_key) != h.key_id {
            return Err(AuthError::BadSignature);
        }
        check_time(h.ts, self.now_ms(), self.skew_ms, self.started_ms)?;
        let msg = canonical(
            &self.audience,
            method,
            path_and_query,
            body,
            h.ts,
            &h.nonce,
            &h.key_id,
        );
        let proven = verify_with_key(gate, &msg, public_key, &h.sig)?;
        self.check_nonce(proven, h.ts, &h.nonce)
    }

    /// The answer to a refused signed request: [`error_response`], plus `Retry-After` when the
    /// post-start warm-up is the reason, so the client waits instead of correcting its clock.
    /// Every signed route answers through this ([`require_signed`] and `register`).
    #[must_use]
    pub fn refusal(&self, err: AuthError) -> Response {
        let now = self.now_ms();
        let mut r = error_response(err, now);
        if err == AuthError::TooOld
            && let Some(secs) = self.warm_up_left_s(now)
        {
            r.headers_mut()
                .insert(header::RETRY_AFTER, HeaderValue::from(secs));
        }
        r
    }

    /// The configured request body limit in bytes.
    #[must_use]
    pub fn body_limit(&self) -> usize {
        self.body_limit
    }

    /// Seconds until the post-start warm-up ends (timestamps must be later than start + skew),
    /// or `None` once it is over.
    #[must_use]
    pub fn warm_up_left_s(&self, now_ms: u64) -> Option<u64> {
        let end = self.started_ms.saturating_add(self.skew_ms);
        (now_ms <= end).then(|| (end - now_ms + 1).div_ceil(1000))
    }

    /// The source gate: true (and the attempt charged) if `addr` is within its allowance of
    /// unproven attempts. The fine tier always applies (with `auth_fail_shared_per_s` for a
    /// shared loopback or private peer when no trusted client header is set); the coarse and
    /// wide tiers only while the global verify bucket is below half full. Returns the second
    /// charged, for [`Auth::unfail`]. The time is read here, under the lock.
    fn fail_gate(&self, addr: IpAddr) -> Option<u64> {
        let pressure = self
            .global
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .fill(self.now_ms())
            < COARSE_GATE_BELOW_FILL;
        let fine = (self.client_header.is_none() && shared_peer(addr, self.shared_cgnat)).then_some(self.fail_shared_per_s);
        let mut f = self.failures.lock().unwrap_or_else(PoisonError::into_inner);
        let now = self.now_ms();
        f.has_room_with(addr, now, fine, pressure).then(|| f.charge(addr, now))
    }

    /// Take back the gate's charge (the request proved its key, or was refused for a reason
    /// that is not the source's failure).
    fn unfail(&self, addr: IpAddr, second: u64) {
        self.failures.lock().unwrap_or_else(PoisonError::into_inner).refund(addr, second);
    }

    fn address_buckets(&self, addr: IpAddr, now: u64) -> Result<(), AuthError> {
        let bucket = bucket_ip(addr);
        if !self.by_addr.allow(&bucket, now, 1.0) {
            return Err(AuthError::Limited);
        }
        if let IpAddr::V6(v6) = bucket
            && !self.by_48.allow(&slash48(v6), now, 1.0)
        {
            return Err(AuthError::Limited);
        }
        Ok(())
    }

    /// The address used for the per-address bucket: the connection's peer, or the trusted
    /// client header when configured (and, if a proxy source is set, only from that peer).
    /// `None` without connection info: the server must be run with connect info; fail closed.
    #[must_use]
    pub fn client_addr(&self, headers: &HeaderMap, peer: Option<IpAddr>) -> Option<IpAddr> {
        let peer = peer?;
        if let Some(name) = &self.client_header {
            let trusted = self
                .proxy_source
                .is_none_or(|p| canon_ip(p) == canon_ip(peer));
            if trusted {
                if let Some(ip) = header_ip(headers, name) {
                    return Some(ip);
                }
                // The proxy did not set the header: every client behind it shares its address.
                if self.proxy_no_header.fetch_add(1, Ordering::Relaxed) == 0 {
                    tracing::warn!(
                        "WARNING: a request from trusted_proxy_source came without {name}: the proxy does not set the client header, so all its clients share one address (counted as proxy_no_header in the status line)"
                    );
                }
            }
        }
        Some(peer)
    }

    /// Requests that came from `trusted_proxy_source` without the client header (a proxy that
    /// does not set it); for the status line.
    #[must_use]
    pub fn proxy_without_header(&self) -> u64 {
        self.proxy_no_header.load(Ordering::Relaxed)
    }

    async fn check(&self, req: Request) -> Result<Request, AuthError> {
        let now = self.now_ms();
        // 1. Address buckets, before anything else is looked at: the address (IPv6 by /64),
        //    then for IPv6 its /48, so cycling through the /64s of one site gains nothing.
        let peer = req
            .extensions()
            .get::<ConnectInfo<SocketAddr>>()
            .map(|c| c.0.ip());
        let addr = self
            .client_addr(req.headers(), peer)
            .ok_or(AuthError::Limited)?;
        self.address_buckets(addr, now)?;
        // 2. Parse and the stateless time check, before the body is read.
        let (parts, body) = req.into_parts();
        let h = SignedHeaders::parse(&parts.headers).ok_or(AuthError::BadSignature)?;
        check_time(h.ts, now, self.skew_ms, self.started_ms)?;
        // 3. A declared size over the limit: refused before anything is charged or taken.
        let declared = parts
            .headers
            .get(header::CONTENT_LENGTH)
            .and_then(|v| v.to_str().ok())
            .and_then(|v| v.parse::<u64>().ok());
        if declared.is_some_and(|n| n > u64::try_from(self.body_limit).unwrap_or(u64::MAX)) {
            return Err(AuthError::TooLarge);
        }
        // 4. The source gate: every attempt is charged to its source now and refunded only
        //    when its signature verifies, so a junk signature, an unknown key id, an aborted
        //    or stalled body and the time in flight all count against the source, never
        //    against the key a request names, and never reach the global bucket past the
        //    source's allowance.
        let charged = self.fail_gate(addr).ok_or(AuthError::Limited)?;
        // 5. Global bucket, before the key lookup shows anything: an empty bucket answers
        //    known and unknown key ids alike.
        if take(&self.global, self.now_ms()).is_err() {
            self.unfail(addr, charged);
            return Err(AuthError::Limited);
        }
        // An unknown key id: the same 401 as a bad signature (no verify is done; the global
        //    token is given back, the source stays charged).
        let Some(key) = self.keys.known(&h.key_id) else {
            refund(&self.global);
            return Err(AuthError::UnknownKey);
        };
        // 6. Body (an error or a timeout leaves the source charged).
        let bytes = to_bytes(body, self.body_limit)
            .await
            .map_err(|_| AuthError::TooLarge)?;
        // 7. Verify; a failure leaves the source charged.
        let uri = parts
            .extensions
            .get::<OriginalUri>()
            .map_or(&parts.uri, |o| &o.0);
        let pq = uri.path_and_query().map_or("/", |p| p.as_str());
        let msg = canonical(
            &self.audience,
            parts.method.as_str(),
            pq,
            &bytes,
            h.ts,
            &h.nonce,
            &h.key_id,
        );
        self.verifies.fetch_add(1, Ordering::Relaxed);
        verify_strict(&msg, &key, &h.sig)?;
        let now = self.now_ms();
        // 8. Ban and per-key bucket, before anything is stored for this key.
        if self.bans.banned(&key) {
            return Err(AuthError::Banned);
        }
        if !self.by_key.allow(&key, now, 1.0) {
            return Err(AuthError::Limited);
        }
        // 9. Replay window (per-key quota inside).
        self.nonces
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .check_key(&key, h.ts, &h.nonce, now)?;
        // 10. Accepted: only now is the source's charge refunded. A banned key, a key over its
        //     bucket and a replayed nonce each cost a verify and a global token, so they stay
        //     charged like a failure.
        self.unfail(addr, charged);
        let mut req = Request::from_parts(parts, Body::from(bytes));
        req.extensions_mut().insert(AuthedKey(key));
        Ok(req)
    }
}

/// Middleware: verify the signed request, then pass it on with [`AuthedKey`] attached.
/// Use with `axum::middleware::from_fn_with_state(Arc<Auth>, require_signed)`; the server must
/// be served with `into_make_service_with_connect_info::<SocketAddr>()`.
pub async fn require_signed(State(auth): State<Arc<Auth>>, req: Request, next: Next) -> Response {
    match auth.check(req).await {
        Ok(req) => next.run(req).await,
        Err(e) => auth.refusal(e),
    }
}

/// Give one token back to a shared bucket.
fn refund(bucket: &Mutex<TokenBucket>) {
    bucket.lock().unwrap_or_else(PoisonError::into_inner).refund(1.0);
}

/// The coarse and wide tiers of the source gate apply below this fill of the global bucket.
const COARSE_GATE_BELOW_FILL: f64 = 0.5;

/// A loopback or private (RFC 1918; IPv6 unique-local) peer, and CGNAT (100.64.0.0/10) only if
/// `cgnat`: without a trusted client header such an address is usually a proxy or NAT that many
/// clients share. CGNAT is off by default: on a Tailscale or carrier network each such address
/// is one client.
#[must_use]
pub fn shared_peer(ip: IpAddr, cgnat: bool) -> bool {
    match canon_ip(ip) {
        IpAddr::V4(v4) => {
            let [a, b, ..] = v4.octets();
            v4.is_loopback() || v4.is_private() || (cgnat && a == 100 && (64..128).contains(&b))
        }
        IpAddr::V6(v6) => {
            let hi = v6.segments().first().copied().unwrap_or(0);
            v6.is_loopback() || (hi & 0xfe00) == 0xfc00
        }
    }
}

/// Take one token from a shared bucket.
fn take(bucket: &Mutex<TokenBucket>, now: u64) -> Result<(), AuthError> {
    if bucket
        .lock()
        .unwrap_or_else(PoisonError::into_inner)
        .take(now, 1.0)
    {
        Ok(())
    } else {
        Err(AuthError::Limited)
    }
}

/// The parsed signature headers.
struct SignedHeaders {
    key_id: [u8; 8],
    ts: u64,
    nonce: [u8; 16],
    sig: [u8; 64],
}

impl SignedHeaders {
    fn parse(h: &HeaderMap) -> Option<Self> {
        Some(Self {
            key_id: hex_array(one(h, HDR_KEY_ID)?)?,
            ts: parse_ts(one(h, HDR_TS)?)?,
            nonce: hex_array(one(h, HDR_NONCE)?)?,
            sig: hex_array(one(h, HDR_SIG)?)?,
        })
    }
}

/// The value of a header that must appear exactly once.
fn one<'a>(h: &'a HeaderMap, name: &str) -> Option<&'a str> {
    let mut it = h.get_all(name).iter();
    let v = it.next()?;
    if it.next().is_some() {
        return None;
    }
    v.to_str().ok()
}

fn parse_ts(s: &str) -> Option<u64> {
    if s.is_empty() || s.len() > 20 || !s.bytes().all(|c| c.is_ascii_digit()) {
        return None;
    }
    s.parse().ok()
}

fn nibble(c: u8) -> Option<u8> {
    match c {
        b'0'..=b'9' => Some(c - b'0'),
        b'a'..=b'f' => Some(c - b'a' + 10),
        _ => None,
    }
}

/// Exactly `2 * N` lowercase hex characters.
pub(crate) fn hex_array<const N: usize>(s: &str) -> Option<[u8; N]> {
    let b = s.as_bytes();
    if b.len() != 2 * N {
        return None;
    }
    let mut out = [0u8; N];
    for (o, pair) in out.iter_mut().zip(b.chunks_exact(2)) {
        let [hi, lo] = pair else { return None };
        *o = (nibble(*hi)? << 4) | nibble(*lo)?;
    }
    Some(out)
}

/// The client address from a trusted header: a single header line; for a list
/// (`X-Forwarded-For`) the last entry, the one the trusted proxy added.
fn header_ip(h: &HeaderMap, name: &HeaderName) -> Option<IpAddr> {
    let mut it = h.get_all(name).iter();
    let v = it.next()?;
    if it.next().is_some() {
        return None;
    }
    v.to_str().ok()?.rsplit(',').next()?.trim().parse().ok()
}

/// IPv4-mapped IPv6 as IPv4.
fn canon_ip(ip: IpAddr) -> IpAddr {
    match ip {
        IpAddr::V6(v6) => v6.to_ipv4_mapped().map_or(ip, IpAddr::V4),
        IpAddr::V4(_) => ip,
    }
}

/// The /48 of an IPv6 address (the usual end-site allocation).
/// The /48 of an IPv6 address.
fn slash48(v6: Ipv6Addr) -> Ipv6Addr {
    Ipv6Addr::from(u128::from(v6) & (!0u128 << 80))
}

/// Coarse bucket key: IPv4 as is, IPv6 by its /48 (one site may hold 65536 /64s).
#[must_use]
pub fn bucket_ip48(ip: IpAddr) -> IpAddr {
    match canon_ip(ip) {
        IpAddr::V6(v6) => IpAddr::V6(slash48(v6)),
        v4 @ IpAddr::V4(_) => v4,
    }
}

/// Bucket key: IPv4 as is, IPv6 by its /64 (one end site holds a whole /64).
#[must_use]
pub fn bucket_ip(ip: IpAddr) -> IpAddr {
    match canon_ip(ip) {
        IpAddr::V6(v6) => IpAddr::V6(Ipv6Addr::from(u128::from(v6) & !u128::from(u64::MAX))),
        v4 @ IpAddr::V4(_) => v4,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hex_parse_is_strict() {
        assert_eq!(hex_array::<2>("0aff"), Some([0x0a, 0xff]));
        assert_eq!(hex_array::<2>("0AFF"), None);
        assert_eq!(hex_array::<2>("0af"), None);
        assert_eq!(hex_array::<2>("0afff0"), None);
        assert_eq!(hex_array::<1>("g0"), None);
        assert_eq!(parse_ts("123"), Some(123));
        assert_eq!(parse_ts("+123"), None);
        assert_eq!(parse_ts(""), None);
        assert_eq!(parse_ts("99999999999999999999"), None);
    }

    #[test]
    fn ipv6_buckets_by_64_and_mapped_v4_is_v4() {
        let a: IpAddr = "2001:db8:1:2:aaaa::1".parse().unwrap();
        assert_eq!(bucket_ip(a), "2001:db8:1:2::".parse::<IpAddr>().unwrap());
        let m: IpAddr = "::ffff:198.51.100.7".parse().unwrap();
        assert_eq!(bucket_ip(m), "198.51.100.7".parse::<IpAddr>().unwrap());
        let v6: Ipv6Addr = "2001:db8:1:2:aaaa::1".parse().unwrap();
        assert_eq!(slash48(v6), "2001:db8:1::".parse::<Ipv6Addr>().unwrap());
    }

    #[test]
    fn requests_from_the_proxy_without_the_header_are_counted() {
        use crate::clock::TestClock;
        let config = Config {
            audience: "online.skypc.test".into(),
            trusted_client_header: Some("X-Real-IP".into()),
            trusted_proxy_source: Some("127.0.0.1".into()),
            ..Config::default()
        };
        let auth = Auth::new(
            &config,
            Arc::new(TestClock::new(0)),
            Arc::new(MemoryKeys::default()),
            Arc::new(NoBans),
        )
        .unwrap();
        let proxy: IpAddr = "127.0.0.1".parse().unwrap();
        let other: IpAddr = "198.51.100.9".parse().unwrap();
        let mut with = HeaderMap::new();
        with.insert("x-real-ip", HeaderValue::from_static("203.0.113.7"));
        assert_eq!(
            auth.client_addr(&with, Some(proxy)),
            Some("203.0.113.7".parse().unwrap())
        );
        assert_eq!(
            auth.client_addr(&HeaderMap::new(), Some(other)),
            Some(other),
            "not the proxy: not counted"
        );
        assert_eq!(auth.proxy_without_header(), 0);
        assert_eq!(
            auth.client_addr(&HeaderMap::new(), Some(proxy)),
            Some(proxy)
        );
        assert_eq!(
            auth.client_addr(&HeaderMap::new(), Some(proxy)),
            Some(proxy)
        );
        assert_eq!(auth.proxy_without_header(), 2);
    }

    #[test]
    fn fresh_keypair_flood_cannot_fill_the_window() {
        use crate::clock::TestClock;
        const T0: u64 = 1_800_000_000_000;
        let config = Config {
            audience: "online.skypc.test".into(),
            auth_register_burst: 10_000,
            auth_register_per_s: 1,
            auth_register_per_24_per_s: 100_000,
            auth_register_per_16_per_s: 100_000,
            auth_new_key_nonce_share_pct: 1,
            ..Config::default()
        };
        let clock = Arc::new(TestClock::new(T0 - 61_000));
        let auth = Auth::new(&config, clock.clone(), Arc::new(MemoryKeys::default()), Arc::new(NoBans)).unwrap();
        clock.set(T0);
        let share = DEFAULT_NONCE_CAPACITY / 100;
        let mut ok = 0;
        for i in 0..u32::try_from(share + 50).unwrap() {
            let ip = IpAddr::V4(std::net::Ipv4Addr::from(0x0a00_0000 + i));
            let gate = auth.gate_register(ip).unwrap();
            let mut pk = [0u8; 32];
            pk[..4].copy_from_slice(&i.to_be_bytes());
            let mut n = [0u8; 16];
            n[..4].copy_from_slice(&i.to_be_bytes());
            // Stands in for verify_with_key(gate, ...) with a real signature.
            let RegisterGate { _private: () } = gate;
            match auth.check_nonce(KeyProven { key: pk }, T0, &n) {
                Ok(_) => ok += 1,
                Err(err) => assert_eq!(err, AuthError::Limited),
            }
        }
        assert_eq!(ok, share, "new keys hold at most their share");
        assert_eq!(auth.remembered_nonces(), share);
        // An established key keeps working.
        let n = [0xee; 16];
        assert_eq!(
            auth.nonces.lock().unwrap().check_key(&[0xee; 32], T0, &n, T0),
            Ok(())
        );
    }

    #[test]
    fn error_answers_carry_server_time() {
        for e in [
            AuthError::BadSignature,
            AuthError::Limited,
            AuthError::TooLarge,
            AuthError::TooOld,
        ] {
            let r = error_response(e, 1234);
            assert_eq!(r.headers().get(HDR_SERVER_TIME).unwrap(), "1234");
        }
    }
}
