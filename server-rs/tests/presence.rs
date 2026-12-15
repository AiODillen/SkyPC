//! Presence and events over HTTP: TTL, hiding, long-poll delivery, queue and memory caps.
// Test helpers outside #[test] fns are not covered by clippy.toml's allow-*-in-tests.
#![allow(clippy::unwrap_used, clippy::indexing_slicing, clippy::expect_used)]

use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::sync::Arc;
use std::time::Duration;

use axum::Router;
use axum::body::{Body, to_bytes};
use axum::extract::ConnectInfo;
use axum::http::{Request, StatusCode};
use axum::response::Response;
use ed25519_dalek::{Signer, SigningKey};
use serde_json::{Value, json};
use skypc_server::auth::{self, MemoryKeys, NoBans, canonical, key_id};
use skypc_server::events::{Event, Hub};
use std::net::Ipv6Addr;
use skypc_server::presence::{Presence, PresenceStatus};
use skypc_server::server::{AppState, router};
use skypc_server::store::Store;
use skypc_server::{Clock, Config, TestClock};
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
    hub: Arc<Hub>,
    presence: Arc<Presence>,
    nonce_ctr: u32,
}

fn cfg() -> Config {
    Config {
        audience: AUD.to_string(),
        friend_req_key_per_min: 6000,
        friend_req_key_burst: 1000,
        friend_req_addr_per_min: 60_000,
        friend_req_addr_burst: 10_000,
        friend_write_per_min: 6000,
        friend_write_burst: 1000,
        friend_read_per_min: 6000,
        friend_read_burst: 1000,
        // Most tests are not about the presence or event buckets.
        presence_key_per_min: 6000,
        presence_key_burst: 1000,
        events_key_per_min: 6000,
        events_key_burst: 1000,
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
    let hub = state.hub();
    let presence = state.presence_table();
    clock.advance(T0 - START);
    Env { app: router(state.clone()), state, clock, store, hub, presence, nonce_ctr: 0 }
}

fn env() -> Env {
    env_with(&cfg())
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

impl Env {
    fn now(&self) -> u64 {
        self.clock.now_ms()
    }

    fn signed(&mut self, key: &SigningKey, method: &str, pq: &str, body: &[u8]) -> Request<Body> {
        self.signed_from(key, method, pq, body, addr(1))
    }

    fn signed_from(&mut self, key: &SigningKey, method: &str, pq: &str, body: &[u8], from: SocketAddr) -> Request<Body> {
        self.nonce_ctr += 1;
        let mut n = [0u8; 16];
        n[..4].copy_from_slice(&self.nonce_ctr.to_be_bytes());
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

    async fn user(&self, seed: u16, name: &str) -> (SigningKey, String) {
        let k = sk(seed);
        let tag = self
            .store
            .assign_tag_async(pk(&k), name, self.now() - DAY)
            .await
            .unwrap();
        (k, tag.to_string())
    }

    async fn user_at_now(&self, seed: u16, name: &str) -> (SigningKey, String) {
        let k = sk(seed);
        let tag = self.store.assign_tag_async(pk(&k), name, self.now()).await.unwrap();
        (k, tag.to_string())
    }

    async fn post(&mut self, key: &SigningKey, path: &str, body: Value) -> Response {
        let r = self.signed(key, "POST", path, body.to_string().as_bytes());
        self.send(r).await
    }

    async fn presence_post(&mut self, key: &SigningKey, status: Value, hidden: bool) -> StatusCode {
        self.post(key, "/v1/presence", json!({ "status": status, "hidden": hidden }))
            .await
            .status()
    }

    async fn online(&mut self, key: &SigningKey) {
        assert_eq!(self.presence_post(key, json!("online"), false).await, StatusCode::OK);
    }

    async fn friends_of(&mut self, key: &SigningKey) -> Vec<Value> {
        let r = self.signed(key, "GET", "/v1/friends", b"");
        let resp = self.send(r).await;
        assert_eq!(resp.status(), StatusCode::OK);
        body_json(resp).await.as_array().unwrap().clone()
    }

    /// `a` asks `b`, `b` accepts.
    async fn befriend(&mut self, a: &SigningKey, a_tag: &str, b: &SigningKey, b_tag: &str) {
        let r = self.post(a, "/v1/friends/request", json!({ "tag": b_tag })).await;
        assert_eq!(r.status(), StatusCode::OK);
        let r = self.post(b, "/v1/friends/accept", json!({ "tag": a_tag })).await;
        assert_eq!(r.status(), StatusCode::OK);
    }

    async fn poll_raw(&mut self, key: &SigningKey, wait: &str) -> Response {
        let r = self.signed(key, "GET", &format!("/v1/events?wait={wait}"), b"");
        self.send(r).await
    }

    async fn poll(&mut self, key: &SigningKey, wait: u64) -> Vec<Value> {
        let resp = self.poll_raw(key, &wait.to_string()).await;
        assert_eq!(resp.status(), StatusCode::OK);
        body_json(resp).await.as_array().unwrap().clone()
    }

    /// The status the viewer sees for `tag` in its friends list.
    async fn status_seen(&mut self, viewer: &SigningKey, tag: &str) -> Option<String> {
        self.friends_of(viewer)
            .await
            .iter()
            .find(|f| f["tag"] == tag)
            .map(|f| f["status"].as_str().unwrap().to_string())
    }
}

/// Yield until `n` polls wait. Bounded by turns, not by a timer: under paused time a spinning
/// task never lets the clock move, so a timeout would never fire.
async fn reach(hub: &Hub, n: usize) {
    for _ in 0..20_000 {
        if hub.waiters() >= n {
            return;
        }
        tokio::task::yield_now().await;
    }
    assert!(hub.waiters() >= n, "{n} polls never waited (got {})", hub.waiters());
}

fn invite(n: u32) -> Event {
    Event::Invite { room: format!("room{n}"), tag: format!("P{n}#1000") }
}

#[tokio::test]
async fn presence_expires_after_45s() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    e.befriend(&a, &a_tag, &b, &b_tag).await;
    assert_eq!(e.status_seen(&a, &b_tag).await.as_deref(), Some("offline"));
    e.online(&b).await;
    assert_eq!(e.status_seen(&a, &b_tag).await.as_deref(), Some("online"));
    e.clock.advance(44_000);
    let f = e.friends_of(&a).await;
    assert_eq!((f[0]["status"].as_str(), f[0]["last_seen_s"].as_u64()), (Some("online"), Some(44)));
    e.clock.advance(1000);
    let f = e.friends_of(&a).await;
    assert_eq!(f[0]["status"], "offline", "gone at 45 s");
    assert!(f[0]["last_seen_s"].is_null());
    // A heartbeat brings it back, with the dungeon id.
    assert_eq!(e.presence_post(&b, json!({ "dungeon": 7 }), false).await, StatusCode::OK);
    let f = e.friends_of(&a).await;
    assert_eq!((f[0]["status"].as_str(), f[0]["dungeon"].as_u64()), (Some("in_dungeon"), Some(7)));
    // Offline removes it at once.
    assert_eq!(e.presence_post(&b, json!("offline"), false).await, StatusCode::OK);
    assert_eq!(e.status_seen(&a, &b_tag).await.as_deref(), Some("offline"));
    assert_eq!(e.presence.len(), 0);
}

#[tokio::test]
async fn presence_rejects_bad_bodies() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    for body in [
        json!({ "status": "flying", "hidden": false }),
        json!({ "status": "online" }),
        json!({ "status": { "dungeon": 300 }, "hidden": false }),
        json!({ "status": "online", "hidden": false, "extra": 1 }),
    ] {
        let r = e.post(&a, "/v1/presence", body).await;
        assert_eq!(r.status(), StatusCode::BAD_REQUEST);
    }
    assert_eq!(e.presence.len(), 0);
}

#[tokio::test]
async fn hidden_player_appears_offline() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    e.befriend(&a, &a_tag, &b, &b_tag).await;
    assert_eq!(e.presence_post(&b, json!("town"), true).await, StatusCode::OK);
    assert_eq!(e.status_seen(&a, &b_tag).await.as_deref(), Some("offline"));
    let f = e.friends_of(&a).await;
    assert!(f[0]["last_seen_s"].is_null(), "no last-seen for a hidden player");
    assert_eq!(e.presence_post(&b, json!("town"), false).await, StatusCode::OK);
    assert_eq!(e.status_seen(&a, &b_tag).await.as_deref(), Some("in_town"));
}

