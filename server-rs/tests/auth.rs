//! Signed requests: canonical string, nonce window, and the `require_signed` middleware.
// Test helpers outside #[test] fns are not covered by clippy.toml's allow-*-in-tests.
#![allow(clippy::unwrap_used, clippy::indexing_slicing)]

use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr};
use std::sync::Arc;
use std::sync::atomic::{AtomicUsize, Ordering};

use axum::Router;
use axum::body::{Body, Bytes, to_bytes};
use axum::extract::ConnectInfo;
use axum::http::{Request, StatusCode};
use axum::middleware::from_fn_with_state;
use axum::response::Response;
use axum::routing::{get, post};
use ed25519_dalek::{Signature, Signer, SigningKey, Verifier, VerifyingKey};
use skypc_server::auth::{
    self, Auth, AuthError, AuthedKey, BanCheck, KeyLookup, MemoryKeys, NoBans, NonceWindow,
    canonical, key_id, require_signed,
};
use skypc_server::{Clock, Config, TestClock};
use tower::ServiceExt;

const T0: u64 = 1_800_000_000_000;
const AUD: &str = "online.skypc.test";

/// Key lookup that counts calls, to prove which checks run before it.
struct Counting {
    inner: MemoryKeys,
    calls: AtomicUsize,
}

impl KeyLookup for Counting {
    fn known(&self, id: &[u8; 8]) -> Option<[u8; 32]> {
        self.calls.fetch_add(1, Ordering::SeqCst);
        self.inner.known(id)
    }
}

struct BanAll;
impl BanCheck for BanAll {
    fn banned(&self, _key: &[u8; 32]) -> bool {
        true
    }
}

struct Env {
    app: Router,
    clock: Arc<TestClock>,
    keys: Arc<Counting>,
    sk: SigningKey,
    nonce_ctr: u8,
}

fn sk(seed: u8) -> SigningKey {
    SigningKey::from_bytes(&[seed; 32])
}

fn cfg() -> Config {
    Config {
        audience: AUD.to_string(),
        ..Config::default()
    }
}

fn env_with(config: Config, bans: Arc<dyn BanCheck>) -> Env {
    let clock = Arc::new(TestClock::new(T0));
    let key = sk(7);
    let mem = MemoryKeys::default();
    mem.insert(key.verifying_key().to_bytes());
    let keys = Arc::new(Counting {
        inner: mem,
        calls: AtomicUsize::new(0),
    });
    let auth = Arc::new(
        Auth::new(
            &config,
            clock.clone() as Arc<dyn Clock>,
            keys.clone() as Arc<dyn KeyLookup>,
            bans,
        )
        .unwrap(),
    );
    let app = Router::new()
        .route("/v1/echo", post(echo))
        .route("/v1/listings", get(echo))
        .route_layer(from_fn_with_state(auth, require_signed));
    Env {
        app,
        clock,
        keys,
        sk: key,
        nonce_ctr: 0,
    }
}

fn env() -> Env {
    env_with(cfg(), Arc::new(NoBans))
}

async fn echo(AuthedKey(k): AuthedKey, body: Bytes) -> String {
    format!("{}:{}", hex(&k), body.len())
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn addr(last: u8) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(198, 51, 100, last)), 40000)
}

impl Env {
    fn nonce(&mut self) -> [u8; 16] {
        self.nonce_ctr += 1;
        [self.nonce_ctr; 16]
    }

    /// A request signed over `signed_pq`/`signed_body` but sent with `pq`/`body`.
    #[allow(clippy::too_many_arguments)]
    fn raw(
        &self,
        key: &SigningKey,
        aud: &str,
        method: &str,
        signed_pq: &str,
        pq: &str,
        signed_body: &[u8],
        body: &[u8],
        ts: u64,
        nonce: [u8; 16],
    ) -> Request<Body> {
        let kid = key_id(&key.verifying_key().to_bytes());
        let msg = canonical(aud, method, signed_pq, signed_body, ts, &nonce, &kid);
        let sig = key.sign(&msg).to_bytes();
        let mut r = Request::builder()
            .method(method)
            .uri(pq)
            .header(auth::HDR_KEY_ID, hex(&kid))
            .header(auth::HDR_TS, ts.to_string())
            .header(auth::HDR_NONCE, hex(&nonce))
            .header(auth::HDR_SIG, hex(&sig))
            .body(Body::from(body.to_vec()))
            .unwrap();
        r.extensions_mut().insert(ConnectInfo(addr(1)));
        r
    }

