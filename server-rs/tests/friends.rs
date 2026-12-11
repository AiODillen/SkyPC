//! Friends and blocks over HTTP: requests, accepts, caps, new-key wait, blocks, expiry.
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
use skypc_server::auth::{self, canonical, key_id};
use skypc_server::friends::{PresenceView, Status};
use skypc_server::server::{AppState, router};
use skypc_server::store::Store;
use skypc_server::{Clock, Config, TestClock};
use tower::ServiceExt;

const T0: u64 = 1_800_000_000_000;
const AUD: &str = "online.skypc.test";
const SKEW: u64 = 60_000;
const START: u64 = T0 - SKEW - 1000;
const DAY: u64 = 86_400_000;
const MIN: u64 = 60_000;

struct Env {
    app: Router,
    clock: Arc<TestClock>,
    store: Store,
    nonce_ctr: u32,
}

fn cfg() -> Config {
    Config {
        audience: AUD.to_string(),
        // The friend-request buckets are not what most tests are about.
        friend_req_key_per_min: 6000,
        friend_req_key_burst: 1000,
        friend_req_addr_per_min: 60_000,
        friend_req_addr_burst: 10_000,
        ..Config::default()
    }
}

fn env_with(config: &Config, presence: Option<Arc<dyn PresenceView>>) -> Env {
    let clock = Arc::new(TestClock::new(START));
    let store = Store::open_configured(
        std::path::Path::new(":memory:"),
        clock.clone() as Arc<dyn Clock>,
        config,
    )
    .unwrap();
    let mut state = AppState::new(config, clock.clone() as Arc<dyn Clock>, store.clone()).unwrap();
    if let Some(p) = presence {
        state = state.with_presence(p);
    }
    clock.advance(T0 - START);
    Env { app: router(state), clock, store, nonce_ctr: 0 }
}

fn env() -> Env {
    env_with(&cfg(), None)
}

