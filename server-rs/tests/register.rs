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