    fn post(&mut self, body: &[u8], ts: u64) -> Request<Body> {
        let n = self.nonce();
        self.raw(
            &self.sk.clone(),
            AUD,
            "POST",
            "/v1/echo",
            "/v1/echo",
            body,
            body,
            ts,
            n,
        )
    }

    fn now(&self) -> u64 {
        self.clock.now_ms()
    }

    async fn send(&self, r: Request<Body>) -> Response {
        self.app.clone().oneshot(r).await.unwrap()
    }

    fn lookups(&self) -> usize {
        self.keys.calls.load(Ordering::SeqCst)
    }
}

async fn body_json(r: Response) -> serde_json::Value {
    let b = to_bytes(r.into_body(), 1 << 20).await.unwrap();
    serde_json::from_slice(&b).unwrap()
}

fn server_time(r: &Response) -> u64 {
    r.headers()
        .get(auth::HDR_SERVER_TIME)
        .unwrap()
        .to_str()
        .unwrap()
        .parse()
        .unwrap()
}

#[tokio::test]
async fn valid_signature_accepted() {
    let mut e = env();
    let r = e.post(b"hello", e.now());
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::OK);
    let b = to_bytes(resp.into_body(), 1024).await.unwrap();
    assert_eq!(
        b,
        format!("{}:5", hex(&e.sk.verifying_key().to_bytes())).as_bytes()
    );
}

#[tokio::test]
async fn query_string_is_signed() {
    let mut e = env();
    let key = e.sk.clone();
    let n = e.nonce();
    let signed = "/v1/listings?build=abc&place=3";
    let r = e.raw(
        &key,
        AUD,
        "GET",
        signed,
        "/v1/listings?build=xyz&place=3",
        b"",
        b"",
        e.now(),
        n,
    );
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    let n = e.nonce();
    let r = e.raw(&key, AUD, "GET", signed, signed, b"", b"", e.now(), n);
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn replayed_nonce_rejected() {
    let mut e = env();
    let r1 = e.post(b"x", e.now());
    let key = e.sk.clone();
    let n = [e.nonce_ctr; 16];
    let r2 = e.raw(
        &key,
        AUD,
        "POST",
        "/v1/echo",
        "/v1/echo",
        b"x",
        b"x",
        e.now(),
        n,
    );
    assert_eq!(e.send(r1).await.status(), StatusCode::OK);
    e.clock.advance(1000);
    let resp = e.send(r2).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(server_time(&resp), e.now());
}

#[tokio::test]
async fn timestamp_before_process_start_rejected() {
    // Within the 60 s skew, but older than process start: the nonce memory of the previous
    // process is gone, so this could be a replay of a request it accepted.
    let mut e = env();
    let r = e.post(b"x", T0 - 1000);
    let lookups = e.lookups();
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(server_time(&resp), T0);
    assert_eq!(e.lookups(), lookups, "time is checked before key lookup");
    let j = body_json(resp).await;
    assert_eq!(j["error"], "clock");
    assert_eq!(j["server_ms"], T0);

    let mut w = NonceWindow::new(60_000, T0);
    assert_eq!(w.check(T0 - 1, &[1; 16], T0 + 5), Err(AuthError::TooOld));
    assert_eq!(w.check(T0, &[1; 16], T0 + 5), Ok(()));
}

#[tokio::test]
async fn clock_ten_minutes_off_gets_server_time_and_retry_works() {
    let mut e = env();
    e.clock.advance(3_600_000);
    let client_clock = e.now() - 600_000;
    let r = e.post(b"x", client_clock);
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    let hdr = server_time(&resp);
    assert_eq!(hdr, e.now());
    let j = body_json(resp).await;
    assert_eq!(j["error"], "clock");
    assert_eq!(j["server_ms"], hdr);
    // The client corrects its offset and retries with a fresh nonce.
    let offset = hdr as i64 - client_clock as i64;
    e.clock.advance(250);
    let corrected = (client_clock as i64 + 250 + offset) as u64;
    let r = e.post(b"x", corrected);
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    // Ten minutes ahead is refused just the same.
    let r = e.post(b"x", e.now() + 600_000);
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
    assert!(matches!(
        NonceWindow::new(60_000, 0).check(T0 + 600_000, &[9; 16], T0),
        Err(AuthError::Skew { server_ms: T0 })
    ));
}

#[tokio::test]
async fn non_strict_signature_rejected() {
    // Small-order public key (the identity point) with R = identity and S = 0: the cofactorless
    // equation [S]B = R + [k]A holds for every message, so plain `verify` accepts this forgery.
    let mut identity = [0u8; 32];
    identity[0] = 1;
    let mut sig = [0u8; 64];
    sig[0] = 1;
    let vk = VerifyingKey::from_bytes(&identity).unwrap();
    assert!(
        vk.verify(b"anything", &Signature::from_bytes(&sig)).is_ok(),
        "plain verify accepts it"
    );
    assert!(
        vk.verify_strict(b"anything", &Signature::from_bytes(&sig))
            .is_err()
    );

    let e = env();
    e.keys.inner.insert(identity);
    let ts = e.now();
    let kid = key_id(&identity);
    let mut r = Request::builder()
        .method("POST")
        .uri("/v1/echo")
        .header(auth::HDR_KEY_ID, hex(&kid))
        .header(auth::HDR_TS, ts.to_string())
        .header(auth::HDR_NONCE, hex(&[3; 16]))
        .header(auth::HDR_SIG, hex(&sig))
        .body(Body::from("x"))
        .unwrap();
    r.extensions_mut().insert(ConnectInfo(addr(1)));
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);

    let msg = canonical(AUD, "POST", "/v1/echo", b"x", ts, &[3; 16], &kid);
    assert_eq!(
        auth::verify_with_key(&msg, &identity, &sig),
        Err(AuthError::BadSignature)
    );
}

