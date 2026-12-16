//! Registration over HTTP: challenge, proof of work, proof of possession, rename, delete.
// Test helpers outside #[test] fns are not covered by clippy.toml's allow-*-in-tests.
#![allow(clippy::unwrap_used, clippy::indexing_slicing, clippy::expect_used)]

use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::sync::Arc;

use axum::Router;
use axum::body::{Body, to_bytes};
use axum::extract::ConnectInfo;
use axum::http::{Request, StatusCode};
use axum::response::Response;
use ed25519_dalek::{Signer, SigningKey};
use serde_json::{Value, json};
use skypc_server::auth::{self, Auth, AuthError, RegisterGate, canonical, key_id};
use skypc_server::register::{Challenge, solve_pow};
use skypc_server::server::{AppState, router};
use skypc_server::store::Store;
use skypc_server::tags::TagError;
use skypc_server::{BanCheck, Clock, Config, KeyLookup, TestClock};
use tower::ServiceExt;

const T0: u64 = 1_800_000_000_000;
const AUD: &str = "online.skypc.test";
const SKEW: u64 = 60_000;
const START: u64 = T0 - SKEW - 1000;
const DAY: u64 = 86_400_000;

struct Env {
    app: Router,
    state: AppState,
    clock: Arc<TestClock>,
    store: Store,
    nonce_ctr: u32,
}

fn cfg() -> Config {
    Config {
        audience: AUD.to_string(),
        pow_base_difficulty: 6,
        // Most tests register several keys from one network at one instant.
        auth_register_per_24_per_s: 1000,
        auth_register_per_16_per_s: 1000,
        ..Config::default()
    }
}

fn env_with(config: &Config) -> Env {
    let clock = Arc::new(TestClock::new(START));
    let store = Store::open_configured(
        std::path::Path::new(":memory:"),
        clock.clone() as Arc<dyn Clock>,
        config,
    )
    .unwrap();
    let state = AppState::new(config, clock.clone() as Arc<dyn Clock>, store.clone()).unwrap();
    clock.advance(T0 - START);
    Env {
        app: router(state.clone()),
        state,
        clock,
        store,
        nonce_ctr: 0,
    }
}

fn env() -> Env {
    env_with(&cfg())
}

fn sk(seed: u8) -> SigningKey {
    SigningKey::from_bytes(&[seed; 32])
}

fn pk(key: &SigningKey) -> [u8; 32] {
    key.verifying_key().to_bytes()
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn addr(last: u8) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(198, 51, 100, last)), 40000)
}

async fn body_json(r: Response) -> Value {
    let b = to_bytes(r.into_body(), 1 << 20).await.unwrap();
    serde_json::from_slice(&b).unwrap_or(Value::Null)
}

impl Env {
    fn now(&self) -> u64 {
        self.clock.now_ms()
    }

    fn nonce(&mut self) -> [u8; 16] {
        self.nonce_ctr += 1;
        let mut n = [0u8; 16];
        n[..4].copy_from_slice(&self.nonce_ctr.to_be_bytes());
        n
    }

    async fn send(&self, r: Request<Body>) -> Response {
        self.app.clone().oneshot(r).await.unwrap()
    }

    async fn challenge(&self, from: SocketAddr) -> Challenge {
        let mut r = Request::builder()
            .method("GET")
            .uri("/v1/register/challenge")
            .body(Body::empty())
            .unwrap();
        r.extensions_mut().insert(ConnectInfo(from));
        let resp = self.send(r).await;
        assert_eq!(resp.status(), StatusCode::OK);
        serde_json::from_value(body_json(resp).await).unwrap()
    }

    /// A request signed by `key` over exactly what is sent.
    fn signed(&mut self, key: &SigningKey, method: &str, pq: &str, body: &[u8], from: SocketAddr) -> Request<Body> {
        let n = self.nonce();
        let ts = self.now();
        let kid = key_id(&pk(key));
        let msg = canonical(AUD, method, pq, body, ts, &n, &kid);
        let sig = key.sign(&msg).to_bytes();
        let mut r = Request::builder()
            .method(method)
            .uri(pq)
            .header("content-type", "application/json")
            .header(auth::HDR_KEY_ID, hex(&kid))
            .header(auth::HDR_TS, ts.to_string())
            .header(auth::HDR_NONCE, hex(&n))
            .header(auth::HDR_SIG, hex(&sig))
            .body(Body::from(body.to_vec()))
            .unwrap();
        r.extensions_mut().insert(ConnectInfo(from));
        r
    }

    fn register_req(&mut self, key: &SigningKey, name: &str, ch: &Challenge, pow: u64, from: SocketAddr) -> Request<Body> {
        let body = json!({
            "public_key": hex(&pk(key)),
            "name": name,
            "region": "us",
            "challenge": ch,
            "pow": pow,
        })
        .to_string();
        self.signed(key, "POST", "/v1/register", body.as_bytes(), from)
    }

    /// Fetch a challenge, solve it for `key` and register; returns the response.
    async fn register(&mut self, key: &SigningKey, name: &str, from: SocketAddr) -> Response {
        let ch = self.challenge(from).await;
        let pow = solve_pow(&ch, &pk(key));
        let r = self.register_req(key, name, &ch, pow, from);
        self.send(r).await
    }