fn sk(seed: u16) -> SigningKey {
    let mut s = [0u8; 32];
    s[..2].copy_from_slice(&seed.to_be_bytes());
    s[31] = 0xa5;
    SigningKey::from_bytes(&s)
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

/// Status and the error code of an answer (the `server_ms` field differs between calls).
async fn shape(r: Response) -> (StatusCode, Value) {
    let s = r.status();
    let mut v = body_json(r).await;
    if let Some(o) = v.as_object_mut() {
        o.remove("server_ms");
    }
    (s, v)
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

    async fn send(&self, r: Request<Body>) -> Response {
        self.app.clone().oneshot(r).await.unwrap()
    }

    /// An account whose key is `seed`, registered a day ago (past the new-key wait).
    async fn user(&self, seed: u16, name: &str) -> (SigningKey, String) {
        self.user_at(seed, name, self.now() - DAY).await
    }

    async fn user_at(&self, seed: u16, name: &str, created: u64) -> (SigningKey, String) {
        let k = sk(seed);
        let tag = self.store.assign_tag_async(pk(&k), name, created).await.unwrap();
        (k, tag.to_string())
    }

    async fn act_from(&mut self, key: &SigningKey, action: &str, tag: &str, from: SocketAddr) -> Response {
        let body = json!({ "tag": tag }).to_string();
        let r = self.signed(key, "POST", &format!("/v1/friends/{action}"), body.as_bytes(), from);
        self.send(r).await
    }

    async fn act(&mut self, key: &SigningKey, action: &str, tag: &str) -> Response {
        self.act_from(key, action, tag, addr(1)).await
    }

    async fn get(&mut self, key: &SigningKey, path: &str) -> Value {
        let r = self.signed(key, "GET", path, b"", addr(1));
        let resp = self.send(r).await;
        assert_eq!(resp.status(), StatusCode::OK, "{path}");
        body_json(resp).await
    }

    async fn friends(&mut self, key: &SigningKey) -> Vec<Value> {
        self.get(key, "/v1/friends").await.as_array().unwrap().clone()
    }

    async fn friend_tags(&mut self, key: &SigningKey) -> Vec<String> {
        self.friends(key)
            .await
            .iter()
            .map(|f| f["tag"].as_str().unwrap().to_string())
            .collect()
    }

    async fn count(&self, sql: &'static str) -> i64 {
        self.store
            .call_async(move |db| db.conn().query_row(sql, [], |r| r.get::<_, i64>(0)).unwrap())
            .await
            .unwrap()
    }

    /// Raw rows for caps (fake keys), bypassing the API.
    async fn insert_rows(&self, sql: &'static str, key: [u8; 32], n: u32, key_is_first: bool) {
        let now = i64::try_from(self.now()).unwrap();
        self.store
            .call_async(move |db| {
                for i in 0..n {
                    let mut other = [0xeeu8; 32];
                    other[..4].copy_from_slice(&i.to_be_bytes());
                    let (a, b) = if key_is_first { (key, other) } else { (other, key) };
                    db.conn()
                        .execute(sql, rusqlite::params![a.as_slice(), b.as_slice(), now])
                        .unwrap();
                }
            })
            .await
            .unwrap();
    }

    async fn make_friends(&mut self, a: &SigningKey, tag_a: &str, b: &SigningKey, tag_b: &str) {
        assert_eq!(self.act(a, "request", tag_b).await.status(), StatusCode::OK);
        assert_eq!(self.act(b, "accept", tag_a).await.status(), StatusCode::OK);
    }
}

const INS_FRIEND: &str = "INSERT INTO friends (a, b, created_ms) VALUES (?1, ?2, ?3)";
const INS_REQUEST: &str = "INSERT INTO requests (from_key, to_key, created_ms) VALUES (?1, ?2, ?3)";

#[tokio::test]
async fn request_then_accept_makes_mutual() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    let resp = e.act(&a, "request", &tb).await;
    assert_eq!(resp.status(), StatusCode::OK);
    assert_eq!(body_json(resp).await["status"], "pending");
    // Pending: nobody is a friend yet; only the target sees the request.
    assert!(e.friends(&a).await.is_empty());
    assert!(e.friends(&b).await.is_empty());
    let rb = e.get(&b, "/v1/friends/requests").await;
    assert_eq!(rb["incoming"], json!([ta.clone()]));
    assert_eq!(rb["outgoing"], json!([]));
    let ra = e.get(&a, "/v1/friends/requests").await;
    assert_eq!(ra["outgoing"], json!([tb.clone()]));
    assert_eq!(ra["incoming"], json!([]));
    // Asking twice changes nothing.
    assert_eq!(e.act(&a, "request", &tb).await.status(), StatusCode::OK);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 1);
    // Accept: friends both ways, offline for now (no presence yet).
    assert_eq!(e.act(&b, "accept", &ta).await.status(), StatusCode::OK);
    let fa = e.friends(&a).await;
    assert_eq!(fa.len(), 1);
    assert_eq!(fa[0]["tag"], tb.as_str());
    assert_eq!(fa[0]["status"], "offline");
    assert!(fa[0]["last_seen_s"].is_null());
    assert_eq!(e.friend_tags(&b).await, vec![ta.clone()]);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
    assert_eq!(e.count("SELECT COUNT(*) FROM friends").await, 1, "one edge per pair");
    // Requesting a friend again is harmless.
    assert_eq!(e.act(&a, "request", &tb).await.status(), StatusCode::OK);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
    assert_eq!(e.count("SELECT COUNT(*) FROM friends").await, 1);
}

#[tokio::test]
async fn crossing_requests_become_friends() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    assert_eq!(e.act(&a, "request", &tb).await.status(), StatusCode::OK);
    let resp = e.act(&b, "request", &ta).await;
    assert_eq!(resp.status(), StatusCode::OK);
    assert_eq!(body_json(resp).await["status"], "friends");
    assert_eq!(e.friend_tags(&a).await, vec![tb]);
    assert_eq!(e.friend_tags(&b).await, vec![ta]);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
}