#[tokio::test]
async fn non_friend_never_sees_status() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (c, c_tag) = e.user(3, "Cy").await;
    e.online(&c).await;
    assert!(e.friends_of(&a).await.is_empty());
    // A pending request is not a friendship either.
    let r = e.post(&a, "/v1/friends/request", json!({ "tag": c_tag })).await;
    assert_eq!(r.status(), StatusCode::OK);
    assert!(e.friends_of(&a).await.is_empty());
    assert!(e.friends_of(&c).await.is_empty());
    // Once accepted, they do see it.
    let r = e.post(&c, "/v1/friends/accept", json!({ "tag": a_tag })).await;
    assert_eq!(r.status(), StatusCode::OK);
    assert_eq!(e.status_seen(&a, &c_tag).await.as_deref(), Some("online"));
}

#[tokio::test]
async fn blocked_friend_never_sees_status() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    e.befriend(&a, &a_tag, &b, &b_tag).await;
    e.online(&a).await;
    e.online(&b).await;
    assert_eq!(e.status_seen(&a, &b_tag).await.as_deref(), Some("online"));
    let r = e.post(&a, "/v1/friends/block", json!({ "tag": b_tag })).await;
    assert_eq!(r.status(), StatusCode::OK);
    assert!(e.friends_of(&a).await.is_empty());
    assert!(e.friends_of(&b).await.is_empty());
    // No online notice crosses a block either.
    let before = e.hub.queued(&pk(&a));
    e.presence_post(&b, json!("offline"), false).await;
    e.online(&b).await;
    assert_eq!(e.hub.queued(&pk(&a)), before);
}