    async fn register_ok(&mut self, key: &SigningKey, name: &str) -> String {
        let resp = self.register(key, name, addr(1)).await;
        assert_eq!(resp.status(), StatusCode::OK);
        body_json(resp).await["tag"].as_str().unwrap().to_string()
    }

    async fn rename(&mut self, key: &SigningKey, display: &str) -> Response {
        let body = json!({ "display_name": display, "region": "us" }).to_string();
        let r = self.signed(key, "POST", "/v1/me/rename", body.as_bytes(), addr(1));
        self.send(r).await
    }

    async fn delete_me(&mut self, key: &SigningKey) -> Response {
        let r = self.signed(key, "DELETE", "/v1/me", b"", addr(1));
        self.send(r).await
    }

    async fn count(&self, sql: &'static str, key: [u8; 32]) -> i64 {
        self.store
            .call_async(move |db| {
                db.conn()
                    .query_row(sql, [key.as_slice()], |r| r.get::<_, i64>(0))
                    .unwrap()
            })
            .await
            .unwrap()
    }
}

/// For one skew after a start every signed request is `401 clock` with `Retry-After` (wire doc
/// 2.2): `POST /v1/register` (which has its own check) like every route behind the middleware.
/// A wrong client clock gets no `Retry-After`.
#[tokio::test]
async fn warm_up_every_signed_route_says_retry_after() {
    let mut e = env();
    let k = sk(9);
    let registered = sk(10);
    e.register_ok(&registered, "Warm").await;
    // Back to 5 s after the start: a fresh process over the same store.
    let clock = Arc::new(TestClock::new(T0));
    let state = AppState::new(&cfg(), clock.clone() as Arc<dyn Clock>, e.store.clone()).unwrap();
    clock.advance(5_000);
    e.app = router(state);
    e.clock = clock;
    let id = "ab".repeat(16);
    let routes: Vec<(&str, String)> = [
        ("POST", "/v1/me/rename"),
        ("DELETE", "/v1/me"),
        ("GET", "/v1/friends"),
        ("GET", "/v1/friends/requests"),
        ("POST", "/v1/friends/requests/clear"),
        ("POST", "/v1/friends/request"),
        ("POST", "/v1/friends/accept"),
        ("POST", "/v1/friends/remove"),
        ("POST", "/v1/friends/block"),
        ("POST", "/v1/friends/unblock"),
        ("POST", "/v1/friends/hide"),
        ("POST", "/v1/reports"),
        ("POST", "/v1/presence"),
        ("GET", "/v1/events?wait=1"),
        ("POST", "/v1/listings"),
        ("GET", "/v1/listings"),
        ("POST", "/v1/rooms"),
    ]
    .into_iter()
    .map(|(m, p)| (m, p.to_string()))
    .chain([
        ("DELETE", format!("/v1/listings/{id}")),
        ("POST", format!("/v1/listings/{id}/heartbeat")),
        ("POST", format!("/v1/listings/{id}/join")),
        ("POST", format!("/v1/joins/{id}/answer")),
        ("POST", format!("/v1/rooms/{id}/invite")),
        ("POST", format!("/v1/rooms/{id}/invite/accept")),
    ])
    .collect();
    let check = |route: String, resp: Response| async move {
        assert_eq!(resp.status(), StatusCode::UNAUTHORIZED, "{route}");
        assert_eq!(resp.headers().get("retry-after").and_then(|v| v.to_str().ok()), Some("56"), "{route}");
        assert!(resp.headers().contains_key("x-server-time"), "{route}");
        assert_eq!(body_json(resp).await["error"], "clock", "{route}");
    };
    for (i, (method, pq)) in routes.iter().enumerate() {
        let r = e.signed(&registered, method, pq, b"", addr(20 + u8::try_from(i).unwrap()));
        let resp = e.send(r).await;
        check(format!("{method} {pq}"), resp).await;
    }
    let resp = e.register(&k, "Cold", addr(2)).await;
    check("POST /v1/register".to_string(), resp).await;
    // A wrong client clock is not the warm-up: no Retry-After, on register too.
    let ch = e.challenge(addr(3)).await;
    let pow = solve_pow(&ch, &pk(&k));
    let now = e.now();
    let mut r = e.register_req(&k, "Cold", &ch, pow, addr(3));
    let body = to_bytes(std::mem::replace(r.body_mut(), Body::empty()), 1 << 16).await.unwrap();
    let (n, ts, kid) = (e.nonce(), now - 10 * SKEW, key_id(&pk(&k)));
    let sig = k.sign(&canonical(AUD, "POST", "/v1/register", &body, ts, &n, &kid)).to_bytes();
    for (h, v) in [(auth::HDR_TS, ts.to_string()), (auth::HDR_NONCE, hex(&n)), (auth::HDR_SIG, hex(&sig))] {
        r.headers_mut().insert(h, v.parse().unwrap());
    }
    *r.body_mut() = Body::from(body);
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::UNAUTHORIZED);
    assert!(resp.headers().get("retry-after").is_none());
    assert_eq!(body_json(resp).await["error"], "clock");
    // Past the warm-up the same registration works.
    e.clock.advance(56_000);
    assert_eq!(e.register(&k, "Cold", addr(2)).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn register_requires_valid_pow_covering_challenge_and_pubkey() {
    let mut e = env();
    let a = sk(1);
    let b = sk(2);
    let ch = e.challenge(addr(1)).await;
    assert!(ch.difficulty >= 6);
    // A proof for key `a` that does not also happen to be valid for `b`.
    let mut pow_a = solve_pow(&ch, &pk(&a));
    while skypc_server::register::pow_ok(&ch.mac_bytes().unwrap(), &pk(&b), pow_a, ch.difficulty) {
        pow_a = skypc_server::register::solve_pow_from(&ch, &pk(&a), pow_a + 1);
    }
    // b cannot use a's proof: the proof covers the public key.
    let r = e.register_req(&b, "Ash", &ch, pow_a, addr(1));
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::FORBIDDEN);
    assert_eq!(body_json(resp).await["error"], "pow");
    // Tampered challenge (lower difficulty, same mac): refused.
    let mut weak = ch.clone();
    weak.difficulty = 0;
    let r = e.register_req(&b, "Ash", &weak, 0, addr(1));
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::FORBIDDEN);
    // A wrong nonce: refused.
    let mut bad = solve_pow(&ch, &pk(&b));
    while skypc_server::register::pow_ok(&ch.mac_bytes().unwrap(), &pk(&b), bad, ch.difficulty) {
        bad += 1;
    }
    let r = e.register_req(&b, "Ash", &ch, bad, addr(1));
    assert_eq!(e.send(r).await.status(), StatusCode::FORBIDDEN);
    // Body key and signing key must match (proof of possession).
    let pow_b = solve_pow(&ch, &pk(&b));
    let body = json!({"public_key": hex(&pk(&b)), "name": "Ash", "region": "us", "challenge": ch, "pow": pow_b}).to_string();
    let r = e.signed(&a, "POST", "/v1/register", body.as_bytes(), addr(1));
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
    // The right proof for a: registered.
    let r = e.register_req(&a, "Ash", &ch, pow_a, addr(1));
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::OK);
    let v = body_json(resp).await;
    let tag = v["tag"].as_str().unwrap();
    assert!(tag.starts_with("Ash#"), "{tag}");
}

