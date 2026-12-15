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
/// Default skew in ms.
const SKEW: u64 = 60_000;
/// Process start in the tests: requests at T0 are just past the post-start window.
const START: u64 = T0 - SKEW - 1000;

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
    auth: Arc<Auth>,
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
        // The registration network tiers have their own tests (tests/register.rs); here every
        // test address sits in one /24.
        auth_register_per_24_per_s: 1000,
        auth_register_per_16_per_s: 1000,
        ..Config::default()
    }
}

fn router(auth: Arc<Auth>) -> Router {
    Router::new()
        .route("/v1/echo", post(echo))
        .route("/v1/listings", get(echo))
        .route_layer(from_fn_with_state(auth.clone(), require_signed))
        .with_state(auth)
}

fn new_auth(
    config: &Config,
    clock: &Arc<TestClock>,
    keys: &Arc<Counting>,
    bans: Arc<dyn BanCheck>,
) -> Arc<Auth> {
    Arc::new(
        Auth::new(
            config,
            clock.clone() as Arc<dyn Clock>,
            keys.clone() as Arc<dyn KeyLookup>,
            bans,
        )
        .unwrap(),
    )
}

/// Process starts at START; the clock is then moved to T0, past the post-start window.
fn env_with(config: Config, bans: Arc<dyn BanCheck>) -> Env {
    let clock = Arc::new(TestClock::new(START));
    let key = sk(7);
    let mem = MemoryKeys::default();
    mem.insert(key.verifying_key().to_bytes());
    mem.insert(sk(8).verifying_key().to_bytes());
    let keys = Arc::new(Counting {
        inner: mem,
        calls: AtomicUsize::new(0),
    });
    let auth = new_auth(&config, &clock, &keys, bans);
    clock.advance(T0 - START);
    Env {
        app: router(auth.clone()),
        auth,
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
    // Within the 60 s skew, but not after process start + skew: the nonce memory of the
    // previous process is gone, so this could be a replay of a request it accepted (its
    // timestamp may have been up to one skew ahead of the old process's clock).
    let mut e = env();
    assert_eq!(T0 - 1000, START + SKEW);
    let r = e.post(b"x", T0 - 1000);
    let lookups = e.lookups();
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(server_time(&resp), T0);
    assert_eq!(e.lookups(), lookups, "time is checked before key lookup");
    let j = body_json(resp).await;
    assert_eq!(j["error"], "clock");
    assert_eq!(j["server_ms"], T0);

    let r = e.post(b"x", T0 - 999);
    assert_eq!(e.send(r).await.status(), StatusCode::OK);

    let mut w = NonceWindow::new(SKEW, T0);
    assert_eq!(w.check(T0 - 1, &[1; 16], T0 + 5), Err(AuthError::TooOld));
    assert_eq!(
        w.check(T0 + SKEW, &[1; 16], T0 + SKEW + 5),
        Err(AuthError::TooOld)
    );
    assert_eq!(w.check(T0 + SKEW + 1, &[1; 16], T0 + SKEW + 5), Ok(()));
}

#[tokio::test]
async fn replay_after_restart_with_future_timestamp_refused() {
    // Process A accepts a request stamped 55 s in the future (inside the skew).
    let mut e = env();
    let key = e.sk.clone();
    let n = e.nonce();
    let t = e.now();
    let mk = |e: &Env| {
        e.raw(
            &key,
            AUD,
            "POST",
            "/v1/echo",
            "/v1/echo",
            b"x",
            b"x",
            t + 55_000,
            n,
        )
    };
    assert_eq!(e.send(mk(&e)).await.status(), StatusCode::OK);
    assert_eq!(
        e.send(mk(&e)).await.status(),
        StatusCode::UNAUTHORIZED,
        "A remembers it"
    );
    // Process B starts 5 s later with an empty nonce memory: the captured request is refused.
    e.clock.advance(5_000);
    let b = router(new_auth(&cfg(), &e.clock, &e.keys, Arc::new(NoBans)));
    let resp = b.clone().oneshot(mk(&e)).await.unwrap();
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(server_time(&resp), t + 5_000);
    assert_eq!(body_json(resp).await["error"], "clock");
    // Honest requests work again once B is one skew past its start.
    e.clock.advance(SKEW + 1);
    let r = e.post(b"x", e.now());
    assert_eq!(b.oneshot(r).await.unwrap().status(), StatusCode::OK);
}

#[tokio::test]
async fn hostile_key_flooding_nonces_gets_429_while_honest_key_succeeds() {
    let mut e = env();
    let hostile = sk(8);
    let mut limited = 0;
    for _ in 0..100 {
        let n = e.nonce();
        let mut r = e.raw(
            &hostile,
            AUD,
            "POST",
            "/v1/echo",
            "/v1/echo",
            b"x",
            b"x",
            e.now(),
            n,
        );
        r.extensions_mut().insert(ConnectInfo(addr(3)));
        if e.send(r).await.status() == StatusCode::TOO_MANY_REQUESTS {
            limited += 1;
        }
    }
    assert_eq!(limited, 100 - 40, "the per-key burst is 40");
    // Refused requests store no nonce: ban and per-key bucket run before the insert.
    assert_eq!(e.auth.remembered_nonces(), 40);
    assert!(e.auth.remembered_nonces() <= cfg().auth_nonce_quota_per_key());
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
}

#[test]
fn per_key_nonce_quota_keeps_the_global_cap_out_of_reach() {
    let c = Config::default();
    // per-key rate x skew window x 2 (future timestamps live up to two skews) + burst.
    assert_eq!(c.auth_nonce_quota_per_key(), 10 * 60 * 2 + 40);
    assert!(c.auth_nonce_quota_per_key() * 4 <= auth::DEFAULT_NONCE_CAPACITY);
    let (a, b) = ([1u8; 32], [2u8; 32]);
    let mut w = NonceWindow::with_limits(SKEW, 0, 10, 3);
    for i in 0..3u8 {
        assert_eq!(w.check_key(&a, T0, &[i; 16], T0), Ok(()));
    }
    assert_eq!(w.check_key(&a, T0, &[50; 16], T0), Err(AuthError::Limited));
    assert_eq!(w.len(), 3, "one key holds at most its quota");
    assert_eq!(w.check_key(&b, T0, &[60; 16], T0), Ok(()));
    // The quota frees up as the key's nonces expire.
    assert_eq!(
        w.check_key(&a, T0 + SKEW + 1, &[51; 16], T0 + SKEW + 1),
        Ok(())
    );
}

#[tokio::test]
async fn global_bucket_stops_verify_flood_and_refills() {
    let config = Config {
        auth_global_burst: 5,
        auth_global_per_s: 1,
        ..cfg()
    };
    let mut e = env_with(config, Arc::new(NoBans));
    let kid = key_id(&e.sk.verifying_key().to_bytes());
    for i in 0..8u8 {
        let n = e.nonce();
        let mut r = Request::builder()
            .method("POST")
            .uri("/v1/echo")
            .header(auth::HDR_KEY_ID, hex(&kid))
            .header(auth::HDR_TS, e.now().to_string())
            .header(auth::HDR_NONCE, hex(&n))
            .header(auth::HDR_SIG, hex(&[0x55; 64]))
            .body(Body::from("x"))
            .unwrap();
        r.extensions_mut().insert(ConnectInfo(addr(10 + i)));
        let want = if i < 5 {
            StatusCode::UNAUTHORIZED
        } else {
            StatusCode::TOO_MANY_REQUESTS
        };
        assert_eq!(e.send(r).await.status(), want, "flood request {i}");
    }
    assert_eq!(e.lookups(), 5, "no lookup once the global bucket is empty");
    assert_eq!(e.auth.verifies(), 5, "no verify once the global bucket is empty");
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::TOO_MANY_REQUESTS);
    e.clock.advance(1000);
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn ipv6_slash48_bucket_limits_64_cycling() {
    let config = Config {
        auth_addr_burst: 1,
        auth_addr_per_s: 1,
        auth_addr48_burst: 3,
        auth_addr48_per_s: 1,
        ..cfg()
    };
    let mut e = env_with(config, Arc::new(NoBans));
    let a = |sub: u16, net: u16| {
        SocketAddr::new(
            IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb8, net, sub, 0, 0, 0, 1)),
            1,
        )
    };
    for sub in 0..6u16 {
        let mut r = e.post(b"x", e.now());
        r.extensions_mut().insert(ConnectInfo(a(sub, 1)));
        let want = if sub < 3 {
            StatusCode::OK
        } else {
            StatusCode::TOO_MANY_REQUESTS
        };
        assert_eq!(e.send(r).await.status(), want, "/64 number {sub}");
    }
    let mut r = e.post(b"x", e.now());
    r.extensions_mut().insert(ConnectInfo(a(0, 2)));
    assert_eq!(e.send(r).await.status(), StatusCode::OK, "another /48");
}