#[tokio::test]
async fn per_friend_hide_makes_me_appear_offline_to_that_friend_only() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    let (c, c_tag) = e.user(3, "Cy").await;
    let (_d, d_tag) = e.user(4, "Dee").await;
    e.befriend(&a, &a_tag, &b, &b_tag).await;
    e.befriend(&a, &a_tag, &c, &c_tag).await;
    e.online(&a).await;
    let r = e.post(&a, "/v1/friends/hide", json!({ "tag": b_tag, "hidden": true })).await;
    assert_eq!(r.status(), StatusCode::OK);
    assert_eq!(e.status_seen(&b, &a_tag).await.as_deref(), Some("offline"));
    assert_eq!(e.status_seen(&c, &a_tag).await.as_deref(), Some("online"));
    // It is one-way: A still sees B.
    e.online(&b).await;
    assert_eq!(e.status_seen(&a, &b_tag).await.as_deref(), Some("online"));
    // Hiding from a non-friend is a plain not_found; a bad tag is invalid.
    let r = e.post(&a, "/v1/friends/hide", json!({ "tag": d_tag, "hidden": true })).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    let r = e.post(&a, "/v1/friends/hide", json!({ "tag": "nope", "hidden": true })).await;
    assert_eq!(r.status(), StatusCode::BAD_REQUEST);
    // Unhide.
    let r = e.post(&a, "/v1/friends/hide", json!({ "tag": b_tag, "hidden": false })).await;
    assert_eq!(r.status(), StatusCode::OK);
    assert_eq!(e.status_seen(&b, &a_tag).await.as_deref(), Some("online"));
    // Removing the friend forgets the hide for good.
    e.post(&a, "/v1/friends/hide", json!({ "tag": b_tag, "hidden": true })).await;
    e.post(&a, "/v1/friends/remove", json!({ "tag": b_tag })).await;
    let n = e
        .store
        .call_async(|db| db.conn().query_row("SELECT COUNT(*) FROM presence_hidden", [], |r| r.get::<_, i64>(0)).unwrap())
        .await
        .unwrap();
    assert_eq!(n, 0);
}

#[tokio::test]
async fn friend_online_event_only_on_offline_to_online() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    e.befriend(&a, &a_tag, &b, &b_tag).await;
    let a_key = pk(&a);
    // Drain the friend-request events.
    e.poll(&a, 1).await;
    e.poll(&b, 1).await;
    e.online(&a).await;
    assert_eq!(e.hub.queued(&a_key), 0, "B was offline, nobody to tell");
    e.online(&b).await;
    assert_eq!(e.hub.queued(&a_key), 1);
    // Heartbeats and status changes are not "coming online".
    e.online(&b).await;
    e.presence_post(&b, json!("town"), false).await;
    e.presence_post(&b, json!({ "dungeon": 3 }), false).await;
    assert_eq!(e.hub.queued(&a_key), 1);
    let got = e.poll(&a, 1).await;
    assert_eq!(got, vec![json!({ "type": "friend_online", "tag": b_tag })]);
    // Offline, then online again, but not twice within the announce cooldown.
    e.presence_post(&b, json!("offline"), false).await;
    e.online(&b).await;
    assert_eq!(e.hub.queued(&a_key), 0, "30 s cooldown per source");
    e.presence_post(&b, json!("offline"), false).await;
    e.clock.advance(31_000);
    e.online(&b).await;
    assert_eq!(e.hub.queued(&a_key), 1);
    // A lapsed entry counts as offline too.
    e.clock.advance(46_000);
    e.poll(&a, 1).await;
    e.online(&a).await;
    e.poll(&a, 1).await;
    e.online(&b).await;
    assert_eq!(e.hub.queued(&a_key), 1);
    // A hidden player, or one hidden from that friend, does not announce itself.
    e.presence_post(&b, json!("offline"), false).await;
    e.presence_post(&b, json!("online"), true).await;
    // Going offline purged the queued notice (final review minor 1); online but hidden: no new one.
    assert_eq!(e.hub.queued(&a_key), 0, "offline purges, hidden: no notice");
    e.presence_post(&b, json!("offline"), false).await;
    e.post(&b, "/v1/friends/hide", json!({ "tag": a_tag, "hidden": true })).await;
    e.online(&b).await;
    assert_eq!(e.hub.queued(&a_key), 0, "hidden from A: no notice, and the old one is purged");
}

#[tokio::test]
async fn friend_request_and_accept_events() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    e.post(&b, "/v1/friends/request", json!({ "tag": a_tag })).await;
    assert_eq!(e.poll(&a, 1).await, vec![json!({ "type": "friend_request", "tag": b_tag })]);
    e.post(&a, "/v1/friends/accept", json!({ "tag": b_tag })).await;
    assert_eq!(e.poll(&b, 1).await, vec![json!({ "type": "friend_accepted", "tag": a_tag })]);
    // A mutual request makes friends at once: the other side hears "accepted".
    let (c, c_tag) = e.user(3, "Cy").await;
    e.post(&c, "/v1/friends/request", json!({ "tag": a_tag })).await;
    e.poll(&a, 1).await;
    e.post(&a, "/v1/friends/request", json!({ "tag": c_tag })).await;
    assert_eq!(e.poll(&c, 1).await, vec![json!({ "type": "friend_accepted", "tag": a_tag })]);
    // No event for a request that failed (unknown tag).
    e.post(&a, "/v1/friends/request", json!({ "tag": "Nobody#1234" })).await;
    assert_eq!(e.hub.queued(&pk(&b)), 0);
}

