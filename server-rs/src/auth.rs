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
//! 1. Per-address token bucket (IPv6 grouped per /64), before any parsing: `429`.
//! 2. Header parse (`401`) and body size against `Config::body_limit_bytes` (`413`), then the
//!    timestamp: within `clock_skew_s` of server time and not before process start (`401`,
//!    error `clock`). The nonce memory is in RAM only, so a timestamp from before the process
//!    started could be a replay of a request the previous process accepted.
//! 3. Key lookup by key id ([`KeyLookup`], cached by the store): `401`.
//! 4. `verify_strict` (rejects small-order keys and non-canonical signatures): `401`.
//! 5. Nonce window (replay), ban check ([`BanCheck`]) and the per-key bucket (`401`/`401`/`429`).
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
use std::collections::{BTreeSet, HashMap, HashSet};
use std::net::{IpAddr, Ipv6Addr, SocketAddr};
use std::sync::{Arc, Mutex, PoisonError};

use axum::Json;
use axum::body::{Body, to_bytes};
use axum::extract::{ConnectInfo, FromRequestParts, OriginalUri, Request, State};
use axum::http::request::Parts;
use axum::http::{HeaderMap, HeaderName, HeaderValue, StatusCode, header};
use axum::middleware::Next;
use axum::response::{IntoResponse, Response};
use ed25519_dalek::{Signature, VerifyingKey};
use sha2::{Digest, Sha256};

use crate::clock::{Clock, SystemClock};
use crate::config::{Config, ConfigError};
use crate::limits::KeyedLimiter;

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

/// Verify `sig` over `msg` with an explicitly given public key using `verify_strict`
/// (also the proof of possession for `register`, where the key comes in the request).
///
/// # Errors
/// [`AuthError::BadSignature`] for an invalid key encoding, a small-order key, a
/// non-canonical signature or a wrong signature.
pub fn verify_with_key(msg: &[u8], public_key: &[u8; 32], sig: &[u8; 64]) -> Result<(), AuthError> {
    let vk = VerifyingKey::from_bytes(public_key).map_err(|_| AuthError::BadSignature)?;
    vk.verify_strict(msg, &Signature::from_bytes(sig))
        .map_err(|_| AuthError::BadSignature)
}

/// The stateless time check: within `skew_ms` of `now_ms` and not before `started_ms`.
///
/// # Errors
/// [`AuthError::Skew`] or [`AuthError::TooOld`].
pub fn check_time(ts_ms: u64, now_ms: u64, skew_ms: u64, started_ms: u64) -> Result<(), AuthError> {
    if ts_ms.abs_diff(now_ms) > skew_ms {
        return Err(AuthError::Skew { server_ms: now_ms });
    }
    if ts_ms < started_ms {
        return Err(AuthError::TooOld);
    }
    Ok(())
}

/// Remembers nonces for as long as their timestamp passes the skew check, so a replay inside
/// the window is caught and one outside it fails the time check. Bounded: when full and nothing
/// has expired, new requests are refused ([`AuthError::Limited`]) rather than forgetting a live
/// nonce (which would allow a replay).
#[derive(Debug)]
pub struct NonceWindow {
    skew_ms: u64,
    started_ms: u64,
    capacity: usize,
    high_ms: u64,
    seen: HashSet<[u8; 16]>,
    order: BTreeSet<(u64, [u8; 16])>,
}

impl NonceWindow {
    /// A window accepting timestamps within `skew_ms` of now and not before `started_ms`.
    #[must_use]
    pub fn new(skew_ms: u64, started_ms: u64) -> Self {
        Self::with_capacity(skew_ms, started_ms, DEFAULT_NONCE_CAPACITY)
    }

    /// As [`NonceWindow::new`] with an explicit cap on remembered nonces (at least 1).
    #[must_use]
    pub fn with_capacity(skew_ms: u64, started_ms: u64, capacity: usize) -> Self {
        Self {
            skew_ms,
            started_ms,
            capacity: capacity.max(1),
            high_ms: 0,
            seen: HashSet::new(),
            order: BTreeSet::new(),
        }
    }

    /// Check the timestamp and record the nonce. Time never runs backwards here: the highest
    /// `now_ms` seen is used, so a clock step back cannot revive a swept nonce.
    ///
    /// # Errors
    /// [`AuthError::Skew`], [`AuthError::TooOld`], [`AuthError::Replay`] or
    /// [`AuthError::Limited`] (memory full).
    pub fn check(&mut self, ts_ms: u64, nonce: &[u8; 16], now_ms: u64) -> Result<(), AuthError> {
        let now = now_ms.max(self.high_ms);
        self.high_ms = now;
        check_time(ts_ms, now, self.skew_ms, self.started_ms)?;
        self.sweep(now);
        if self.seen.contains(nonce) {
            return Err(AuthError::Replay);
        }
        if self.seen.len() >= self.capacity {
            return Err(AuthError::Limited);
        }
        self.seen.insert(*nonce);
        self.order.insert((ts_ms, *nonce));
        Ok(())
    }