#[tokio::test]
async fn precomputed_pow_for_old_challenge_rejected() {
    let mut e = env();
    let a = sk(1);
    let ch = e.challenge(addr(1)).await;
    let pow = solve_pow(&ch, &pk(&a));
    e.clock.advance(5 * 60_000 + 1);
    let r = e.register_req(&a, "Ash", &ch, pow, addr(1));
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::FORBIDDEN);
    assert_eq!(body_json(resp).await["error"], "pow");
    // A challenge from another server process (another secret) is refused as well.
    let other = env();
    let foreign = other.challenge(addr(1)).await;
    let pow = solve_pow(&foreign, &pk(&a));
    let r = e.register_req(&a, "Ash", &foreign, pow, addr(1));
    assert_eq!(e.send(r).await.status(), StatusCode::FORBIDDEN);
    // A fresh one works.
    let resp = e.register(&a, "Ash", addr(1)).await;
    assert_eq!(resp.status(), StatusCode::OK);
}

#[tokio::test]
async fn two_keys_behind_one_ip_both_register() {
    let mut e = env();
    let one = addr(9);
    let r1 = e.register(&sk(1), "Ash", one).await;
    assert_eq!(r1.status(), StatusCode::OK);
    let r2 = e.register(&sk(2), "Ash", one).await;
    assert_eq!(r2.status(), StatusCode::OK);
    let t1 = body_json(r1).await["tag"].as_str().unwrap().to_string();
    let t2 = body_json(r2).await["tag"].as_str().unwrap().to_string();
    assert_ne!(t1, t2);
}