#[tokio::test(start_paused = true)]
async fn event_delivered_to_waiting_poll_immediately() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    let req = e.signed(&a, "GET", "/v1/events?wait=25", b"");
    let app = e.app.clone();
    let task = tokio::spawn(async move { app.oneshot(req).await.unwrap() });
    reach(&e.hub, 1).await;
    let t0 = tokio::time::Instant::now();
    e.hub.push(pk(&a), invite(1));
    let resp = tokio::time::timeout(Duration::from_secs(5), task).await.unwrap().unwrap();
    assert_eq!(resp.status(), StatusCode::OK);
    assert!(t0.elapsed() < Duration::from_secs(1));
    assert_eq!(
        body_json(resp).await,
        json!([{ "type": "invite", "room": "room1", "tag": "P1#1000" }])
    );
    assert_eq!(e.hub.waiters(), 0, "the poll deregistered");
}

#[tokio::test]
async fn queue_capped_at_64() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    for n in 0..70 {
        e.hub.push(pk(&a), invite(n));
    }
    assert_eq!(e.hub.queued(&pk(&a)), 64);
    let got = e.poll(&a, 1).await;
    assert_eq!(got.len(), 64);
    assert_eq!(got[0]["room"], "room6", "the oldest six were dropped");
    assert_eq!(got[63]["room"], "room69");
    assert_eq!(e.hub.queued(&pk(&a)), 0);
}

#[tokio::test(start_paused = true)]
async fn long_poll_times_out_with_empty_array() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    for (ask, secs) in [("25", 25), ("999", 25), ("0", 1), ("1", 1), ("7", 7)] {
        let t0 = tokio::time::Instant::now();
        let resp = e.poll_raw(&a, ask).await;
        assert_eq!(resp.status(), StatusCode::OK, "{ask}");
        assert_eq!(body_json(resp).await, json!([]));
        assert_eq!(t0.elapsed(), Duration::from_secs(secs), "wait={ask}");
    }
    let resp = e.poll_raw(&a, "abc").await;
    assert_eq!(resp.status(), StatusCode::BAD_REQUEST);
    assert_eq!(e.hub.waiters(), 0);
}

#[tokio::test(start_paused = true)]
async fn newer_poll_replaces_older_poll() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    let mut tasks = Vec::new();
    for _ in 0..3 {
        let req = e.signed(&a, "GET", "/v1/events?wait=25", b"");
        let app = e.app.clone();
        tasks.push(tokio::spawn(async move { app.oneshot(req).await.unwrap() }));
        for _ in 0..50 {
            tokio::task::yield_now().await;
        }
    }
    // Three polls came, two stay: the oldest was answered at once.
    let t0 = tokio::time::Instant::now();
    let first = tasks.remove(0);
    let resp = tokio::time::timeout(Duration::from_secs(2), first).await.unwrap().unwrap();
    assert_eq!(resp.status(), StatusCode::OK);
    assert_eq!(body_json(resp).await, json!([]));
    assert!(t0.elapsed() < Duration::from_secs(1));
    assert_eq!(e.hub.waiters(), 2);
    // One event goes to exactly one of the remaining polls; the other times out empty.
    e.hub.push(pk(&a), invite(1));
    let mut sizes = Vec::new();
    for t in tasks {
        let resp = t.await.unwrap();
        sizes.push(body_json(resp).await.as_array().unwrap().len());
    }
    sizes.sort_unstable();
    assert_eq!(sizes, vec![0, 1]);
    assert_eq!(e.hub.waiters(), 0);
}

#[tokio::test(start_paused = true)]
async fn events_expire_after_5_minutes() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    e.hub.push(pk(&a), invite(1));
    e.clock.advance(299_000);
    e.hub.push(pk(&a), invite(2));
    e.clock.advance(2_000);
    let got = e.poll(&a, 1).await;
    assert_eq!(got.len(), 1, "the first is 301 s old");
    assert_eq!(got[0]["room"], "room2");
    // The sweep frees the slots of expired events.
    let (b, _) = e.user(2, "Bea").await;
    e.hub.push(pk(&b), invite(3));
    assert_eq!(e.hub.key_count(), 1);
    e.clock.advance(301_000);
    e.hub.sweep(e.now());
    assert_eq!(e.hub.key_count(), 0);
    assert_eq!(e.hub.queued(&pk(&b)), 0);
}

#[tokio::test(start_paused = true)]
async fn waiter_cap_returns_503() {
    let mut e = env_with(&Config { events_waiters_max: 2, ..cfg() });
    let mut users = Vec::new();
    for i in 0..3u16 {
        users.push(e.user(10 + i, &format!("U{i}")).await.0);
    }
    let mut tasks = Vec::new();
    for u in users.iter().take(2) {
        let req = e.signed(u, "GET", "/v1/events?wait=25", b"");
        let app = e.app.clone();
        tasks.push(tokio::spawn(async move { app.oneshot(req).await.unwrap() }));
    }
    reach(&e.hub, 2).await;
    let resp = e.poll_raw(&users[2], "25").await;
    assert_eq!(resp.status(), StatusCode::SERVICE_UNAVAILABLE);
    assert_eq!(body_json(resp).await["error"], "unavailable");
    // A poll that has events to give does not need a slot.
    e.hub.push(pk(&users[2]), invite(1));
    assert_eq!(e.poll(&users[2], 25).await.len(), 1);
    for (t, u) in tasks.into_iter().zip(&users) {
        e.hub.push(pk(u), invite(2));
        let resp = t.await.unwrap();
        assert_eq!(resp.status(), StatusCode::OK);
    }
    assert_eq!(e.hub.waiters(), 0);
}