#[tokio::test]
async fn clock_step_forward_and_back_recovers_without_restart() {
    let mut e = env();
    let key = e.sk.clone();
    let n1 = e.nonce();
    let first = |e: &Env| {
        e.raw(
            &key, AUD, "POST", "/v1/echo", "/v1/echo", b"x", b"x", T0, n1,
        )
    };
    assert_eq!(e.send(first(&e)).await.status(), StatusCode::OK);
    // The server clock jumps 10 minutes ahead.
    e.clock.advance(600_000);
    let r = e.post(b"x", T0 + 1000);
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(server_time(&resp), T0 + 600_000);
    assert_eq!(
        body_json(resp).await["server_ms"],
        T0 + 600_000,
        "the time actually compared"
    );
    let r = e.post(b"x", e.now());
    assert_eq!(
        e.send(r).await.status(),
        StatusCode::OK,
        "a corrected client works"
    );
    // ...and is set back to the real time: honest requests work again.
    e.clock.set(T0 + 2000);
    let r = e.post(b"x", T0 + 2000);
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    // A nonce swept while the clock was ahead cannot be replayed.
    assert_eq!(e.send(first(&e)).await.status(), StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn time_is_checked_before_the_body_is_read() {
    let mut e = env();
    let big = vec![b'a'; Config::default().body_limit_bytes + 1];
    let mut r = e.post(&big, e.now() - 600_000);
    r.headers_mut().remove(axum::http::header::CONTENT_LENGTH);
    let (parts, _) = r.into_parts();
    let chunk: Result<Bytes, std::io::Error> = Ok(Bytes::from(big));
    let r = Request::from_parts(
        parts,
        Body::from_stream(futures_util::stream::iter([chunk])),
    );
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(body_json(resp).await["error"], "clock");
}

#[test]
fn localhost_audience_refused() {
    let clock = Arc::new(TestClock::new(T0));
    let keys = Arc::new(Counting {
        inner: MemoryKeys::default(),
        calls: AtomicUsize::new(0),
    });
    let mk = |c: &Config| {
        Auth::new(
            c,
            clock.clone() as Arc<dyn Clock>,
            keys.clone() as Arc<dyn KeyLookup>,
            Arc::new(NoBans),
        )
    };
    assert!(mk(&Config::default()).is_err());
    assert!(mk(&cfg()).is_ok());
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
    let gate = e.auth.gate_register(addr(1).ip()).unwrap();
    assert_eq!(
        auth::verify_with_key(gate, &msg, &identity, &sig).err(),
        Some(AuthError::BadSignature)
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
    let verifies = e.auth.verifies();
    let big = vec![b'a'; limit + 1];
    let mut r = e.post(&big, e.now());
    r.headers_mut().insert(axum::http::header::CONTENT_LENGTH, big.len().into());
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::PAYLOAD_TOO_LARGE);
    assert_eq!(server_time(&resp), e.now());
    assert_eq!(e.lookups(), before, "a declared oversize body: no key lookup");
    assert_eq!(e.auth.verifies(), verifies, "no verification for an oversized body");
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
    assert_eq!(e.lookups(), before + 1, "a streamed oversize body is found while reading: one lookup");
    assert_eq!(e.auth.verifies(), verifies, "no verification for a streamed oversized body");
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
    let e = env();
    let app: Router = Router::new()
        .route("/v1/echo", post(echo))
        .with_state(e.auth.clone());
    let r = Request::builder()
        .method("POST")
        .uri("/v1/echo")
        .body(Body::from("x"))
        .unwrap();
    let resp = app.oneshot(r).await.unwrap();
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(
        server_time(&resp),
        T0,
        "the injected clock, not the system clock"
    );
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
    let mut w = NonceWindow::with_capacity(60_000, 0, 4);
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
    let e = env();
    let gate = e.auth.gate_register(addr(1).ip()).unwrap();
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
    let proven = auth::verify_with_key(gate, &msg, &pk, &sig).unwrap();
    assert_eq!(proven.key(), &pk);
    assert_eq!(e.auth.check_nonce(proven, T0, &[1; 16]), Ok(pk));
    // A second attempt needs a new gate and a new proof; the nonce is then a replay.
    let gate = e.auth.gate_register(addr(1).ip()).unwrap();
    let proven = auth::verify_with_key(gate, &msg, &pk, &sig).unwrap();
    assert_eq!(
        e.auth.check_nonce(proven, T0, &[1; 16]),
        Err(AuthError::Replay)
    );
    let mut bad = sig;
    bad[63] ^= 0x10;
    let gate = e.auth.gate_register(addr(1).ip()).unwrap();
    assert_eq!(
        auth::verify_with_key(gate, &msg, &pk, &bad).err(),
        Some(AuthError::BadSignature)
    );
}

#[tokio::test]
async fn clock_stepped_back_after_sweeping_while_ahead_is_refused_until_floor_or_restart() {
    // Pins the accepted, replay-safe behaviour (see RUNBOOK.md "Clock"): traffic swept while the
    // clock was ahead raises the floor; after a step back honest requests get 401 clock until
    // real time passes the floor, or the process is restarted.
    let mut e = env();
    e.clock.advance(600_000);
    let ahead = e.now();
    let r = e.post(b"x", ahead);
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    e.clock.advance(SKEW + 1);
    let r = e.post(b"x", e.now());
    assert_eq!(
        e.send(r).await.status(),
        StatusCode::OK,
        "this one sweeps the first"
    );
    // Step back to the real time.
    e.clock.set(T0 + 2000);
    let r = e.post(b"x", e.now());
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(body_json(resp).await["error"], "clock");
    // Recovery 1: real time passes the floor.
    e.clock.set(ahead + 1);
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    // Recovery 2: a restart after the step back (after its warm-up).
    e.clock.set(T0 + 2000);
    let b = router(new_auth(&cfg(), &e.clock, &e.keys, Arc::new(NoBans)));
    e.clock.advance(SKEW + 1);
    let r = e.post(b"x", e.now());
    assert_eq!(b.oneshot(r).await.unwrap().status(), StatusCode::OK);
}

#[tokio::test]
async fn warm_up_answer_carries_retry_after() {
    let clock = Arc::new(TestClock::new(START));
    let keys = Arc::new(Counting {
        inner: MemoryKeys::default(),
        calls: AtomicUsize::new(0),
    });
    let key = sk(7);
    keys.inner.insert(key.verifying_key().to_bytes());
    let auth = new_auth(&cfg(), &clock, &keys, Arc::new(NoBans));
    let mut e = Env {
        app: router(auth.clone()),
        auth,
        clock,
        keys,
        sk: key,
        nonce_ctr: 0,
    };
    e.clock.advance(5_000);
    let r = e.post(b"x", e.now());
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(resp.headers().get("retry-after").unwrap(), "56");
    assert_eq!(body_json(resp).await["error"], "clock");
    e.clock.advance(56_000);
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    // A wrong client clock after warm-up gets no Retry-After.
    let r = e.post(b"x", e.now() - 600_000);
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert!(resp.headers().get("retry-after").is_none());
}

#[test]
fn register_gate_applies_address_and_registration_buckets() {
    let config = Config {
        auth_register_burst: 3,
        auth_register_per_s: 1,
        ..cfg()
    };
    let e = env_with(config, Arc::new(NoBans));
    for i in 0..3u8 {
        assert!(e.auth.gate_register(addr(20 + i).ip()).is_ok());
    }
    assert_eq!(
        e.auth.gate_register(addr(30).ip()).err(),
        Some(AuthError::Limited),
        "global registration bucket"
    );
    e.clock.advance(1000);
    assert!(e.auth.gate_register(addr(31).ip()).is_ok());
    // The address bucket applies too.
    let config = Config {
        auth_addr_burst: 1,
        auth_addr_per_s: 1,
        ..cfg()
    };
    let e = env_with(config, Arc::new(NoBans));
    assert!(e.auth.gate_register(addr(1).ip()).is_ok());
    assert_eq!(
        e.auth.gate_register(addr(1).ip()).err(),
        Some(AuthError::Limited)
    );
}

// `fresh_keypair_flood_cannot_fill_the_window` moved to the unit tests in `src/auth.rs`: it needs
// a `KeyProven` without paying for thousands of real signatures.

#[test]
fn nonce_window_caps_the_share_of_new_keys() {
    let mut w = NonceWindow::with_limits(SKEW, 0, 20, 5).new_key_share_pct(25);
    for i in 0..5u8 {
        assert_eq!(w.check_new_key(&[i; 32], T0, &[i; 16], T0), Ok(()));
    }
    assert_eq!(
        w.check_new_key(&[9; 32], T0, &[9; 16], T0),
        Err(AuthError::Limited)
    );
    for i in 0..5u8 {
        assert_eq!(w.check_key(&[100; 32], T0, &[100 + i; 16], T0), Ok(()));
    }
    assert_eq!(w.len(), 10);
    // The share frees up when the new keys' nonces expire.
    assert_eq!(
        w.check_new_key(&[9; 32], T0 + SKEW + 1, &[9; 16], T0 + SKEW + 1),
        Ok(())
    );
}

/// Finding F1: failed verifications (an unknown key id or a bad signature) are charged to the
/// source, before the global bucket, never to the key they name; a source past its allowance
/// gets 429 for the rest of the second while the named key and other sources are served.
#[tokio::test]
async fn failed_verifications_are_charged_to_the_source_only() {
    let config = Config { auth_fail_per_src_per_s: 3, auth_fail_per_48_per_s: 100, auth_fail_per_32_per_s: 100, ..cfg() };
    let mut e = env_with(config, Arc::new(NoBans));
    let kid = key_id(&e.sk.verifying_key().to_bytes());
    // Two bad signatures and one unknown key id use up the source's three failures.
    for _ in 0..2 {
        let r = forged(&mut e, &kid, addr(1));
        assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
    }
    let r = forged(&mut e, &[0xee; 8], addr(1));
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED, "unknown key id");
    let r = forged(&mut e, &kid, addr(1));
    assert_eq!(e.send(r).await.status(), StatusCode::TOO_MANY_REQUESTS, "the source is past its failures");
    // The named key, from its own address, is not locked out.
    let mut r = e.post(b"x", e.now());
    r.extensions_mut().insert(ConnectInfo(addr(2)));
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    // The next second the source may try again.
    e.clock.advance(1000);
    let r = forged(&mut e, &kid, addr(1));
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
}

/// A request naming key id `kid` with a junk signature, from `from`.
fn forged(e: &mut Env, kid: &[u8], from: SocketAddr) -> Request<Body> {
    let n = e.nonce();
    let mut r = Request::builder()
        .method("POST")
        .uri("/v1/echo")
        .header(auth::HDR_KEY_ID, hex(kid))
        .header(auth::HDR_TS, e.now().to_string())
        .header(auth::HDR_NONCE, hex(&n))
        .header(auth::HDR_SIG, hex(&[0x55; 64]))
        .body(Body::from("x"))
        .unwrap();
    r.extensions_mut().insert(ConnectInfo(from));
    r
}

/// Status, headers (names and values) and body of an answer.
async fn answer(resp: Response) -> (StatusCode, Vec<(String, String)>, Bytes) {
    let status = resp.status();
    let mut h: Vec<(String, String)> = resp
        .headers()
        .iter()
        .map(|(k, v)| (k.to_string(), v.to_str().unwrap().to_string()))
        .collect();
    h.sort();
    let b = axum::body::to_bytes(resp.into_body(), 1 << 16).await.unwrap();
    (status, h, b)
}

/// Anti-enumeration: an unknown key id and a registered key id with a bad signature get the
/// same answer: status, headers and body.
#[tokio::test]
async fn unknown_key_and_bad_signature_answer_identically() {
    let mut e = env();
    let kid = key_id(&e.sk.verifying_key().to_bytes());
    let r = forged(&mut e, &kid, addr(1));
    let known = answer(e.send(r).await).await;
    let r = forged(&mut e, &[0xee; 8], addr(2));
    let unknown = answer(e.send(r).await).await;
    assert_eq!(known.0, StatusCode::UNAUTHORIZED);
    assert_eq!(known, unknown);
}

/// Anti-enumeration: with the global verify bucket empty, a request naming an unknown key id
/// gets the same 429 as one naming a registered key (the bucket is taken before the lookup
/// result shows).
#[tokio::test]
async fn empty_global_bucket_hides_whether_a_key_exists() {
    let config = Config { auth_global_burst: 2, auth_global_per_s: 1, ..cfg() };
    let mut e = env_with(config, Arc::new(NoBans));
    for _ in 0..2 {
        let r = e.post(b"x", e.now());
        assert_eq!(e.send(r).await.status(), StatusCode::OK);
    }
    let kid = key_id(&e.sk.verifying_key().to_bytes());
    let r = forged(&mut e, &kid, addr(1));
    let known = answer(e.send(r).await).await;
    let r = forged(&mut e, &[0xee; 8], addr(2));
    let unknown = answer(e.send(r).await).await;
    assert_eq!(known.0, StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(known, unknown);
}

/// Review C1: every attempt is charged to its source while in flight and refunded when its
/// signature verifies, so a busy honest address is not limited by its own successes.
#[tokio::test]
async fn successful_requests_are_refunded_to_the_source() {
    let config = Config { auth_fail_per_src_per_s: 3, ..cfg() };
    let mut e = env_with(config, Arc::new(NoBans));
    for i in 0..20 {
        let r = e.post(b"x", e.now());
        assert_eq!(e.send(r).await.status(), StatusCode::OK, "request {i} of one second");
    }
    // Three failures still use up the allowance.
    let kid = key_id(&e.sk.verifying_key().to_bytes());
    for _ in 0..3 {
        let r = forged(&mut e, &kid, addr(1));
        assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
    }
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::TOO_MANY_REQUESTS);
}

/// Fix round 3: only an accepted request is refunded. A replayed nonce or a banned key costs a
/// verify and a global token, so it stays charged to its source like a failure.
#[tokio::test]
async fn replays_and_banned_keys_stay_charged_to_the_source() {
    let config = Config { auth_fail_per_src_per_s: 3, ..cfg() };
    let mut e = env_with(config.clone(), Arc::new(NoBans));
    let n = e.nonce();
    let (sk, ts) = (e.sk.clone(), e.now());
    let replay = |e: &Env| e.raw(&sk, AUD, "POST", "/v1/echo", "/v1/echo", b"x", b"x", ts, n);
    assert_eq!(e.send(replay(&e)).await.status(), StatusCode::OK);
    for _ in 0..3 {
        assert_eq!(e.send(replay(&e)).await.status(), StatusCode::UNAUTHORIZED, "replay");
    }
    assert_eq!(e.send(replay(&e)).await.status(), StatusCode::TOO_MANY_REQUESTS, "replays are charged");
    let mut e = env_with(config, Arc::new(BanAll));
    for _ in 0..3 {
        let r = e.post(b"x", e.now());
        assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED, "banned");
    }
    let r = e.post(b"x", e.now());
    assert_eq!(e.send(r).await.status(), StatusCode::TOO_MANY_REQUESTS, "a banned key's requests are charged");
}

/// Fix round 3: CGNAT (100.64.0.0/10, e.g. Tailscale) counts as shared only when configured.
#[test]
fn shared_peer_is_loopback_and_rfc1918_unless_cgnat_is_configured() {
    use skypc_server::auth::shared_peer;
    let ip = |s: &str| s.parse::<IpAddr>().unwrap();
    for s in ["127.0.0.1", "10.1.2.3", "172.16.0.1", "192.168.0.1", "::1", "fd12::1", "::ffff:10.0.0.1"] {
        assert!(shared_peer(ip(s), false), "{s}");
    }
    for s in ["100.64.0.1", "100.127.255.1", "169.254.1.1", "8.8.8.8", "2001:db8::1", "fe80::1"] {
        assert!(!shared_peer(ip(s), false), "{s}");
    }
    assert!(shared_peer(ip("100.100.1.1"), true));
    assert!(!shared_peer(ip("100.128.0.1"), true));
}