#[tokio::test]
async fn caps_200_friends_50_pending() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    let (c, tc) = e.user(3, "Cilan").await;
    let (d, td) = e.user(4, "Dawn").await;
    // 199 friends already: the 200th fits, the 201st does not.
    e.insert_rows(INS_FRIEND, pk(&a), 199, true).await;
    e.make_friends(&a, &ta, &b, &tb).await;
    assert_eq!(e.count("SELECT COUNT(*) FROM friends").await, 200);
    let resp = e.act(&a, "request", &td).await;
    assert_eq!(shape(resp).await, (StatusCode::CONFLICT, json!({"error": "limit"})));
    // Someone may still ask a full list; accepting is what fails (for the owner of the list).
    assert_eq!(e.act(&c, "request", &ta).await.status(), StatusCode::OK);
    let resp = e.act(&a, "accept", &tc).await;
    assert_eq!(shape(resp).await, (StatusCode::CONFLICT, json!({"error": "limit"})));
    assert_eq!(e.friends(&a).await.len(), 1, "only Brock is a real friend with an account");
    // 50 open requests sent: the 51st is refused.
    e.insert_rows(INS_REQUEST, pk(&d), 50, true).await;
    let resp = e.act(&d, "request", &tb).await;
    assert_eq!(shape(resp).await, (StatusCode::CONFLICT, json!({"error": "limit"})));
    // 50 received: the 51st sender is told the generic "no such tag", not that the inbox is full.
    let (g, tg) = e.user(7, "Gary").await;
    let (h, _) = e.user(8, "Hank").await;
    e.insert_rows(INS_REQUEST, pk(&g), 50, false).await;
    let resp = e.act(&h, "request", &tg).await;
    let full = shape(resp).await;
    let resp = e.act(&h, "request", "Nobody#1234").await;
    assert_eq!(full, shape(resp).await);
    assert_eq!(full.0, StatusCode::NOT_FOUND);
}

#[tokio::test]
async fn new_key_cannot_request_in_first_30_minutes() {
    let mut e = env();
    let (a, _ta) = e.user_at(1, "Ash", T0).await;
    let (_b, tb) = e.user(2, "Brock").await;
    let resp = e.act(&a, "request", &tb).await;
    assert_eq!(shape(resp).await, (StatusCode::TOO_MANY_REQUESTS, json!({"error": "too_soon"})));
    // Also for tags that do not exist: the wait is about the sender, nothing is revealed.
    let resp = e.act(&a, "request", "Nobody#1234").await;
    assert_eq!(resp.status(), StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
    e.clock.advance(30 * MIN - 1);
    assert_eq!(e.act(&a, "request", &tb).await.status(), StatusCode::TOO_MANY_REQUESTS);
    e.clock.advance(1);
    assert_eq!(e.act(&a, "request", &tb).await.status(), StatusCode::OK);
    // A new key can still receive and accept.
    let (n, tn) = e.user_at(3, "New", e.now()).await;
    let b = sk(2);
    assert_eq!(e.act(&b, "request", &tn).await.status(), StatusCode::OK);
    let tb2 = e.store.account_async(pk(&b)).await.unwrap().unwrap().tag().to_string();
    assert_eq!(e.act(&n, "accept", &tb2).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn blocked_user_sees_nothing_and_cannot_request() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    e.make_friends(&a, &ta, &b, &tb).await;
    assert_eq!(e.act(&a, "block", &tb).await.status(), StatusCode::OK);
    // Neither list shows the other any more.
    assert!(e.friends(&a).await.is_empty());
    assert!(e.friends(&b).await.is_empty());
    // The blocked player cannot ask again ...
    assert_eq!(e.act(&b, "request", &ta).await.status(), StatusCode::NOT_FOUND);
    assert_eq!(e.get(&a, "/v1/friends/requests").await["incoming"], json!([]));
    // ... and the blocker cannot ask the blocked one either.
    assert_eq!(e.act(&a, "request", &tb).await.status(), StatusCode::NOT_FOUND);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
    // Unblocking lets them ask again (the friendship is not restored).
    assert_eq!(e.act(&a, "unblock", &tb).await.status(), StatusCode::OK);
    assert!(e.friends(&a).await.is_empty());
    assert_eq!(e.act(&b, "request", &ta).await.status(), StatusCode::OK);
    assert_eq!(e.get(&a, "/v1/friends/requests").await["incoming"], json!([tb]));
}

#[tokio::test]
async fn unknown_and_blocked_tag_answers_identically() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, _tb) = e.user(2, "Brock").await;
    assert_eq!(e.act(&b, "block", &ta).await.status(), StatusCode::OK);
    let tb = e.store.account_async(pk(&b)).await.unwrap().unwrap().tag().to_string();
    for action in ["request", "accept"] {
        let blocked = e.act(&a, action, &tb).await;
        let blocked_headers = blocked.headers().clone();
        let blocked = shape(blocked).await;
        let unknown = e.act(&a, action, "Nobody#4321").await;
        let unknown_headers = unknown.headers().clone();
        let unknown = shape(unknown).await;
        assert_eq!(blocked, unknown, "{action}");
        assert_eq!(blocked.0, StatusCode::NOT_FOUND);
        let names = |h: &axum::http::HeaderMap| {
            let mut v: Vec<String> = h.keys().map(|k| k.to_string()).collect();
            v.sort();
            v
        };
        assert_eq!(names(&blocked_headers), names(&unknown_headers));
    }
    // Remove and unblock never say anything about a tag.
    for action in ["remove", "unblock"] {
        let r1 = shape(e.act(&a, action, &tb).await).await;
        let r2 = shape(e.act(&a, action, "Nobody#4321").await).await;
        assert_eq!(r1, r2, "{action}");
    }
}