#[tokio::test]
async fn presence_rate_limited_per_key() {
    let mut e = env_with(&Config { presence_key_per_min: 12, presence_key_burst: 3, ..cfg() });
    let (a, _) = e.user(1, "Ash").await;
    let (b, _) = e.user(2, "Bea").await;
    for _ in 0..3 {
        assert_eq!(e.presence_post(&a, json!("online"), false).await, StatusCode::OK);
    }
    assert_eq!(e.presence_post(&a, json!("online"), false).await, StatusCode::TOO_MANY_REQUESTS);
    // Per key: B is not affected.
    assert_eq!(e.presence_post(&b, json!("online"), false).await, StatusCode::OK);
    e.clock.advance(5_000);
    assert_eq!(e.presence_post(&a, json!("online"), false).await, StatusCode::OK);
    assert_eq!(e.presence_post(&a, json!("online"), false).await, StatusCode::TOO_MANY_REQUESTS);
}

#[test]
fn memory_bounded_under_many_keys() {
    let cfg = Config { presence_max_entries: 50, events_max_keys: 40, ..Config::default() };
    let clock = Arc::new(TestClock::new(T0));
    let presence = Presence::new(&cfg, clock.clone() as Arc<dyn Clock>);
    let keys = Arc::new(MemoryKeys::default());
    let hub = Hub::new(&cfg, clock.clone() as Arc<dyn Clock>, keys.clone(), Arc::new(NoBans));
    let mut accepted = 0;
    for i in 0..1000u32 {
        let mut k = [0u8; 32];
        k[..4].copy_from_slice(&i.to_be_bytes());
        keys.insert(k);
        if presence.update(k, PresenceStatus::Online, false, T0).is_ok() {
            accepted += 1;
        }
        hub.push(k, invite(i));
        assert!(presence.len() <= 50);
        assert!(hub.key_count() <= 40);
    }
    assert_eq!(accepted, 50);
    assert_eq!(presence.len(), 50);
    assert_eq!(hub.key_count(), 40);
    // One key cannot hold more than the queue cap either.
    let mut k = [0u8; 32];
    k[..4].copy_from_slice(&5u32.to_be_bytes());
    for i in 0..500 {
        hub.push(k, invite(i));
    }
    assert!(hub.queued(&k) <= 64);
    // After the TTL the sweeps empty both maps and new keys fit again.
    clock.advance(301_000);
    presence.sweep(clock.now_ms());
    hub.sweep(clock.now_ms());
    assert_eq!((presence.len(), hub.key_count()), (0, 0));
    assert!(presence.update([9; 32], PresenceStatus::Online, false, clock.now_ms()).is_ok());
}

#[tokio::test]
async fn events_for_deleted_key_are_dropped() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    e.hub.push(pk(&a), invite(1));
    e.hub.push(pk(&a), invite(2));
    e.online(&a).await;
    assert_eq!(e.hub.queued(&pk(&a)), 2);
    let r = e.signed(&a, "DELETE", "/v1/me", b"");
    assert_eq!(e.send(r).await.status(), StatusCode::NO_CONTENT);
    assert_eq!(e.hub.queued(&pk(&a)), 0);
    assert_eq!(e.hub.key_count(), 0);
    assert_eq!(e.presence.len(), 0);
    // A late push to the now unknown key is dropped, not stored.
    e.hub.push(pk(&a), invite(3));
    assert_eq!((e.hub.queued(&pk(&a)), e.hub.key_count()), (0, 0));
}

fn reg_hub(cfg: &Config, clock: &Arc<TestClock>) -> (Hub, Arc<MemoryKeys>) {
    let keys = Arc::new(MemoryKeys::default());
    let hub = Hub::new(cfg, clock.clone() as Arc<dyn Clock>, keys.clone(), Arc::new(NoBans));
    (hub, keys)
}

fn key_n(i: u32) -> [u8; 32] {
    let mut k = [0u8; 32];
    k[..4].copy_from_slice(&i.to_be_bytes());
    k
}

#[tokio::test]
async fn repeated_friend_request_queues_one_event() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    for _ in 0..3 {
        let r = e.post(&b, "/v1/friends/request", json!({ "tag": a_tag })).await;
        assert_eq!(body_json(r).await["status"], "pending");
    }
    assert_eq!(e.hub.queued(&pk(&a)), 1, "repeats are no news");
    // The other side asking back makes friends: one FriendAccepted for B, once.
    for _ in 0..3 {
        let r = e.post(&a, "/v1/friends/request", json!({ "tag": b_tag })).await;
        assert_eq!(body_json(r).await["status"], "friends");
    }
    assert_eq!(e.hub.queued(&pk(&b)), 1);
    assert_eq!(e.hub.queued(&pk(&a)), 1, "A got nothing new");
}