#[tokio::test]
async fn wrong_audience_rejected() {
    let mut e = env();
    let key = e.sk.clone();
    let n = e.nonce();
    let r = e.raw(
        &key,
        "evil.example",
        "POST",
        "/v1/echo",
        "/v1/echo",
        b"x",
        b"x",
        e.now(),
        n,
    );
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn body_hash_tamper_rejected() {
    let mut e = env();
    let key = e.sk.clone();
    let n = e.nonce();
    let r = e.raw(
        &key,
        AUD,
        "POST",
        "/v1/echo",
        "/v1/echo",
        b"{\"a\":1}",
        b"{\"a\":2}",
        e.now(),
        n,
    );
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn method_is_signed() {
    let mut e = env();
    let key = e.sk.clone();
    let n = e.nonce();
    let mut r = e.raw(
        &key,
        AUD,
        "PUT",
        "/v1/echo",
        "/v1/echo",
        b"x",
        b"x",
        e.now(),
        n,
    );
    *r.method_mut() = axum::http::Method::POST;
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn oversized_body_refused_before_signature_verification() {
    let mut e = env();
    let limit = Config::default().body_limit_bytes;
    assert_eq!(limit, 64 * 1024);
    let ok = vec![b'a'; limit];
    let r = e.post(&ok, e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    let before = e.lookups();
    let big = vec![b'a'; limit + 1];
    let r = e.post(&big, e.now());
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::PAYLOAD_TOO_LARGE);
    assert_eq!(server_time(&resp), e.now());
    assert_eq!(
        e.lookups(),
        before,
        "no key lookup or verification for an oversized body"
    );
    // Without a Content-Length (streamed body) the limit still holds.
    let mut r = e.post(&big, e.now());
    r.headers_mut().remove(axum::http::header::CONTENT_LENGTH);
    let (parts, _) = r.into_parts();
    let chunk: Result<Bytes, std::io::Error> = Ok(Bytes::from(big));
    let r = Request::from_parts(
        parts,
        Body::from_stream(futures_util::stream::iter([chunk])),
    );
    assert_eq!(e.send(r).await.status(), StatusCode::PAYLOAD_TOO_LARGE);
    assert_eq!(e.lookups(), before);
}

#[tokio::test]
async fn address_bucket_exhaustion_returns_429_before_key_lookup() {
    let config = Config {
        auth_addr_burst: 3,
        auth_addr_per_s: 1,
        ..cfg()
    };
    let mut e = env_with(config, Arc::new(NoBans));
    for _ in 0..3 {
        let r = e.post(b"x", e.now());
        assert_eq!(e.send(r).await.status(), StatusCode::OK);
    }
    assert_eq!(e.lookups(), 3);
    // Even an unsigned, malformed request is refused by the bucket first.
    let mut r = Request::builder()
        .method("POST")
        .uri("/v1/echo")
        .body(Body::empty())
        .unwrap();
    r.extensions_mut().insert(ConnectInfo(addr(1)));
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(server_time(&resp), e.now());
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(
        e.lookups(),
        3,
        "no key lookup once the address bucket is empty"
    );
    // Another address has its own bucket.
    let mut r = e.post(b"x", e.now());
    r.extensions_mut().insert(ConnectInfo(addr(2)));
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    // Refill after a second.
    e.clock.advance(1000);
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn ipv6_addresses_share_a_bucket_per_64() {
    let config = Config {
        auth_addr_burst: 1,
        auth_addr_per_s: 1,
        ..cfg()
    };
    let mut e = env_with(config, Arc::new(NoBans));
    let a = |last: u16| {
        SocketAddr::new(
            IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb8, 1, 2, 0, 0, 0, last)),
            1,
        )
    };
    let mut r = e.post(b"x", e.now());
    r.extensions_mut().insert(ConnectInfo(a(1)));
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    let mut r = e.post(b"x", e.now());
    r.extensions_mut().insert(ConnectInfo(a(2)));
    assert_eq!(e.send(r).await.status(), StatusCode::TOO_MANY_REQUESTS);
}

#[tokio::test]
async fn trusted_client_header_only_when_configured() {
    // Not configured: the header is ignored, the connection address counts.
    let config = Config {
        auth_addr_burst: 1,
        auth_addr_per_s: 1,
        ..cfg()
    };
    let mut e = env_with(config.clone(), Arc::new(NoBans));
    for (i, expect) in [(1u8, StatusCode::OK), (2, StatusCode::TOO_MANY_REQUESTS)] {
        let mut r = e.post(b"x", e.now());
        r.headers_mut().insert(
            "cf-connecting-ip",
            format!("203.0.113.{i}").parse().unwrap(),
        );
        assert_eq!(e.send(r).await.status(), expect);
    }
    // Configured with a proxy source: the header counts only from that peer.
    let config = Config {
        trusted_client_header: Some("CF-Connecting-IP".into()),
        trusted_proxy_source: Some("198.51.100.1".into()),
        ..config
    };
    let mut e = env_with(config, Arc::new(NoBans));
    for i in 1..=3u8 {
        let mut r = e.post(b"x", e.now());
        r.headers_mut().insert(
            "cf-connecting-ip",
            format!("203.0.113.{i}").parse().unwrap(),
        );
        assert_eq!(
            e.send(r).await.status(),
            StatusCode::OK,
            "distinct client {i}"
        );
    }
    // From another peer the header is not trusted: both requests land in that peer's bucket.
    for (i, expect) in [(4u8, StatusCode::OK), (5, StatusCode::TOO_MANY_REQUESTS)] {
        let mut r = e.post(b"x", e.now());
        r.extensions_mut().insert(ConnectInfo(addr(9)));
        r.headers_mut().insert(
            "cf-connecting-ip",
            format!("203.0.113.{i}").parse().unwrap(),
        );
        assert_eq!(e.send(r).await.status(), expect);
    }
}

#[tokio::test]
async fn unknown_key_bad_signature_and_ban_look_the_same() {
    let mut e = env();
    let stranger = sk(9);
    let n = e.nonce();
    let unknown = e.raw(
        &stranger,
        AUD,
        "POST",
        "/v1/echo",
        "/v1/echo",
        b"x",
        b"x",
        e.now(),
        n,
    );
    let r1 = e.send(unknown).await;
    let key = e.sk.clone();
    let n = e.nonce();
    let bad = e.raw(
        &key,
        AUD,
        "POST",
        "/v1/echo",
        "/v1/echo",
        b"x",
        b"y",
        e.now(),
        n,
    );
    let r2 = e.send(bad).await;
    let mut b = env_with(cfg(), Arc::new(BanAll));
    let banned = b.post(b"x", b.now());
    let r3 = b.send(banned).await;
    for r in [&r1, &r2, &r3] {
        assert_eq!(r.status(), StatusCode::UNAUTHORIZED);
        assert_eq!(server_time(r), T0);
    }
    let (j1, j2, j3) = (
        body_json(r1).await,
        body_json(r2).await,
        body_json(r3).await,
    );
    assert_eq!(j1, j2);
    assert_eq!(j1, j3);
    assert_eq!(j1["error"], "unauthorized");
}

#[tokio::test]
async fn missing_or_malformed_headers_rejected() {
    let mut e = env();
    let mut r = Request::builder()
        .method("POST")
        .uri("/v1/echo")
        .body(Body::from("x"))
        .unwrap();
    r.extensions_mut().insert(ConnectInfo(addr(1)));
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
    for (h, v) in [
        (auth::HDR_TS, "+1800000000000"),
        (auth::HDR_TS, "18e11"),
        (auth::HDR_NONCE, "00"),
        (auth::HDR_SIG, "zz"),
        (auth::HDR_KEY_ID, "0102030405060708090a"),
    ] {
        let mut r = e.post(b"x", e.now());
        r.headers_mut().insert(h, v.parse().unwrap());
        assert_eq!(
            e.send(r).await.status(),
            StatusCode::UNAUTHORIZED,
            "{h}={v}"
        );
    }
    // A duplicated header is refused rather than picking one.
    let mut r = e.post(b"x", e.now());
    let v = r.headers().get(auth::HDR_SIG).unwrap().clone();
    r.headers_mut().append(auth::HDR_SIG, v);
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn per_key_limit_after_verification() {
    let config = Config {
        auth_key_burst: 2,
        auth_key_per_s: 1,
        ..cfg()
    };
    let mut e = env_with(config, Arc::new(NoBans));
    for _ in 0..2 {
        let r = e.post(b"x", e.now());
        assert_eq!(e.send(r).await.status(), StatusCode::OK);
    }
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::TOO_MANY_REQUESTS);
}

#[tokio::test]
async fn handler_without_middleware_is_refused() {
    let app: Router = Router::new().route("/v1/echo", post(echo));
    let r = Request::builder()
        .method("POST")
        .uri("/v1/echo")
        .body(Body::from("x"))
        .unwrap();
    let resp = app.oneshot(r).await.unwrap();
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
}

#[test]
fn canonical_binds_every_field() {
    let n = [5u8; 16];
    let k = [6u8; 8];
    let base = canonical(AUD, "POST", "/v1/a?b=c", b"body", 42, &n, &k);
    assert!(base.starts_with(b"SKYPC-REQ\0\x01"));
    let variants = [
        canonical("other", "POST", "/v1/a?b=c", b"body", 42, &n, &k),
        canonical(AUD, "GET", "/v1/a?b=c", b"body", 42, &n, &k),
        canonical(AUD, "POST", "/v1/a?b=d", b"body", 42, &n, &k),
        canonical(AUD, "POST", "/v1/a?b=c", b"bodY", 42, &n, &k),
        canonical(AUD, "POST", "/v1/a?b=c", b"body", 43, &n, &k),
        canonical(AUD, "POST", "/v1/a?b=c", b"body", 42, &[4; 16], &k),
        canonical(AUD, "POST", "/v1/a?b=c", b"body", 42, &n, &[7; 8]),
    ];
    for v in &variants {
        assert_ne!(v, &base);
    }
    // Length-prefixed fields: moving a byte across a field boundary changes the string.
    assert_ne!(
        canonical("ab", "c", "/", b"", 1, &n, &k),
        canonical("a", "bc", "/", b"", 1, &n, &k)
    );
}

#[test]
fn key_id_is_sha256_prefix() {
    let pk = sk(7).verifying_key().to_bytes();
    let id = key_id(&pk);
    use sha2::Digest;
    let d = sha2::Sha256::digest(pk);
    assert_eq!(&id[..], &d[..8]);
}

#[test]
fn nonce_window_sweeps_and_is_bounded() {
    let mut w = NonceWindow::with_capacity(60_000, T0, 4);
    for i in 0..4u8 {
        assert_eq!(w.check(T0 + 10, &[i; 16], T0 + 10), Ok(()));
    }
    assert_eq!(w.check(T0 + 10, &[0; 16], T0 + 10), Err(AuthError::Replay));
    // Full and nothing expired: refuse instead of forgetting a live nonce.
    assert_eq!(w.check(T0 + 10, &[9; 16], T0 + 10), Err(AuthError::Limited));
    assert_eq!(w.len(), 4);
    // After the window passes the old entries are swept.
    assert_eq!(w.check(T0 + 60_011, &[9; 16], T0 + 60_011), Ok(()));
    assert_eq!(w.len(), 1);
    // A clock that steps back does not resurrect swept nonces.
    assert!(w.check(T0 + 10, &[0; 16], T0 + 20).is_err());
}

#[test]
fn verify_with_key_accepts_proof_of_possession() {
    let key = sk(11);
    let pk = key.verifying_key().to_bytes();
    let msg = canonical(
        AUD,
        "POST",
        "/v1/register",
        b"{}",
        T0,
        &[1; 16],
        &key_id(&pk),
    );
    let sig = key.sign(&msg).to_bytes();
    assert_eq!(auth::verify_with_key(&msg, &pk, &sig), Ok(()));
    let mut bad = sig;
    bad[63] ^= 0x10;
    assert_eq!(
        auth::verify_with_key(&msg, &pk, &bad),
        Err(AuthError::BadSignature)
    );
}