#[tokio::test]
async fn delete_me_removes_friends_and_tag() {
    let mut e = env();
    let a = sk(1);
    let b = sk(2);
    let tag_a = e.register_ok(&a, "Ash").await;
    e.register_ok(&b, "Brock").await;
    let (ka, kb) = (pk(&a), pk(&b));
    let now = i64::try_from(e.now()).unwrap();
    e.store
        .call_async(move |db| {
            let c = db.conn();
            c.execute("INSERT INTO friends (a, b, created_ms) VALUES (?1, ?2, ?3)", rusqlite::params![ka.as_slice(), kb.as_slice(), now]).unwrap();
            c.execute("INSERT INTO requests (from_key, to_key, created_ms) VALUES (?1, ?2, ?3)", rusqlite::params![kb.as_slice(), ka.as_slice(), now]).unwrap();
            c.execute("INSERT INTO blocks (blocker, blocked, created_ms) VALUES (?1, ?2, ?3)", rusqlite::params![ka.as_slice(), kb.as_slice(), now]).unwrap();
            c.execute("INSERT INTO reports (reported, reporter, title, created_ms) VALUES (?1, ?2, 'x', ?3)", rusqlite::params![ka.as_slice(), kb.as_slice(), now]).unwrap();
            // A report BY the key (about b): removed with the key.
            c.execute("INSERT INTO reports (reported, reporter, title, created_ms) VALUES (?1, ?2, 'y', ?3)", rusqlite::params![kb.as_slice(), ka.as_slice(), now]).unwrap();
        })
        .await
        .unwrap();
    // A rename leaves a quarantine entry for "Ash" naming a as its holder.
    assert_eq!(e.rename(&a, "Misty").await.status(), StatusCode::OK);
    assert_eq!(e.count("SELECT COUNT(*) FROM quarantine WHERE holder = ?1", ka).await, 1);
    let resp = e.delete_me(&a).await;
    assert_eq!(resp.status(), StatusCode::NO_CONTENT);
    assert_eq!(e.count("SELECT COUNT(*) FROM accounts WHERE key = ?1", ka).await, 0);
    assert_eq!(e.count("SELECT COUNT(*) FROM friends WHERE a = ?1 OR b = ?1", ka).await, 0);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests WHERE from_key = ?1 OR to_key = ?1", ka).await, 0);
    assert_eq!(e.count("SELECT COUNT(*) FROM blocks WHERE blocker = ?1 OR blocked = ?1", ka).await, 0);
    // Reports about the key stay (30 days, abuse handling).
    assert_eq!(e.count("SELECT COUNT(*) FROM reports WHERE reported = ?1", ka).await, 1);
    // Reports made by the key go.
    assert_eq!(e.count("SELECT COUNT(*) FROM reports WHERE reporter = ?1", ka).await, 0);
    // The rename quarantine no longer names the key.
    assert_eq!(e.count("SELECT COUNT(*) FROM quarantine WHERE holder = ?1", ka).await, 0);
    // b keeps its tag.
    assert_eq!(e.count("SELECT COUNT(*) FROM accounts WHERE key = ?1", kb).await, 1);
    // The freed number is quarantined.
    let number: i64 = tag_a.rsplit('#').next().unwrap().parse().unwrap();
    let q = e
        .store
        .call_async(move |db| {
            db.conn()
                .query_row("SELECT COUNT(*) FROM quarantine WHERE skel IN ('ash', 'misty') AND number = ?1 AND holder IS NULL", [number], |r| r.get::<_, i64>(0))
                .unwrap()
        })
        .await
        .unwrap();
    assert_eq!(q, 2, "old (rename) and last display name, both anonymous");
    // The key is gone: its signed requests are refused.
    assert_eq!(e.delete_me(&a).await.status(), StatusCode::UNAUTHORIZED);
    // A ban outlives deleting the account (moderation data, like reports about the key).
    e.store.ban_async(kb).await.unwrap();
    assert!(e.store.delete_key_async(kb, e.now()).await.unwrap());
    assert_eq!(e.count("SELECT COUNT(*) FROM bans WHERE key = ?1", kb).await, 1);
}