#[test]
fn friend_online_coalesces_per_tag() {
    let clock = Arc::new(TestClock::new(T0));
    let (hub, keys) = reg_hub(&Config::default(), &clock);
    let k = key_n(1);
    keys.insert(k);
    let on = |t: &str| Event::FriendOnline { tag: t.to_string() };
    hub.push(k, on("A#1000"));
    hub.push(k, on("B#1000"));
    hub.push(k, on("A#1000"));
    hub.push(k, on("A#1000"));
    assert_eq!(hub.queued(&k), 2);
    assert_eq!(hub.total_queued(), 2);
    hub.push(k, invite(1));
    hub.push(k, invite(1));
    assert_eq!(hub.queued(&k), 4, "only FriendOnline coalesces");
}

#[tokio::test(start_paused = true)]
async fn reconnecting_client_is_never_turned_away() {
    let mut e = env_with(&Config { events_waiters_max: 2, ..cfg() });
    let (a, _) = e.user(1, "Ash").await;
    let mut tasks = Vec::new();
    for _ in 0..3 {
        let req = e.signed(&a, "GET", "/v1/events?wait=25", b"");
        let app = e.app.clone();
        tasks.push(tokio::spawn(async move { app.oneshot(req).await.unwrap() }));
        for _ in 0..50 {
            tokio::task::yield_now().await;
        }
    }
    let first = tasks.remove(0);
    let resp = tokio::time::timeout(Duration::from_secs(2), first).await.unwrap().unwrap();
    assert_eq!(resp.status(), StatusCode::OK, "replaced, not 503");
    assert_eq!(e.hub.waiters(), 2);
    for t in tasks {
        t.abort();
    }
}

#[tokio::test(start_paused = true)]
async fn one_address_cannot_fill_the_global_cap() {
    let mut e = env_with(&Config { events_waiters_max: 100, events_waiters_per_addr: 3, ..cfg() });
    let mut users = Vec::new();
    for i in 0..9u16 {
        users.push(e.user(20 + i, &format!("U{i}")).await.0);
    }
    let v4 = |last: u8| SocketAddr::new(IpAddr::V4(Ipv4Addr::new(198, 51, 100, last)), 1);
    let mapped = SocketAddr::new(IpAddr::V6(Ipv4Addr::new(198, 51, 100, 1).to_ipv6_mapped()), 1);
    // Several addresses inside one /64 (and one more /64).
    let v6 = |net: u16, last: u16| SocketAddr::new(IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb8, 1, net, 0, 0, 0, last)), 1);
    let mut tasks = Vec::new();
    let spawn = |e: &mut Env, k: &SigningKey, from: SocketAddr| {
        let req = e.signed_from(k, "GET", "/v1/events?wait=25", b"", from);
        let app = e.app.clone();
        tokio::spawn(async move { app.oneshot(req).await.unwrap() })
    };
    for u in users.iter().take(3) {
        tasks.push(spawn(&mut e, u, v4(1)));
    }
    reach(&e.hub, 3).await;
    for from in [v4(1), mapped] {
        let req = e.signed_from(&users[3], "GET", "/v1/events?wait=25", b"", from);
        assert_eq!(e.send(req).await.status(), StatusCode::SERVICE_UNAVAILABLE, "{from}");
    }
    // Three hosts of one /64 fill that address; the fourth host in it is refused.
    for (i, u) in users.iter().enumerate().skip(4).take(3) {
        tasks.push(spawn(&mut e, u, v6(2, u16::try_from(i).unwrap())));
    }
    reach(&e.hub, 6).await;
    let req = e.signed_from(&users[7], "GET", "/v1/events?wait=25", b"", v6(2, 99));
    assert_eq!(e.send(req).await.status(), StatusCode::SERVICE_UNAVAILABLE);
    // Another /64 is another address.
    tasks.push(spawn(&mut e, &users[7], v6(3, 1)));
    reach(&e.hub, 7).await;
    for t in tasks {
        t.abort();
    }
}

#[tokio::test(start_paused = true)]
async fn aged_key_gets_a_poll_when_fresh_keys_fill_their_share() {
    let mut e = env_with(&Config {
        events_waiters_max: 10,
        events_waiters_per_addr: 100,
        events_reserved_aged_pct: 20,
        ..cfg()
    });
    // Store calls stop under paused time (the runtime looks idle and the clock jumps), so all
    // accounts are made before the polls start.
    let (fresh, _) = e.user_at_now(50, "Fresh").await;
    let (aged, _) = e.user(51, "Aged").await;
    let mut tasks = Vec::new();
    for i in 0..8u16 {
        let (k, _) = e.user_at_now(30 + i, &format!("F{i}")).await;
        let req = e.signed(&k, "GET", "/v1/events?wait=25", b"");
        let app = e.app.clone();
        tasks.push(tokio::spawn(async move { app.oneshot(req).await.unwrap() }));
    }
    reach(&e.hub, 8).await;
    let resp = e.poll_raw(&fresh, "25").await;
    assert_eq!(resp.status(), StatusCode::SERVICE_UNAVAILABLE, "the share is for aged keys");
    let req = e.signed(&aged, "GET", "/v1/events?wait=25", b"");
    let app = e.app.clone();
    tasks.push(tokio::spawn(async move { app.oneshot(req).await.unwrap() }));
    reach(&e.hub, 9).await;
    for t in tasks {
        t.abort();
    }
}