#[tokio::test]
async fn cannot_request_self() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let resp = e.act(&a, "request", &ta).await;
    assert_eq!(resp.status(), StatusCode::NOT_FOUND);
    assert_eq!(e.act(&a, "block", &ta).await.status(), StatusCode::NOT_FOUND);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
    assert_eq!(e.count("SELECT COUNT(*) FROM blocks").await, 0);
}

#[tokio::test]
async fn request_to_someone_who_blocked_you_looks_like_unknown_tag() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    assert_eq!(e.act(&b, "block", &ta).await.status(), StatusCode::OK);
    let blocked = shape(e.act(&a, "request", &tb).await).await;
    let unknown = shape(e.act(&a, "request", "Nobody#1234").await).await;
    assert_eq!(blocked, unknown);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
    assert_eq!(e.get(&b, "/v1/friends/requests").await["incoming"], json!([]));
    // The blocked one cannot tell from the sent-requests list either.
    assert_eq!(e.get(&a, "/v1/friends/requests").await["outgoing"], json!([]));
}

#[tokio::test]
async fn accepting_a_request_that_was_never_sent_fails_generically() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    let nothing = shape(e.act(&a, "accept", &tb).await).await;
    let unknown = shape(e.act(&a, "accept", "Nobody#1234").await).await;
    assert_eq!(nothing, unknown);
    assert_eq!(nothing.0, StatusCode::NOT_FOUND);
    assert_eq!(e.count("SELECT COUNT(*) FROM friends").await, 0);
    // The sender cannot accept its own request.
    assert_eq!(e.act(&a, "request", &tb).await.status(), StatusCode::OK);
    assert_eq!(shape(e.act(&a, "accept", &tb).await).await, nothing);
    assert_eq!(e.count("SELECT COUNT(*) FROM friends").await, 0);
    let _ = (b, ta);
}

#[tokio::test]
async fn block_removes_existing_friendship_and_pending_requests() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    let (c, tc) = e.user(3, "Cilan").await;
    let (d, td) = e.user(4, "Dawn").await;
    e.make_friends(&a, &ta, &b, &tb).await;
    assert_eq!(e.act(&c, "request", &ta).await.status(), StatusCode::OK);
    assert_eq!(e.act(&a, "request", &td).await.status(), StatusCode::OK);
    assert_eq!(e.count("SELECT COUNT(*) FROM friends").await, 1);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 2);
    for t in [&tb, &tc, &td] {
        assert_eq!(e.act(&a, "block", t).await.status(), StatusCode::OK);
    }
    assert_eq!(e.count("SELECT COUNT(*) FROM friends").await, 0);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
    assert_eq!(e.count("SELECT COUNT(*) FROM blocks").await, 3);
    // Blocking twice is fine and does not add a row.
    assert_eq!(e.act(&a, "block", &tb).await.status(), StatusCode::OK);
    assert_eq!(e.count("SELECT COUNT(*) FROM blocks").await, 3);
    // An unknown tag cannot be blocked.
    assert_eq!(e.act(&a, "block", "Nobody#1234").await.status(), StatusCode::NOT_FOUND);
    let _ = (d, c);
}