#[tokio::test]
async fn rename_once_per_30_days() {
    let mut e = env();
    let a = sk(1);
    let tag = e.register_ok(&a, "Ash").await;
    let number = tag.rsplit('#').next().unwrap().to_string();
    let resp = e.rename(&a, "Misty").await;
    assert_eq!(resp.status(), StatusCode::OK);
    assert_eq!(body_json(resp).await["tag"], format!("Misty#{number}"));
    e.clock.advance(30 * DAY - 1000);
    let resp = e.rename(&a, "Brock").await;
    assert_eq!(resp.status(), StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(body_json(resp).await["error"], "too_soon");
    e.clock.advance(1000);
    let resp = e.rename(&a, "Brock").await;
    assert_eq!(resp.status(), StatusCode::OK);
    assert_eq!(body_json(resp).await["tag"], format!("Brock#{number}"));
    // An invalid display name is refused without using up the rename.
    e.clock.advance(30 * DAY);
    let resp = e.rename(&a, "Bad#Name").await;
    assert_eq!(resp.status(), StatusCode::BAD_REQUEST);
    assert_eq!(e.rename(&a, "Gary").await.status(), StatusCode::OK);
}

#[tokio::test]
async fn lookup_cache_updates_after_register_and_delete() {
    let mut e = env();
    let a = sk(1);
    let cache = e.store.cache();
    let kid = key_id(&pk(&a));
    assert_eq!(cache.known(&kid), None);
    // Not registered: signed requests refused.
    assert_eq!(e.rename(&a, "Misty").await.status(), StatusCode::UNAUTHORIZED);
    e.register_ok(&a, "Ash").await;
    assert_eq!(cache.known(&kid), Some(pk(&a)));
    assert_eq!(e.rename(&a, "Misty").await.status(), StatusCode::OK);
    assert_eq!(e.delete_me(&a).await.status(), StatusCode::NO_CONTENT);
    assert_eq!(cache.known(&kid), None);
    assert_eq!(e.rename(&a, "Brock").await.status(), StatusCode::UNAUTHORIZED);
    // The same key may register again after deleting.
    e.register_ok(&a, "Ash").await;
    assert_eq!(cache.known(&kid), Some(pk(&a)));
}

#[tokio::test]
async fn banned_cache_reflects_store() {
    let dir = std::env::temp_dir().join(format!("skypc-ban-test-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("store.sqlite");
    let _ = std::fs::remove_file(&path);
    let clock = Arc::new(TestClock::new(T0));
    let a = pk(&sk(1));
    {
        let store = Store::open(&path, clock.clone() as Arc<dyn Clock>).unwrap();
        let cache = store.cache();
        assert!(!cache.banned(&a));
        store.ban_async(a).await.unwrap();
        assert!(cache.banned(&a));
        store.unban_async(a).await.unwrap();
        assert!(!cache.banned(&a));
        store.ban_async(a).await.unwrap();
    }
    // Loaded from disk on open.
    let store = Store::open(&path, clock.clone() as Arc<dyn Clock>).unwrap();
    assert!(store.cache().banned(&a));
    drop(store);
    let _ = std::fs::remove_dir_all(&dir);

    // Over HTTP: a banned key cannot register, and its signed requests are refused.
    let mut e = env();
    let b = sk(2);
    e.register_ok(&b, "Brock").await;
    e.store.ban_async(pk(&b)).await.unwrap();
    assert_eq!(e.rename(&b, "Misty").await.status(), StatusCode::UNAUTHORIZED);
    let c = sk(3);
    e.store.ban_async(pk(&c)).await.unwrap();
    assert_eq!(e.register(&c, "Gary", addr(1)).await.status(), StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn single_address_cannot_drain_registration_bucket() {
    let config = Config {
        auth_register_burst: 6,
        auth_register_addr_burst: 5,
        auth_register_addr_per_s: 1,
        auth_register_per_24_per_s: 100,
        auth_register_per_16_per_s: 100,
        ..cfg()
    };
    let e = env_with(&config);
    let auth: Arc<Auth> = e.state.auth();
    for _ in 0..5 {
        assert!(auth.gate_register(addr(1).ip()).is_ok());
    }
    // The sixth from the same address is refused by its own bucket, before the global one.
    assert_eq!(auth.gate_register(addr(1).ip()).err(), Some(AuthError::Limited));
    assert_eq!(auth.gate_register(addr(1).ip()).err(), Some(AuthError::Limited));
    // So the global registration bucket still has a token for another address.
    assert!(auth.gate_register(addr(2).ip()).is_ok());
    // Now the global bucket is empty.
    assert_eq!(auth.gate_register(addr(3).ip()).err(), Some(AuthError::Limited));
}

/// Review I1: a few addresses at their per-address rate cannot take every global registration
/// token: the /24 and /16 (IPv6 /48 and /32) tiers cap a network.
#[tokio::test]
async fn networks_cannot_drain_the_registration_bucket() {
    let config = Config {
        auth_register_burst: 100,
        auth_register_per_s: 100,
        auth_register_per_24_per_s: 2,
        auth_register_per_16_per_s: 4,
        ..cfg()
    };
    let e = env_with(&config);
    let auth: Arc<Auth> = e.state.auth();
    let ip = |a: u8, b: u8, c: u8| IpAddr::V4(Ipv4Addr::new(198, a, b, c));
    let gate = |x: IpAddr| {
        auth.gate_register_addr(x)
            .and_then(|g| auth.gate_register_global(g))
            .is_ok()
    };
    // 10 addresses of one /24 at once: the /24 tier lets auth_register_per_24_per_s through.
    let one24 = (1..=10).filter(|&n| gate(ip(51, 100, n))).count();
    assert_eq!(one24, config.auth_register_per_24_per_s as usize);
    // 10 /24s of the same /16: the /16 tier caps the rest.
    let one16 = (1..=10).filter(|&n| gate(ip(51, 100 + n, 1))).count();
    assert_eq!(one24 + one16, config.auth_register_per_16_per_s as usize);
    // Another /16 is unaffected.
    assert!(gate(ip(52, 1, 1)));
    // IPv6: /48 like an IPv4 /24, /32 like a /16.
    let v6 = |b: u16, c: u16| IpAddr::V6(std::net::Ipv6Addr::new(0x2001, 0xdb8, b, c, 0, 0, 0, 1));
    let one48 = (1..=10).filter(|&n| gate(v6(1, n))).count();
    assert!(one48 <= config.auth_register_addr_burst as usize);
    let one32 = (2..=12).filter(|&n| gate(v6(n, 1))).count();
    assert!(
        one48 + one32 <= config.auth_register_per_16_per_s as usize,
        "{one48} + {one32}"
    );
}

/// Review I1: at most `name_new_owners_per_hour` new owners per name skeleton per hour, so the
/// 9000 numbers of a popular name cannot be filled in half an hour; a generic `429`.
#[tokio::test]
async fn new_owners_per_name_skeleton_are_capped_per_hour() {
    let config = Config {
        name_new_owners_per_hour: 3,
        ..cfg()
    };
    let mut e = env_with(&config);
    for seed in 1..=3u8 {
        assert!(
            e.store
                .assign_tag_async(pk(&sk(seed)), "Ash", e.now())
                .await
                .is_ok()
        );
    }
    assert_eq!(
        e.store.assign_tag_async(pk(&sk(4)), "Ash", e.now()).await,
        Err(TagError::NameBusy)
    );
    // The same skeleton in another spelling counts too; another name does not.
    assert_eq!(
        e.store.assign_tag_async(pk(&sk(4)), "ASH", e.now()).await,
        Err(TagError::NameBusy)
    );
    assert!(
        e.store
            .assign_tag_async(pk(&sk(5)), "Brock", e.now())
            .await
            .is_ok()
    );
    let r = e.register(&sk(6), "Ash", addr(9)).await;
    let (status, body) = (r.status(), body_json(r).await);
    assert_eq!(
        (status, body["error"].as_str()),
        (StatusCode::TOO_MANY_REQUESTS, Some("rate_limited"))
    );
    e.clock.advance(3_600_000);
    assert!(
        e.store
            .assign_tag_async(pk(&sk(4)), "Ash", e.now())
            .await
            .is_ok(),
        "an hour later"
    );
}

/// Review I1: accounts that never made a signed request after registering expire after
/// `unused_account_ttl_days` (no quarantine: the tag was never used); used ones stay.
#[tokio::test]
async fn never_used_accounts_expire_and_free_their_number() {
    let config = Config {
        unused_account_ttl_days: 14,
        ..cfg()
    };
    let mut e = env_with(&config);
    let (idle, user) = (sk(1), sk(2));
    let idle_tag = e.register_ok(&idle, "Ash").await;
    e.register_ok(&user, "Brock").await;
    // One signed request marks an account used (written once, in the background).
    let r = e.signed(&user, "GET", "/v1/friends", b"", addr(1));
    assert_eq!(e.send(r).await.status(), StatusCode::OK);
    tokio::time::sleep(std::time::Duration::from_millis(100)).await;
    e.clock.advance(13 * DAY);
    e.store.sweep_async().await.unwrap();
    assert!(
        e.store.account_async(pk(&idle)).await.unwrap().is_some(),
        "13 days: kept"
    );
    e.clock.advance(2 * DAY);
    e.store.sweep_async().await.unwrap();
    assert!(
        e.store.account_async(pk(&idle)).await.unwrap().is_none(),
        "never used, 15 days: expired"
    );
    assert_eq!(
        e.store.cache().created_ms(&pk(&idle)),
        None,
        "gone from the key cache"
    );
    assert!(
        e.store.account_async(pk(&user)).await.unwrap().is_some(),
        "used: kept"
    );
    assert_eq!(
        e.count(
            "SELECT COUNT(*) FROM quarantine WHERE ?1 IS NOT NULL",
            pk(&idle)
        )
        .await,
        0,
        "no quarantine"
    );
    assert_eq!(e.store.cache().expired_unused(), 1);
    // The number is free again at once.
    let number: u16 = idle_tag.rsplit_once('#').unwrap().1.parse().unwrap();
    let free = e
        .store
        .call_async(move |db| {
            db.conn()
                .query_row(
                    "SELECT COUNT(*) FROM accounts WHERE display_skel = 'ash' AND number = ?1",
                    [number],
                    |r| r.get::<_, i64>(0),
                )
                .unwrap()
        })
        .await
        .unwrap();
    assert_eq!(free, 0);
}

/// Review I1: the key cache is bounded: past `keys_max` registrations answer a generic `503`.
#[tokio::test]
async fn registrations_past_keys_max_are_refused() {
    let config = Config {
        keys_max: 2,
        ..cfg()
    };
    let mut e = env_with(&config);
    e.register_ok(&sk(1), "Ash").await;
    e.register_ok(&sk(2), "Brock").await;
    let r = e.register(&sk(3), "Misty", addr(1)).await;
    let (status, body) = (r.status(), body_json(r).await);
    assert_eq!(
        (status, body["error"].as_str()),
        (StatusCode::SERVICE_UNAVAILABLE, Some("unavailable"))
    );
    assert_eq!(
        e.store.assign_tag_async(pk(&sk(3)), "Misty", e.now()).await,
        Err(TagError::Unavailable)
    );
    assert_eq!(e.store.cache().key_count(), 2);
}

/// The 60 s status line carries the key-cache gauge and its bound, counters only.
#[tokio::test]
async fn status_line_shows_the_key_gauge_without_identities() {
    let mut e = env();
    let tag = e.register_ok(&sk(1), "Ash").await;
    let line = skypc_server::sweep::status_line(&e.state, 3);
    assert!(
        line.contains("keys 1 of 2000000 (never used 1, expired 0)"),
        "{line}"
    );
    assert!(
        line.contains("sweep_failures 3")
            && line.contains("proxy_no_header 0")
            && line.contains("deferred_dropped 0"),
        "{line}"
    );
    assert!(
        !line.contains(&tag) && !line.contains("Ash") && !line.contains("198.51"),
        "{line}"
    );
}

/// An account whose first signed request landed (in the key cache) just as the sweep read the
/// list is not deleted, and a batch of expired accounts goes in one sweep.
#[tokio::test]
async fn expiry_skips_an_account_used_meanwhile_and_takes_a_batch() {
    let config = Config {
        unused_account_ttl_days: 14,
        ..cfg()
    };
    let mut e = env_with(&config);
    let (racer, a, b) = (sk(1), sk(2), sk(3));
    e.register_ok(&racer, "Ash").await;
    e.register_ok(&a, "Brock").await;
    e.register_ok(&b, "Misty").await;
    e.clock.advance(15 * DAY);
    // The first request took the in-memory mark; the store write has not happened yet.
    assert!(e.store.cache().take_unused(&pk(&racer)));
    e.store.sweep_async().await.unwrap();
    assert!(
        e.store.account_async(pk(&racer)).await.unwrap().is_some(),
        "used in memory: kept"
    );
    assert!(e.store.account_async(pk(&a)).await.unwrap().is_none());
    assert!(e.store.account_async(pk(&b)).await.unwrap().is_none());
    assert_eq!(e.store.cache().expired_unused(), 2);
}

/// A version 5 store gets the `used` column with every existing account marked used (none of
/// them ever expires for want of a mark it could not have had).
#[test]
fn upgrade_from_5_marks_every_account_used() {
    let dir = std::env::temp_dir().join(format!("skypc-upgrade6-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("s.db");
    let _ = std::fs::remove_file(&path);
    let clock = Arc::new(TestClock::new(T0));
    {
        let s = Store::open(&path, clock.clone() as Arc<dyn Clock>).unwrap();
        s.assign_tag(pk(&sk(1)), "Ash", T0).unwrap();
        s.call(|db| {
            db.conn()
                .execute_batch("UPDATE accounts SET used = 0; PRAGMA user_version = 5;")
                .unwrap()
        })
        .unwrap();
    }
    let s = Store::open(&path, clock as Arc<dyn Clock>).unwrap();
    let used: i64 = s
        .call(|db| {
            db.conn()
                .query_row("SELECT used FROM accounts", [], |r| r.get(0))
                .unwrap()
        })
        .unwrap();
    assert_eq!(used, 1);
    drop(s);
    let _ = std::fs::remove_dir_all(&dir);
}

/// Compiles only if `T` is not `Clone` (ambiguous impl otherwise).
trait AmbiguousIfClone<A> {
    fn check() {}
}
impl<T: ?Sized> AmbiguousIfClone<()> for T {}
struct IsClone;
impl<T: Clone> AmbiguousIfClone<IsClone> for T {}

#[tokio::test]
#[allow(clippy::type_complexity)]
async fn register_gate_consumed_once() {
    // RegisterGate is neither Clone nor Copy ...
    <RegisterGate as AmbiguousIfClone<_>>::check();
    // ... and the only ways to use it take it by value (second use does not compile; see the
    // compile_fail doctest on `Auth::verify_register`).
    let _: fn(&Auth, RegisterGate, &axum::http::HeaderMap, &str, &str, &[u8], &[u8; 32]) -> Result<[u8; 32], AuthError> =
        Auth::verify_register;
    let _: fn(RegisterGate, &[u8], &[u8; 32], &[u8; 64]) -> Result<auth::KeyProven, AuthError> = auth::verify_with_key;
    // At runtime: one gate, one registration attempt; a replayed request with a new gate is refused.
    let mut e = env();
    let a = sk(1);
    let ch = e.challenge(addr(1)).await;
    let pow = solve_pow(&ch, &pk(&a));
    let r = e.register_req(&a, "Ash", &ch, pow, addr(1));
    let (parts, body) = r.into_parts();
    let body = to_bytes(body, 1 << 16).await.unwrap();
    let auth = e.state.auth();
    let gate = auth.gate_register(addr(1).ip()).unwrap();
    assert!(auth.verify_register(gate, &parts.headers, "POST", "/v1/register", &body, &pk(&a)).is_ok());
    let gate = auth.gate_register(addr(1).ip()).unwrap();
    assert_eq!(
        auth.verify_register(gate, &parts.headers, "POST", "/v1/register", &body, &pk(&a)),
        Err(AuthError::Replay)
    );
}

fn hex_pk(key: &SigningKey) -> String {
    hex(&pk(key))
}

#[tokio::test]
async fn junk_without_pow_cannot_drain_registration_bucket() {
    let config = Config {
        auth_register_burst: 2,
        auth_register_per_s: 1,
        ..cfg()
    };
    let mut e = env_with(&config);
    // Five addresses send registrations with a bad proof, one per second each, for 10 s.
    for round in 0..10u8 {
        for i in 0..5u8 {
            let from = addr(100 + i);
            let ch = e.challenge(from).await;
            let junk = sk(200 + i);
            let mut bad = 0u64;
            while skypc_server::register::pow_ok(&ch.mac_bytes().unwrap(), &pk(&junk), bad, ch.difficulty) {
                bad += 1;
            }
            let r = e.register_req(&junk, "Junk", &ch, bad, from);
            let resp = e.send(r).await;
            assert_eq!(resp.status(), StatusCode::FORBIDDEN, "round {round} addr {i}");
        }
        e.clock.advance(1000);
    }
    // The global registration bucket is untouched: an honest client registers at once.
    let resp = e.register(&sk(1), "Ash", addr(50)).await;
    assert_eq!(resp.status(), StatusCode::OK);
}

#[tokio::test]
async fn name_full_over_http() {
    let config = Config {
        tag_min: 1000,
        tag_max: 1000,
        max_owners_per_name: 1,
        ..cfg()
    };
    let mut e = env_with(&config);
    assert_eq!(e.register_ok(&sk(1), "Ash").await, "Ash#1000");
    let resp = e.register(&sk(2), "A5h", addr(1)).await;
    assert_eq!(resp.status(), StatusCode::CONFLICT);
    assert_eq!(body_json(resp).await["error"], "name_full");
}

#[tokio::test]
async fn second_registration_same_key_conflict() {
    let mut e = env();
    e.register_ok(&sk(1), "Ash").await;
    let resp = e.register(&sk(1), "Misty", addr(1)).await;
    assert_eq!(resp.status(), StatusCode::CONFLICT);
    assert_eq!(body_json(resp).await["error"], "conflict");
}

#[tokio::test]
async fn rename_name_taken_by_other_key() {
    let config = Config {
        tag_min: 1000,
        tag_max: 1000,
        max_owners_per_name: 1,
        ..cfg()
    };
    let mut e = env_with(&config);
    e.register_ok(&sk(1), "Ash").await;
    e.register_ok(&sk(2), "Misty").await;
    // Both hold number 1000: Misty cannot become Ash#1000 (nor a look-alike of it).
    let resp = e.rename(&sk(2), "ASH").await;
    assert_eq!(resp.status(), StatusCode::CONFLICT);
    assert_eq!(body_json(resp).await["error"], "name_taken");
    assert_eq!(e.rename(&sk(2), "Brock").await.status(), StatusCode::OK);
}

#[tokio::test]
async fn eu_accented_name_registers() {
    let mut e = env();
    let key = sk(1);
    let ch = e.challenge(addr(1)).await;
    let pow = solve_pow(&ch, &pk(&key));
    let body = json!({"public_key": hex_pk(&key), "name": "Zo\u{e9}", "region": "eu", "challenge": ch, "pow": pow}).to_string();
    let r = e.signed(&key, "POST", "/v1/register", body.as_bytes(), addr(1));
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::OK);
    assert!(body_json(resp).await["tag"].as_str().unwrap().starts_with("Zo\u{e9}#"));
    // A Cyrillic look-alike is refused.
    let resp = e.register(&sk(2), "\u{410}sh", addr(1)).await;
    assert_eq!(resp.status(), StatusCode::BAD_REQUEST);
    assert_eq!(body_json(resp).await["error"], "invalid_name");
}

#[tokio::test]
async fn denylisted_name_refused() {
    let dir = std::env::temp_dir().join(format!("skypc-deny-test-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("deny.txt");
    std::fs::write(&path, "# comment\nbadword\n\n").unwrap();
    let config = Config {
        name_denylist: Some(path.clone()),
        ..cfg()
    };
    let mut e = env_with(&config);
    for name in ["Badword", "xBADW0RDx", "Bad-word"] {
        let resp = e.register(&sk(1), name, addr(1)).await;
        assert_eq!(resp.status(), StatusCode::BAD_REQUEST, "{name}");
        assert_eq!(body_json(resp).await["error"], "invalid_name");
    }
    // Review minor 5: without a valid proof the deny list cannot be probed (`pow`, not `invalid_name`).
    let ch = e.challenge(addr(2)).await;
    let mut bad = 0u64;
    while skypc_server::register::pow_ok(&ch.mac_bytes().unwrap(), &pk(&sk(2)), bad, ch.difficulty)
    {
        bad += 1;
    }
    let r = e.register_req(&sk(2), "Badword", &ch, bad, addr(2));
    let resp = e.send(r).await;
    assert_eq!(resp.status(), StatusCode::FORBIDDEN);
    assert_eq!(body_json(resp).await["error"], "pow");
    e.register_ok(&sk(1), "Ash").await;
    let resp = e.rename(&sk(1), "Badword").await;
    assert_eq!(resp.status(), StatusCode::BAD_REQUEST);
    // A missing list file is a startup error.
    let missing = Config {
        name_denylist: Some(dir.join("nope.txt")),
        ..cfg()
    };
    let clock = Arc::new(TestClock::new(START));
    let store = Store::open_configured(std::path::Path::new(":memory:"), clock.clone() as Arc<dyn Clock>, &missing).unwrap();
    assert!(AppState::new(&missing, clock as Arc<dyn Clock>, store).is_err());
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn app_state_refuses_store_with_other_limits() {
    let clock = Arc::new(TestClock::new(START));
    let store = Store::open(std::path::Path::new(":memory:"), clock.clone() as Arc<dyn Clock>).unwrap();
    let other = Config {
        tag_quarantine_days: 90,
        ..cfg()
    };
    assert!(AppState::new(&other, clock.clone() as Arc<dyn Clock>, store.clone()).is_err());
    assert!(AppState::new(&cfg(), clock as Arc<dyn Clock>, store).is_ok());
}

/// Review I1: the client's cost at `pow_max_difficulty` (28). Run with
/// `./dev server test --release --test register pow_cost -- --ignored --nocapture`: hashes per
/// second of one core, and the expected time for 2^28 hashes.
#[test]
#[ignore = "measurement, release build"]
fn pow_cost() {
    let ch = Challenge {
        server_ms: 1,
        difficulty: 64,
        mac: "ab".repeat(32),
    };
    let mac = ch.mac_bytes().unwrap();
    let pk = [7u8; 32];
    let n = 20_000_000u64;
    let t = std::time::Instant::now();
    let mut hit = 0u64;
    for i in 0..n {
        if skypc_server::register::pow_ok(&mac, &pk, i, 1) {
            hit += 1;
        }
    }
    let per_s = n as f64 / t.elapsed().as_secs_f64();
    println!(
        "POW {per_s:.0} hashes/s on one core; 2^16 {:.3} s, 2^24 {:.1} s, 2^28 {:.1} s expected (hits {hit})",
        65536.0 / per_s,
        16_777_216.0 / per_s,
        268_435_456.0 / per_s
    );
}