#[tokio::test(start_paused = true)]
async fn dropped_poll_frees_its_counts() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    let req = e.signed(&a, "GET", "/v1/events?wait=25", b"");
    let app = e.app.clone();
    let t = tokio::spawn(async move { app.oneshot(req).await.unwrap() });
    reach(&e.hub, 1).await;
    assert_eq!(e.hub.addr_tracked(), 1);
    t.abort();
    let _ = t.await;
    assert_eq!((e.hub.waiters(), e.hub.addr_tracked(), e.hub.key_count()), (0, 0, 0));
}

#[tokio::test]
async fn unlink_block_and_hide_purge_events_from_that_source() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    let (c, c_tag) = e.user(3, "Cy").await;
    let (d, d_tag) = e.user(4, "Dee").await;
    for (k, t) in [(&b, &b_tag), (&c, &c_tag), (&d, &d_tag)] {
        e.befriend(&a, &a_tag, k, t).await;
        e.online(k).await;
    }
    for k in [&a, &b, &c, &d] {
        e.poll(k, 1).await;
    }
    e.online(&a).await;
    for k in [&b, &c, &d] {
        assert_eq!(e.hub.queued(&pk(k)), 1);
    }
    e.post(&a, "/v1/friends/hide", json!({ "tag": d_tag, "hidden": true })).await;
    assert_eq!(e.hub.queued(&pk(&d)), 0);
    e.post(&a, "/v1/friends/remove", json!({ "tag": b_tag })).await;
    assert_eq!(e.hub.queued(&pk(&b)), 0);
    e.post(&a, "/v1/friends/block", json!({ "tag": c_tag })).await;
    assert_eq!(e.hub.queued(&pk(&c)), 0);
    // A request that is cancelled disappears from the target's queue.
    let (f, f_tag) = e.user(5, "Flo").await;
    e.post(&f, "/v1/friends/request", json!({ "tag": a_tag })).await;
    assert_eq!(e.hub.queued(&pk(&a)), 1);
    e.post(&f, "/v1/friends/remove", json!({ "tag": a_tag })).await;
    assert_eq!(e.hub.queued(&pk(&a)), 0);
    let _ = f_tag;
}

#[test]
fn purge_from_works_both_ways_and_keeps_totals() {
    let clock = Arc::new(TestClock::new(T0));
    let (hub, keys) = reg_hub(&Config::default(), &clock);
    let (x, y) = (key_n(1), key_n(2));
    keys.insert(x);
    keys.insert(y);
    hub.push_from(y, Some(x), invite(1));
    hub.push_from(y, None, invite(2));
    hub.push_from(x, Some(y), invite(3));
    assert_eq!(hub.total_queued(), 3);
    hub.purge_from(&y, &x);
    hub.purge_from(&x, &y);
    assert_eq!((hub.queued(&y), hub.queued(&x), hub.total_queued()), (1, 0, 1));
}

#[tokio::test]
async fn total_queued_events_are_capped() {
    let cfg = Config { events_total_max: 100, events_max_keys: 1000, ..Config::default() };
    let clock = Arc::new(TestClock::new(T0));
    let (hub, keys) = reg_hub(&cfg, &clock);
    let (a, b, c) = (key_n(1), key_n(2), key_n(3));
    for k in [a, b, c] {
        keys.insert(k);
    }
    for i in 0..60 {
        hub.push(a, invite(i));
    }
    for i in 0..60 {
        hub.push(b, invite(i));
        assert!(hub.total_queued() <= 100);
    }
    assert_eq!(hub.total_queued(), 100);
    assert_eq!(hub.queued(&b), 40, "the pushing target gave up its oldest");
    assert_eq!(hub.queued(&a), 60);
    // A target with nothing queued gets nothing while the table is full.
    hub.push(c, invite(1));
    assert_eq!((hub.queued(&c), hub.total_queued()), (0, 100));
    // Delivery frees room.
    let got = hub.poll(a, IpAddr::V4(Ipv4Addr::LOCALHOST), true, Duration::from_secs(1)).await.unwrap();
    assert_eq!((got.len(), hub.total_queued()), (60, 40));
    hub.push(c, invite(2));
    assert_eq!((hub.queued(&c), hub.total_queued()), (1, 41));
}

#[test]
fn full_caps_do_not_sweep_on_every_push() {
    let cfg = Config { events_total_max: 10, events_max_keys: 5, ..Config::default() };
    let clock = Arc::new(TestClock::new(T0));
    let (hub, keys) = reg_hub(&cfg, &clock);
    for i in 0..200 {
        keys.insert(key_n(i));
    }
    // Total cap: one key holds all of it, nothing expires.
    for i in 0..10 {
        hub.push(key_n(0), invite(i));
    }
    assert_eq!((hub.total_queued(), hub.sweeps()), (10, 0));
    for i in 0..100 {
        hub.push(key_n(1), invite(i));
    }
    assert_eq!(hub.sweeps(), 1, "100 refused pushes, one sweep");
    // After a second the sweep may run again, once.
    clock.advance(1000);
    for i in 0..100 {
        hub.push(key_n(1), invite(i));
    }
    assert_eq!(hub.sweeps(), 2);
    // Key cap: the same.
    let (hub, keys) = reg_hub(&Config { events_max_keys: 5, ..Config::default() }, &clock);
    for i in 0..200 {
        keys.insert(key_n(i));
    }
    for i in 0..5 {
        hub.push(key_n(i), invite(i));
    }
    for i in 5..200 {
        hub.push(key_n(i), invite(i));
    }
    assert_eq!((hub.key_count(), hub.sweeps()), (5, 1));
}