#[tokio::test]
async fn block_list_is_capped() {
    let mut e = env_with(&Config { max_blocks: 2, ..cfg() }, None);
    let (a, _) = e.user(1, "Ash").await;
    let mut tags = vec![];
    for i in 2..5 {
        tags.push(e.user(i, &format!("User{}", "a".repeat(usize::from(i)))).await.1);
    }
    assert_eq!(e.act(&a, "block", &tags[0]).await.status(), StatusCode::OK);
    assert_eq!(e.act(&a, "block", &tags[1]).await.status(), StatusCode::OK);
    assert_eq!(e.act(&a, "block", &tags[1]).await.status(), StatusCode::OK, "already blocked");
    assert_eq!(e.act(&a, "block", &tags[2]).await.status(), StatusCode::CONFLICT);
}

#[tokio::test]
async fn remove_is_idempotent() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    let (c, tc) = e.user(3, "Cilan").await;
    e.make_friends(&a, &ta, &b, &tb).await;
    assert_eq!(e.act(&a, "remove", &tb).await.status(), StatusCode::OK);
    assert!(e.friends(&a).await.is_empty());
    assert!(e.friends(&b).await.is_empty());
    assert_eq!(e.act(&a, "remove", &tb).await.status(), StatusCode::OK);
    assert_eq!(e.act(&b, "remove", &ta).await.status(), StatusCode::OK);
    assert_eq!(e.act(&a, "remove", "Nobody#1234").await.status(), StatusCode::OK);
    // Removing also cancels or declines an open request.
    assert_eq!(e.act(&a, "request", &tc).await.status(), StatusCode::OK);
    assert_eq!(e.act(&a, "remove", &tc).await.status(), StatusCode::OK);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
    assert_eq!(e.act(&c, "request", &ta).await.status(), StatusCode::OK);
    assert_eq!(e.act(&a, "remove", &tc).await.status(), StatusCode::OK);
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
    // Malformed tags are a plain 400.
    assert_eq!(e.act(&a, "remove", "no-number").await.status(), StatusCode::BAD_REQUEST);
}

struct EveryoneOnline;

impl PresenceView for EveryoneOnline {
    fn status_of(&self, key: &[u8; 32]) -> Option<(Status, u64)> {
        // Everybody is in dungeon 7, last heard from 3 s ago.
        let _ = key;
        Some((Status::InDungeon(7), 3))
    }
}

#[tokio::test]
async fn list_friends_hides_status_of_blocked() {
    let mut e = env_with(&cfg(), Some(Arc::new(EveryoneOnline)));
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    let (c, tc) = e.user(3, "Cilan").await;
    e.make_friends(&a, &ta, &b, &tb).await;
    e.make_friends(&a, &ta, &c, &tc).await;
    let list = e.friends(&a).await;
    assert_eq!(list.len(), 2);
    assert!(list.iter().all(|f| f["status"] == "in_dungeon" && f["last_seen_s"] == 3 && f["dungeon"] == 7));
    // Strangers are never listed, whatever presence knows.
    let (d, _) = e.user(4, "Dawn").await;
    assert!(e.friends(&d).await.is_empty());
    // A block row without going through the API (a race, an old row): the status stays hidden
    // for both sides.
    let (ka, kb) = (pk(&a), pk(&b));
    let now = i64::try_from(e.now()).unwrap();
    e.store
        .call_async(move |db| {
            db.conn()
                .execute(
                    "INSERT INTO blocks (blocker, blocked, created_ms) VALUES (?1, ?2, ?3)",
                    rusqlite::params![kb.as_slice(), ka.as_slice(), now],
                )
                .unwrap();
        })
        .await
        .unwrap();
    assert_eq!(e.friend_tags(&a).await, vec![tc]);
    assert!(e.friends(&b).await.is_empty());
}