    /// Drop nonces whose timestamp can no longer pass the skew check.
    fn sweep(&mut self, now: u64) {
        while let Some(&(ts, n)) = self.order.first() {
            if ts.saturating_add(self.skew_ms) >= now {
                break;
            }
            self.order.pop_first();
            self.seen.remove(&n);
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

impl<S: Send + Sync> FromRequestParts<S> for AuthedKey {
    type Rejection = Response;

    async fn from_request_parts(parts: &mut Parts, _state: &S) -> Result<Self, Self::Rejection> {
        parts
            .extensions
            .get::<AuthedKey>()
            .copied()
            .ok_or_else(|| error_response(AuthError::BadSignature, SystemClock.now_ms()))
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
    by_key: KeyedLimiter<[u8; 32]>,
    client_header: Option<HeaderName>,
    proxy_source: Option<IpAddr>,
}

impl Auth {
    /// Build from config. The process start time is taken from `clock` now.
    ///
    /// # Errors
    /// [`ConfigError`] if the config is invalid or the trusted header / proxy address do not parse.
    pub fn new(
        config: &Config,
        clock: Arc<dyn Clock>,
        keys: Arc<dyn KeyLookup>,
        bans: Arc<dyn BanCheck>,
    ) -> Result<Self, ConfigError> {
        config.validate()?;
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
        if proxy_source.is_some() && client_header.is_none() {
            return Err(ConfigError(
                "trusted_proxy_source needs trusted_client_header".into(),
            ));
        }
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
            nonces: Mutex::new(NonceWindow::new(skew_ms, started_ms)),
            by_addr: KeyedLimiter::new(
                f64::from(config.auth_addr_per_s),
                f64::from(config.auth_addr_burst),
                ADDR_LIMITER_KEYS,
            ),
            by_key: KeyedLimiter::new(
                f64::from(config.auth_key_per_s),
                f64::from(config.auth_key_burst),
                KEY_LIMITER_KEYS,
            ),
            client_header,
            proxy_source,
        })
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

    /// Process start time in ms; earlier timestamps are refused.
    #[must_use]
    pub fn started_ms(&self) -> u64 {
        self.started_ms
    }

    /// Check a nonce for a request verified elsewhere (e.g. `register` with
    /// [`verify_with_key`]); call only after the signature was verified.
    ///
    /// # Errors
    /// As [`NonceWindow::check`].
    pub fn check_nonce(&self, ts_ms: u64, nonce: &[u8; 16]) -> Result<(), AuthError> {
        let now = self.now_ms();
        self.nonces
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .check(ts_ms, nonce, now)
    }

    /// The address used for the per-address bucket: the connection's peer, or the trusted
    /// client header when configured (and, if a proxy source is set, only from that peer).
    /// `None` without connection info: the server must be run with connect info; fail closed.
    fn client_addr(&self, headers: &HeaderMap, peer: Option<IpAddr>) -> Option<IpAddr> {
        let peer = peer?;
        if let Some(name) = &self.client_header {
            let trusted = self
                .proxy_source
                .is_none_or(|p| canon_ip(p) == canon_ip(peer));
            if trusted && let Some(ip) = header_ip(headers, name) {
                return Some(ip);
            }
        }
        Some(peer)
    }

    async fn check(&self, req: Request) -> Result<Request, AuthError> {
        let now = self.now_ms();
        // 1. Address bucket, before anything else is looked at.
        let peer = req
            .extensions()
            .get::<ConnectInfo<SocketAddr>>()
            .map(|c| c.0.ip());
        let addr = self
            .client_addr(req.headers(), peer)
            .ok_or(AuthError::Limited)?;
        if !self.by_addr.allow(&bucket_ip(addr), now, 1.0) {
            return Err(AuthError::Limited);
        }
        // 2. Size and parse.
        let (parts, body) = req.into_parts();
        let h = SignedHeaders::parse(&parts.headers).ok_or(AuthError::BadSignature)?;
        let declared = parts
            .headers
            .get(header::CONTENT_LENGTH)
            .and_then(|v| v.to_str().ok())
            .and_then(|v| v.parse::<u64>().ok());
        if declared.is_some_and(|n| n > u64::try_from(self.body_limit).unwrap_or(u64::MAX)) {
            return Err(AuthError::TooLarge);
        }
        let bytes = to_bytes(body, self.body_limit)
            .await
            .map_err(|_| AuthError::TooLarge)?;
        check_time(h.ts, now, self.skew_ms, self.started_ms)?;
        // 3. Key lookup.
        let key = self.keys.known(&h.key_id).ok_or(AuthError::UnknownKey)?;
        // 4. Verify.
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
        verify_with_key(&msg, &key, &h.sig)?;
        // 5. Replay, ban, per-key limit.
        self.nonces
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .check(h.ts, &h.nonce, now)?;
        if self.bans.banned(&key) {
            return Err(AuthError::Banned);
        }
        if !self.by_key.allow(&key, now, 1.0) {
            return Err(AuthError::Limited);
        }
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
        Err(e) => error_response(e, auth.now_ms()),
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
fn hex_array<const N: usize>(s: &str) -> Option<[u8; N]> {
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

/// Bucket key: IPv4 as is, IPv6 by its /64 (one end site holds a whole /64).
fn bucket_ip(ip: IpAddr) -> IpAddr {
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