#[tokio::test]
async fn same_tag_online_notice_does_not_evict_an_unrelated_event() {
    let cfg = Config { events_total_max: 10, ..Config::default() };
    let clock = Arc::new(TestClock::new(T0));
    let (hub, keys) = reg_hub(&cfg, &clock);
    let k = key_n(1);
    keys.insert(k);
    let on = Event::FriendOnline { tag: "A#1000".into() };
    hub.push(k, invite(0));
    hub.push(k, on.clone());
    for i in 1..9 {
        hub.push(k, invite(i));
    }
    assert_eq!(hub.total_queued(), 10);
    hub.push(k, on.clone());
    assert_eq!((hub.queued(&k), hub.total_queued()), (10, 10));
    let got = hub.poll(k, IpAddr::V4(Ipv4Addr::LOCALHOST), true, Duration::from_secs(1)).await.unwrap();
    assert_eq!(got.first(), Some(&invite(0)), "the oldest event survived");
    assert_eq!(got.last(), Some(&on), "the notice moved to the back");
}

#[test]
fn dropped_notice_counter_is_readable() {
    let clock = Arc::new(TestClock::new(T0));
    let (hub, _) = reg_hub(&Config::default(), &clock);
    assert_eq!(hub.dropped_notices(), 0);
    hub.note_dropped_notice();
    hub.note_dropped_notice();
    assert_eq!(hub.dropped_notices(), 2);
}

#[tokio::test]
async fn announce_token_is_kept_when_nobody_can_be_told() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    e.befriend(&a, &a_tag, &b, &b_tag).await;
    e.poll(&a, 1).await;
    e.poll(&b, 1).await;
    e.online(&b).await; // A is offline: nobody to tell, no token spent
    e.online(&a).await; // B hears about A
    assert_eq!(e.hub.queued(&pk(&b)), 1);
    e.presence_post(&b, json!("offline"), false).await;
    e.online(&b).await;
    assert_eq!(e.hub.queued(&pk(&a)), 1, "B's token was still there");
}

#[tokio::test]
async fn suppressed_online_notice_fires_when_the_cooldown_ends() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    let (c, c_tag) = e.user(3, "Cy").await;
    e.befriend(&a, &a_tag, &b, &b_tag).await;
    e.befriend(&a, &a_tag, &c, &c_tag).await;
    for k in [&a, &b, &c] {
        e.poll(k, 1).await;
    }
    e.online(&a).await;
    e.online(&b).await;
    e.online(&c).await;
    e.poll(&a, 1).await;
    // B flips inside the cooldown: no notice now, but it is still online when it ends.
    e.presence_post(&b, json!("offline"), false).await;
    e.online(&b).await;
    assert_eq!(e.hub.queued(&pk(&a)), 0);
    // C flips too and then really leaves: nothing is owed for C.
    e.presence_post(&c, json!("offline"), false).await;
    e.online(&c).await;
    e.presence_post(&c, json!("offline"), false).await;
    e.clock.advance(31_000);
    e.online(&a).await; // A stays online
    skypc_server::sweep::run_once(&e.state).await;
    let got = e.poll(&a, 1).await;
    assert_eq!(got, vec![json!({ "type": "friend_online", "tag": b_tag })]);
    // Only once.
    skypc_server::sweep::run_once(&e.state).await;
    assert_eq!(e.hub.queued(&pk(&a)), 0);
}

#[tokio::test]
async fn purge_leaves_other_sources_events_intact() {
    let mut e = env();
    let (a, a_tag) = e.user(1, "Ash").await;
    let (b, b_tag) = e.user(2, "Bea").await;
    let (c, c_tag) = e.user(3, "Cy").await;
    let (d, d_tag) = e.user(4, "Dee").await;
    for (k, t) in [(&a, &a_tag), (&c, &c_tag), (&d, &d_tag)] {
        e.befriend(&b, &b_tag, k, t).await;
    }
    for k in [&a, &b, &c, &d] {
        e.poll(k, 1).await;
    }
    e.online(&b).await;
    for k in [&a, &c, &d] {
        e.online(k).await;
    }
    assert_eq!(e.hub.queued(&pk(&b)), 3);
    e.post(&a, "/v1/friends/remove", json!({ "tag": b_tag })).await;
    assert_eq!(e.hub.queued(&pk(&b)), 2);
    e.post(&c, "/v1/friends/block", json!({ "tag": b_tag })).await;
    assert_eq!(e.hub.queued(&pk(&b)), 1);
    assert_eq!(e.poll(&b, 1).await, vec![json!({ "type": "friend_online", "tag": d_tag })]);
}