#[tokio::test]
async fn per_key_rate_limit_on_friend_requests() {
    let mut e = env_with(
        &Config { friend_req_key_per_min: 1, friend_req_key_burst: 2, ..cfg() },
        None,
    );
    let (a, _) = e.user(1, "Ash").await;
    let (e2, _) = e.user(2, "Eve").await;
    let mut tags = vec![];
    for (i, n) in ["Bob", "Cat", "Dan"].iter().enumerate() {
        tags.push(e.user(10 + u16::try_from(i).unwrap(), n).await.1);
    }
    assert_eq!(e.act(&a, "request", &tags[0]).await.status(), StatusCode::OK);
    assert_eq!(e.act(&a, "request", &tags[1]).await.status(), StatusCode::OK);
    let resp = e.act(&a, "request", &tags[2]).await;
    assert_eq!(shape(resp).await, (StatusCode::TOO_MANY_REQUESTS, json!({"error": "rate_limited"})));
    // Another key from the same address is not affected.
    assert_eq!(e.act(&e2, "request", &tags[2]).await.status(), StatusCode::OK);
    // The bucket refills (1 per minute).
    e.clock.advance(MIN);
    assert_eq!(e.act(&a, "request", &tags[2]).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn per_address_limit_is_shared_by_keys() {
    let mut e = env_with(&Config { friend_req_addr_per_min: 1, friend_req_addr_burst: 2, ..cfg() }, None);
    let (t, tt) = e.user(1, "Target").await;
    let _ = t;
    let mut users = vec![];
    for i in 0..3u16 {
        users.push(e.user(10 + i, &format!("User{}", "x".repeat(usize::from(i) + 1))).await.0);
    }
    assert_eq!(e.act_from(&users[0], "request", &tt, addr(7)).await.status(), StatusCode::OK);
    assert_eq!(e.act_from(&users[1], "request", &tt, addr(7)).await.status(), StatusCode::OK);
    assert_eq!(
        e.act_from(&users[2], "request", &tt, addr(7)).await.status(),
        StatusCode::TOO_MANY_REQUESTS
    );
    assert_eq!(e.act_from(&users[2], "request", &tt, addr(8)).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn friend_requests_expire() {
    let mut e = env();
    let (a, _ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    let ta = e.store.account_async(pk(&a)).await.unwrap().unwrap().tag().to_string();
    assert_eq!(e.act(&a, "request", &tb).await.status(), StatusCode::OK);
    e.clock.advance(29 * DAY);
    e.store.sweep_async().await.unwrap();
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 1, "29 days: still open");
    e.clock.advance(2 * DAY);
    // Even before the sweep runs an expired request cannot be accepted.
    assert_eq!(e.get(&b, "/v1/friends/requests").await["incoming"], json!([]));
    assert_eq!(e.act(&b, "accept", &ta).await.status(), StatusCode::NOT_FOUND);
    e.store.sweep_async().await.unwrap();
    assert_eq!(e.count("SELECT COUNT(*) FROM requests").await, 0);
}

#[tokio::test]
async fn friend_routes_need_a_signature() {
    let e = env();
    let mut r = Request::builder()
        .method("GET")
        .uri("/v1/friends")
        .body(Body::empty())
        .unwrap();
    r.extensions_mut().insert(ConnectInfo(addr(1)));
    assert_eq!(e.send(r).await.status(), StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn tag_lookup_follows_the_name_skeleton_and_rejects_junk() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    let _ = b;
    for bad in ["", "#", "Brock", "Brock#", "Brock#12345", "Brock#abcd", "#1234", &"x".repeat(200)] {
        assert_eq!(e.act(&a, "request", bad).await.status(), StatusCode::BAD_REQUEST, "{bad:?}");
    }
    // The tag as shown works.
    assert_eq!(e.act(&a, "request", &tb).await.status(), StatusCode::OK);
    // A body with other fields is refused.
    let r = e.signed(&a, "POST", "/v1/friends/request", br#"{"tag":"Brock#1234","x":1}"#, addr(1));
    assert_eq!(e.send(r).await.status(), StatusCode::BAD_REQUEST);
}
