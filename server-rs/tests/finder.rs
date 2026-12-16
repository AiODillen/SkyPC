//! Party finder over HTTP: listings, join consent, tickets, rooms and invitations.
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
use sha2::{Digest, Sha256};
use skypc_server::auth::{self, canonical, key_id};
use skypc_server::events::Hub;
use skypc_server::finder::{self, Finder, RoomSlot};
use skypc_server::server::{AppState, router};
use skypc_server::store::Store;
use skypc_server::{Clock, Config, TestClock};
use tower::ServiceExt;

const T0: u64 = 1_800_000_000_000;
const AUD: &str = "online.skypc.test";
const SKEW: u64 = 60_000;
const START: u64 = T0 - SKEW - 1000;
const DAY: u64 = 86_400_000;
const BUILD: &str = "120-1a2b3c";
const ROM: &str = "eu-c838a5adf1ed32d2da8454976e5b1a1aa189c139";

struct Env {
    app: Router,
    clock: Arc<TestClock>,
    store: Store,
    hub: Arc<Hub>,
    finder: Finder,
    nonce_ctr: u32,
    build: Option<String>,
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
        events_key_per_min: 6000,
        events_key_burst: 1000,
        finder_create_per_min: 6000,
        finder_create_burst: 1000,
        finder_write_per_min: 6000,
        finder_write_burst: 1000,
        finder_read_per_min: 6000,
        finder_read_burst: 1000,
        finder_addr_per_min: 600_000,
        finder_addr_burst: 100_000,
        // The per-joiner cap is tested on its own; the flood test needs many joiners per address.
        auth_addr_per_s: 100_000,
        auth_addr_burst: 100_000,
        min_build: 100,
        ..Config::default()
    }
}

fn env_with(config: &Config) -> Env {
    let clock = Arc::new(TestClock::new(START));
    let store = Store::open_configured(std::path::Path::new(":memory:"), clock.clone() as Arc<dyn Clock>, config).unwrap();
    let state = AppState::new(config, clock.clone() as Arc<dyn Clock>, store.clone()).unwrap();
    let hub = state.hub();
    let finder = state.finder();
    clock.advance(T0 - START);
    Env { app: router(state), clock, store, hub, finder, nonce_ctr: 0, build: Some(BUILD.to_string()) }
}

fn env() -> Env {
    env_with(&cfg())
}

fn sk(seed: u16) -> SigningKey {
    let mut s = [0u8; 32];
    s[..2].copy_from_slice(&seed.to_be_bytes());
    s[31] = 0x5a;
    SigningKey::from_bytes(&s)
}

fn pk(key: &SigningKey) -> [u8; 32] {
    key.verifying_key().to_bytes()
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn unhex16(s: &str) -> [u8; 16] {
    assert_eq!(s.len(), 32, "{s}");
    let mut out = [0u8; 16];
    for (i, o) in out.iter_mut().enumerate() {
        *o = u8::from_str_radix(&s[2 * i..2 * i + 2], 16).unwrap();
    }
    out
}

fn addr(last: u8) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(198, 51, 100, last)), 40000)
}

async fn body_json(r: Response) -> Value {
    let b = to_bytes(r.into_body(), 1 << 20).await.unwrap();
    serde_json::from_slice(&b).unwrap_or(Value::Null)
}

fn listing(slots: u8, friends_only: bool) -> Value {
    json!({
        "preset": 1, "tags": [0, 2], "place": 7, "slots": slots, "build": BUILD, "rom": ROM,
        "show_tag": true, "friends_only": friends_only,
    })
}

impl Env {
    fn now(&self) -> u64 {
        self.clock.now_ms()
    }

    fn signed_from(&mut self, key: &SigningKey, method: &str, pq: &str, body: &[u8], from: SocketAddr) -> Request<Body> {
        self.nonce_ctr += 1;
        let mut n = [0u8; 16];
        n[..4].copy_from_slice(&self.nonce_ctr.to_be_bytes());
        let ts = self.now();
        let kid = key_id(&pk(key));
        let msg = canonical(AUD, method, pq, body, ts, &n, &kid);
        let sig = key.sign(&msg).to_bytes();
        let mut b = Request::builder()
            .method(method)
            .uri(pq)
            .header("content-type", "application/json")
            .header(auth::HDR_KEY_ID, hex(&kid))
            .header(auth::HDR_TS, ts.to_string())
            .header(auth::HDR_NONCE, hex(&n))
            .header(auth::HDR_SIG, hex(&sig));
        if let Some(build) = &self.build {
            b = b.header(finder::HDR_BUILD, build.as_str());
        }
        let mut r = b.body(Body::from(body.to_vec())).unwrap();
        r.extensions_mut().insert(ConnectInfo(from));
        r
    }

    async fn send(&self, r: Request<Body>) -> Response {
        self.app.clone().oneshot(r).await.unwrap()
    }

    async fn req(&mut self, key: &SigningKey, method: &str, path: &str, body: Option<Value>) -> Response {
        self.req_from(key, method, path, body, addr(1)).await
    }

    async fn req_from(&mut self, key: &SigningKey, method: &str, path: &str, body: Option<Value>, from: SocketAddr) -> Response {
        let b = body.map(|v| v.to_string()).unwrap_or_default();
        let r = self.signed_from(key, method, path, b.as_bytes(), from);
        self.send(r).await
    }

    async fn user(&self, seed: u16, name: &str) -> (SigningKey, String) {
        let k = sk(seed);
        let tag = self.store.assign_tag_async(pk(&k), name, self.now() - DAY).await.unwrap();
        (k, tag.to_string())
    }

    async fn user_at_now(&self, seed: u16, name: &str) -> (SigningKey, String) {
        let k = sk(seed);
        let tag = self.store.assign_tag_async(pk(&k), name, self.now()).await.unwrap();
        (k, tag.to_string())
    }

    async fn befriend(&mut self, a: &SigningKey, a_tag: &str, b: &SigningKey, b_tag: &str) {
        let r = self.req(a, "POST", "/v1/friends/request", Some(json!({ "tag": b_tag }))).await;
        assert_eq!(r.status(), StatusCode::OK);
        let r = self.req(b, "POST", "/v1/friends/accept", Some(json!({ "tag": a_tag }))).await;
        assert_eq!(r.status(), StatusCode::OK);
        // Those events are not what the finder tests look at.
        self.hub.drop_key(&pk(a));
        self.hub.drop_key(&pk(b));
    }

    async fn block(&mut self, a: &SigningKey, b_tag: &str) {
        let r = self.req(a, "POST", "/v1/friends/block", Some(json!({ "tag": b_tag }))).await;
        assert_eq!(r.status(), StatusCode::OK);
    }

    /// Publish; the listing id.
    async fn publish(&mut self, key: &SigningKey, body: Value) -> String {
        let r = self.req(key, "POST", "/v1/listings", Some(body)).await;
        assert_eq!(r.status(), StatusCode::CREATED);
        body_json(r).await["id"].as_str().unwrap().to_string()
    }

    async fn list_q(&mut self, key: &SigningKey, query: &str) -> Vec<Value> {
        let r = self.req(key, "GET", &format!("/v1/listings{query}"), None).await;
        assert_eq!(r.status(), StatusCode::OK);
        body_json(r).await.as_array().unwrap().clone()
    }

    async fn list(&mut self, key: &SigningKey) -> Vec<Value> {
        self.list_q(key, "").await
    }

    async fn ids(&mut self, key: &SigningKey) -> Vec<String> {
        self.list(key).await.iter().map(|l| l["id"].as_str().unwrap().to_string()).collect()
    }

    async fn join(&mut self, key: &SigningKey, id: &str) -> Response {
        self.req(key, "POST", &format!("/v1/listings/{id}/join"), None).await
    }

    async fn join_from(&mut self, key: &SigningKey, id: &str, from: SocketAddr) -> Response {
        self.req_from(key, "POST", &format!("/v1/listings/{id}/join"), None, from).await
    }

    /// Join; the pending id.
    async fn join_ok(&mut self, key: &SigningKey, id: &str) -> String {
        let r = self.join(key, id).await;
        assert_eq!(r.status(), StatusCode::ACCEPTED);
        body_json(r).await["pending_id"].as_str().unwrap().to_string()
    }

    async fn answer(&mut self, key: &SigningKey, pending: &str, accept: bool) -> Response {
        self.req(key, "POST", &format!("/v1/joins/{pending}/answer"), Some(json!({ "accept": accept }))).await
    }

    async fn room_raw(&mut self, key: &SigningKey, body: Value, from: SocketAddr) -> Response {
        self.req_from(key, "POST", "/v1/rooms", Some(body), from).await
    }

    /// Create the room of a listing; (room id, host ticket).
    async fn room_for(&mut self, key: &SigningKey, listing_id: &str) -> (String, String) {
        let r = self.room_raw(key, json!({ "listing_id": listing_id }), addr(1)).await;
        assert_eq!(r.status(), StatusCode::CREATED);
        let v = body_json(r).await;
        assert_eq!(v["slot"], 0);
        (v["room"].as_str().unwrap().to_string(), v["ticket"].as_str().unwrap().to_string())
    }

    /// The events queued for `key`, taken.
    async fn events(&mut self, key: &SigningKey) -> Vec<Value> {
        if self.hub.queued(&pk(key)) == 0 {
            return Vec::new();
        }
        let r = self.req(key, "GET", "/v1/events?wait=1", None).await;
        assert_eq!(r.status(), StatusCode::OK);
        body_json(r).await.as_array().unwrap().clone()
    }

    /// The one ticket a `join_accepted` event carries for `key`.
    async fn ticket_of(&mut self, key: &SigningKey) -> Option<String> {
        self.events(key)
            .await
            .iter()
            .find(|v| v["type"] == "join_accepted")
            .map(|v| v["ticket"].as_str().unwrap().to_string())
    }

    /// The `join_accepted` events queued for `key`, taken.
    async fn accepted_of(&mut self, key: &SigningKey) -> Vec<Value> {
        self.events(key).await.into_iter().filter(|v| v["type"] == "join_accepted").collect()
    }

    fn redeem(&self, ticket: &str, key: &SigningKey) -> Option<RoomSlot> {
        self.finder.tickets().redeem(&unhex16(ticket), &finder::key_hash(&pk(key)), self.now())
    }

    async fn free_of(&mut self, viewer: &SigningKey, id: &str) -> Option<u64> {
        self.list(viewer).await.iter().find(|l| l["id"] == id).map(|l| l["free"].as_u64().unwrap())
    }
}

#[tokio::test]
async fn listing_expires_after_60s() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (v, _) = e.user(2, "Viewer").await;
    let id = e.publish(&h, listing(2, false)).await;
    assert_eq!(id.len(), 32, "128-bit random id in hex");
    let got = e.list(&v).await;
    assert_eq!(got.len(), 1);
    let l = &got[0];
    assert_eq!((l["id"].as_str(), l["preset"].as_u64(), l["place"].as_u64()), (Some(id.as_str()), Some(1), Some(7)));
    assert_eq!((l["free"].as_u64(), l["build"].as_str(), l["rom"].as_str()), (Some(2), Some(BUILD), Some(ROM)));
    assert_eq!((l["tags"].clone(), l["tag"].as_str()), (json!([0, 2]), Some(h_tag.as_str())));
    e.clock.advance(59_000);
    assert_eq!(e.list(&v).await.len(), 1);
    // A heartbeat keeps it alive for another 60 s.
    let r = e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    assert_eq!(r.status(), StatusCode::OK);
    e.clock.advance(59_000);
    assert_eq!(e.list(&v).await.len(), 1);
    e.clock.advance(1000);
    assert!(e.list(&v).await.is_empty(), "gone 60 s after the last heartbeat");
    // A late heartbeat does not revive it; the client publishes again.
    let r = e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    assert_eq!(e.join(&v, &id).await.status(), StatusCode::NOT_FOUND);
    // The sweep forgets it.
    e.finder.sweep(e.now());
    assert_eq!(e.finder.listing_count(), 0);
    // A listing that is not mine cannot be kept alive or deleted by me.
    let id = e.publish(&h, listing(2, false)).await;
    let r = e.req(&v, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    let r = e.req(&v, "DELETE", &format!("/v1/listings/{id}"), None).await;
    assert_eq!(r.status(), StatusCode::NO_CONTENT, "idempotent, says nothing");
    assert_eq!(e.list(&v).await.len(), 1);
    let r = e.req(&h, "DELETE", &format!("/v1/listings/{id}"), None).await;
    assert_eq!(r.status(), StatusCode::NO_CONTENT);
    assert!(e.list(&v).await.is_empty());
}

#[tokio::test]
async fn one_listing_per_player() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (v, _) = e.user(2, "Viewer").await;
    let first = e.publish(&h, listing(1, false)).await;
    let second = e.publish(&h, listing(3, false)).await;
    assert_ne!(first, second, "a new publish replaces the old listing");
    let got = e.list(&v).await;
    assert_eq!(got.len(), 1);
    assert_eq!((got[0]["id"].as_str(), got[0]["free"].as_u64()), (Some(second.as_str()), Some(3)));
    assert_eq!(e.finder.listing_count(), 1);
    assert_eq!(e.join(&v, &first).await.status(), StatusCode::NOT_FOUND);
}

#[tokio::test]
async fn join_creates_no_ticket_until_host_accepts() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (j, j_tag) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(2, false)).await;
    let (room, _) = e.room_for(&h, &id).await;
    let tickets_before = e.finder.tickets().len();
    let pending = e.join_ok(&j, &id).await;
    assert_eq!(pending.len(), 32);
    // The host hears about it at once, with the joiner's tag.
    let jh = hex(&Sha256::digest(pk(&j)));
    assert_eq!(
        e.events(&h).await,
        vec![json!({ "type": "join_request", "id": pending, "tag": j_tag, "key_hash": jh })]
    );
    // Nothing for the joiner, no ticket anywhere, no slot taken.
    assert_eq!(e.hub.queued(&pk(&j)), 0);
    assert_eq!(e.finder.tickets().len(), tickets_before);
    assert_eq!(e.free_of(&j, &id).await, Some(2));
    // The host accepts: now the joiner gets a ticket, and a slot is taken.
    let r = e.answer(&h, &pending, true).await;
    assert_eq!(r.status(), StatusCode::OK);
    let accepted = e.accepted_of(&j).await;
    assert_eq!(accepted.len(), 1);
    let ticket = accepted[0]["ticket"].as_str().unwrap().to_string();
    // The event names the host's key hash: SHA-256 of the host's public key, exactly 64 lowercase hex digits.
    let hkh = accepted[0]["host_key_hash"].as_str().unwrap();
    assert_eq!(hkh, hex(&finder::key_hash(&pk(&h))));
    assert_eq!(hkh, hex(&Sha256::digest(pk(&h))));
    assert!(hkh.len() == 64 && hkh.bytes().all(|c| c.is_ascii_digit() || (b'a'..=b'f').contains(&c)));
    assert_ne!(hkh, hex(&finder::key_hash(&pk(&j))), "the host's hash, not the joiner's");
    assert_eq!(accepted[0]["tag"].as_str(), Some(h_tag.as_str()), "the host's own tag, hidden listing or not");
    assert_eq!(accepted[0]["id"].as_str(), Some(pending.as_str()), "which request of the joiner's this answers");
    assert_eq!(accepted[0].as_object().unwrap().len(), 5, "type, id, ticket, host_key_hash, tag: {:?}", accepted[0]);
    assert_eq!(e.finder.tickets().len(), tickets_before + 1);
    assert_eq!(e.free_of(&j, &id).await, Some(1));
    let slot = e.redeem(&ticket, &j).unwrap();
    assert_eq!((hex(&slot.room), slot.slot, slot.host), (room, 1, false));
    assert_eq!(slot.key_hash, finder::key_hash(&pk(&j)));
    // A pending join cannot be answered twice.
    assert_eq!(e.answer(&h, &pending, true).await.status(), StatusCode::NOT_FOUND);
}

#[tokio::test]
async fn joiner_has_at_most_one_pending_join_per_listing() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(3, false)).await;
    e.room_for(&h, &id).await;
    let p1 = e.join_ok(&j, &id).await;
    for _ in 0..5 {
        let p = e.join_ok(&j, &id).await;
        assert_eq!(p, p1, "the same pending join, not a new one");
    }
    assert_eq!(e.finder.pending_count(), 1);
    assert_eq!(e.hub.queued(&pk(&h)), 1, "the host is told once");
    // Once accepted, the joiner holds its ticket: no second join to the same listing.
    assert_eq!(e.answer(&h, &p1, true).await.status(), StatusCode::OK);
    let r = e.join(&j, &id).await;
    assert_eq!(r.status(), StatusCode::CONFLICT);
    assert_eq!(body_json(r).await["error"], "already_joined");
    assert_eq!(e.finder.pending_count(), 0);
}

#[tokio::test]
async fn joiner_cannot_reserve_all_slots() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(3, false)).await;
    e.room_for(&h, &id).await;
    // Hammering join from one key reserves nothing: a pending join holds no slot.
    for _ in 0..10 {
        e.join(&j, &id).await;
    }
    assert_eq!(e.free_of(&h, &id).await, Some(3));
    assert_eq!(e.finder.tickets().len(), 1, "only the host's own ticket");
    // A joiner also holds few pending joins over all listings (per-key cap), never a slot.
    let mut others = Vec::new();
    for n in 0..8u16 {
        let (k, _) = e.user(100 + n, &format!("H{n}")).await;
        let lid = e.publish(&k, listing(3, false)).await;
        others.push((k, lid));
    }
    let mut accepted = 0;
    for (_, lid) in &others {
        if e.join(&j, lid).await.status() == StatusCode::ACCEPTED {
            accepted += 1;
        }
    }
    assert_eq!(accepted + 1, Config::default().finder_joins_per_key, "one is already pending");
    for (k, lid) in &others {
        assert_eq!(e.free_of(k, lid).await, Some(3));
    }
    // Even once the host accepts, the joiner holds exactly one slot.
    let p = e.join_ok(&j, &id).await;
    e.answer(&h, &p, true).await;
    assert_eq!(e.free_of(&h, &id).await, Some(2));
}

#[tokio::test]
async fn ticket_bound_to_joiner_and_single_use() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let (x, _) = e.user(3, "Thief").await;
    let id = e.publish(&h, listing(2, false)).await;
    let (_, host_ticket) = e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    e.answer(&h, &p, true).await;
    let ticket = e.ticket_of(&j).await.unwrap();
    assert_eq!(unhex16(&ticket).len(), 16);
    assert_ne!(ticket, host_ticket);
    assert!(e.redeem(&ticket, &x).is_none(), "another key cannot use it");
    let s = e.redeem(&ticket, &j).unwrap();
    assert!(!s.host);
    assert!(e.redeem(&ticket, &j).is_none(), "single use");
    // The host's ticket is for the host only, slot 0.
    assert!(e.redeem(&host_ticket, &j).is_none());
    let hs = e.redeem(&host_ticket, &h).unwrap();
    assert_eq!((hs.slot, hs.host), (0, true));
    assert!(e.redeem(&host_ticket, &h).is_none());
    // A made-up ticket is nothing.
    assert!(e.redeem(&"00".repeat(16), &j).is_none());
    // A fresh host ticket (reconnect) voids the previous one: one per room at a time.
    let tickets = e.finder.tickets();
    let t1 = tickets.mint_host_ticket(&hs.room, &pk(&h), e.now()).unwrap();
    let t2 = tickets.mint_host_ticket(&hs.room, &pk(&h), e.now()).unwrap();
    assert_eq!(tickets.len(), 1);
    assert!(tickets.mint_host_ticket(&hs.room, &pk(&j), e.now()).is_none(), "only the host");
    assert!(e.redeem(&hex(&t1), &h).is_none());
    assert_eq!(e.redeem(&hex(&t2), &h).unwrap().slot, 0);
}

#[tokio::test]
async fn blocked_cannot_join() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (j, j_tag) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(2, false)).await;
    e.room_for(&h, &id).await;
    e.block(&h, &j_tag).await;
    assert!(e.list(&j).await.is_empty(), "a host who blocked me is not listed for me");
    assert_eq!(e.join(&j, &id).await.status(), StatusCode::NOT_FOUND);
    assert_eq!(e.hub.queued(&pk(&h)), 0);
    // The other direction too: I blocked the host.
    let (h2, h2_tag) = e.user(3, "Host2").await;
    let id2 = e.publish(&h2, listing(2, false)).await;
    e.block(&j, &h2_tag).await;
    assert_eq!(e.join(&j, &id2).await.status(), StatusCode::NOT_FOUND);
    assert!(e.list(&j).await.is_empty());
    // A block after the request drops the pending join and its notice, and a block of a room
    // member is recorded so the relay kicks it.
    let (k, k_tag) = e.user(4, "Kid").await;
    let (m, m_tag) = e.user(5, "Member").await;
    let p = e.join_ok(&k, &id).await;
    assert_eq!(e.hub.queued(&pk(&h)), 1);
    e.block(&h, &k_tag).await;
    assert_eq!(e.hub.queued(&pk(&h)), 0);
    assert_eq!(e.answer(&h, &p, true).await.status(), StatusCode::NOT_FOUND);
    let p = e.join_ok(&m, &id).await;
    e.answer(&h, &p, true).await;
    let t = e.ticket_of(&m).await.unwrap();
    let slot = e.redeem(&t, &m).unwrap();
    let rooms = e.finder.rooms();
    assert_eq!(rooms.members(&slot.room).unwrap().len(), 1);
    e.block(&h, &m_tag).await;
    assert!(rooms.is_blocked(&slot.room, &finder::key_hash(&pk(&m))));
    assert_eq!(rooms.take_kicks(&slot.room), Some(vec![(slot.slot, finder::key_hash(&pk(&m)))]));
    assert_eq!(rooms.take_kicks(&slot.room), Some(vec![]), "taken once");
    assert!(rooms.members(&slot.room).unwrap().is_empty());
    let _ = h_tag;
}

#[tokio::test]
async fn old_build_refused_with_message() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    // An old build in the body.
    let mut body = listing(2, false);
    body["build"] = json!("99-abc");
    let r = e.req(&h, "POST", "/v1/listings", Some(body)).await;
    assert_eq!(r.status(), StatusCode::UPGRADE_REQUIRED);
    let v = body_json(r).await;
    assert_eq!((v["error"].as_str(), v["min_build"].as_u64()), (Some("upgrade_required"), Some(100)));
    let msg = v["message"].as_str().unwrap();
    assert!(msg.contains("update") && msg.contains("100"), "{msg}");
    // An old build in the header, or none at all (builds from before the header), on any finder route.
    for hdr in [Some("42"), None, Some("junk")] {
        e.build = hdr.map(str::to_string);
        for (m, p) in [("GET", "/v1/listings"), ("POST", "/v1/listings"), ("POST", "/v1/rooms")] {
            let body = (m == "POST").then(|| listing(2, false));
            let r = e.req(&h, m, p, body).await;
            assert_eq!(r.status(), StatusCode::UPGRADE_REQUIRED, "{m} {p} {hdr:?}");
            assert!(body_json(r).await["message"].as_str().unwrap().contains("100"));
        }
    }
    e.build = Some("100".into());
    let r = e.req(&h, "POST", "/v1/listings", Some(listing(2, false))).await;
    assert_eq!(r.status(), StatusCode::CREATED);
}

/// Every key and string value in `v`, recursively.
fn walk(v: &Value, keys: &mut Vec<String>, strings: &mut Vec<String>) {
    match v {
        Value::Object(m) => {
            for (k, x) in m {
                keys.push(k.to_lowercase());
                walk(x, keys, strings);
            }
        }
        Value::Array(a) => a.iter().for_each(|x| walk(x, keys, strings)),
        Value::String(s) => strings.push(s.clone()),
        _ => {}
    }
}

fn assert_no_address(v: &Value) {
    let (mut keys, mut strings) = (Vec::new(), Vec::new());
    walk(v, &mut keys, &mut strings);
    for k in &keys {
        for bad in ["addr", "ip", "host_ip", "port", "endpoint", "peer", "socket", "remote"] {
            assert!(!k.contains(bad), "address-like field {k:?} in {v}");
        }
    }
    for s in &strings {
        assert!(!s.contains("198.51.100") && !s.contains("203.0.113") && !s.contains("2001:db8"), "address in {v}");
        assert!(s.parse::<IpAddr>().is_err() && s.parse::<SocketAddr>().is_err(), "address {s:?} in {v}");
    }
}

#[tokio::test]
async fn listing_has_no_address_fields() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (j, j_tag) = e.user(2, "Joiner").await;
    e.befriend(&h, &h_tag, &j, &j_tag).await;
    let v6 = SocketAddr::new("2001:db8::7".parse().unwrap(), 5000);
    let r = e.req_from(&h, "POST", "/v1/listings", Some(listing(2, false)), v6).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    let created = body_json(r).await;
    assert_no_address(&created);
    let id = created["id"].as_str().unwrap().to_string();
    let r = e.req_from(&j, "GET", "/v1/listings", None, addr(9)).await;
    let listed = body_json(r).await;
    assert_eq!(listed.as_array().unwrap().len(), 1);
    assert_no_address(&listed);
    let r = e.room_raw(&h, json!({ "listing_id": id }), v6).await;
    let room = body_json(r).await;
    assert_no_address(&room);
    let r = e.req_from(&j, "POST", &format!("/v1/listings/{id}/join"), None, addr(9)).await;
    let pending = body_json(r).await;
    assert_no_address(&pending);
    let host_events = Value::Array(e.events(&h).await);
    assert_no_address(&host_events);
    let p = pending["pending_id"].as_str().unwrap();
    let r = e.answer(&h, p, true).await;
    assert_no_address(&body_json(r).await);
    assert_no_address(&Value::Array(e.events(&j).await));
    // An invitation and its ticket.
    let r = e.room_raw(&h, json!({ "invite_tag": j_tag }), v6).await;
    let inv_room = body_json(r).await;
    assert_no_address(&inv_room);
    assert_no_address(&Value::Array(e.events(&j).await));
    let rid = inv_room["room"].as_str().unwrap();
    let r = e.req(&j, "POST", &format!("/v1/rooms/{rid}/invite/accept"), None).await;
    assert_no_address(&body_json(r).await);
    let r = e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    assert_no_address(&body_json(r).await);
    // The relay's view carries no address either.
    let dbg = format!("{:?}", e.finder.rooms().members(&unhex16(room["room"].as_str().unwrap())));
    assert!(!dbg.contains("198.51") && !dbg.contains("2001"), "{dbg}");
}

#[tokio::test]
async fn public_listing_needs_aged_key() {
    let mut e = env();
    let (n, _) = e.user_at_now(1, "Newbie").await;
    let (v, _) = e.user(2, "Viewer").await;
    let r = e.req(&n, "POST", "/v1/listings", Some(listing(2, false))).await;
    assert_eq!(r.status(), StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(body_json(r).await["error"], "too_soon");
    // Friends-only is fine at once.
    e.publish(&n, listing(2, true)).await;
    assert!(e.list(&v).await.is_empty());
    e.clock.advance(30 * 60 * 1000);
    e.publish(&n, listing(2, false)).await;
    assert_eq!(e.list(&v).await.len(), 1);
}

#[tokio::test]
async fn friends_listed_first() {
    let mut e = env();
    let (me, me_tag) = e.user(1, "Me").await;
    let mut friend_ids = Vec::new();
    for n in 0..3u16 {
        let (f, f_tag) = e.user(10 + n, &format!("Friend{n}")).await;
        e.befriend(&me, &me_tag, &f, &f_tag).await;
        friend_ids.push(e.publish(&f, listing(1, n == 0)).await);
    }
    for n in 0..60u16 {
        let (s, _) = e.user(100 + n, &format!("Stranger{n}")).await;
        e.publish(&s, listing(1, false)).await;
    }
    for _ in 0..5 {
        let got = e.list(&me).await;
        assert_eq!(got.len(), 50, "a page holds at most 50");
        let mut head: Vec<String> = got[..3].iter().map(|l| l["id"].as_str().unwrap().to_string()).collect();
        head.sort();
        let mut want = friend_ids.clone();
        want.sort();
        assert_eq!(head, want, "friends' listings come first");
        assert!(got[..3].iter().all(|l| l["friend"] == true));
        assert!(got[3..].iter().all(|l| l["friend"] == false));
    }
    // Filters.
    let (h, _) = e.user(500, "Other").await;
    let mut b = listing(1, false);
    b["place"] = json!(200);
    b["build"] = json!("130");
    let special = e.publish(&h, b).await;
    let got = e.list_q(&me, "?place=200").await;
    assert_eq!(got.len(), 1);
    assert_eq!(got[0]["id"], special);
    let got = e.list_q(&me, "?build=130&place=200").await;
    assert_eq!(got.len(), 1);
    assert!(e.list_q(&me, "?build=131").await.is_empty());
    let r = e.req(&me, "GET", "/v1/listings?place=300", None).await;
    assert_eq!(r.status(), StatusCode::BAD_REQUEST);
}

#[tokio::test]
async fn listing_order_is_shuffled_within_page() {
    let mut e = env();
    let (v, _) = e.user(1, "Viewer").await;
    for n in 0..10u16 {
        let (s, _) = e.user(10 + n, &format!("Host{n}")).await;
        e.publish(&s, listing(1, false)).await;
    }
    let first = e.ids(&v).await;
    let mut seen_other_order = false;
    let mut firsts = std::collections::HashSet::new();
    for _ in 0..40 {
        // Within the signed-request bucket of the viewer's key (10/s).
        e.clock.advance(150);
        let ids = e.ids(&v).await;
        assert_eq!(ids.len(), 10);
        let mut a = ids.clone();
        a.sort();
        let mut b = first.clone();
        b.sort();
        assert_eq!(a, b, "same set");
        seen_other_order |= ids != first;
        firsts.insert(ids[0].clone());
    }
    assert!(seen_other_order);
    assert!(firsts.len() > 2, "no listing is always first");
}

#[tokio::test]
async fn join_request_expires_after_30s() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(2, false)).await;
    e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    e.clock.advance(29_000);
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    e.clock.advance(1000);
    assert_eq!(e.answer(&h, &p, true).await.status(), StatusCode::NOT_FOUND, "expired at 30 s");
    assert_eq!(e.ticket_of(&j).await, None, "no ticket");
    assert_eq!(e.finder.tickets().len(), 1, "the host's own only");
    // The joiner may ask again: a new request.
    let p2 = e.join_ok(&j, &id).await;
    assert_ne!(p, p2);
    // The sweep tells a joiner whose request lapsed, generically.
    e.clock.advance(30_000);
    e.finder.sweep(e.now());
    assert_eq!(e.finder.pending_count(), 0);
}

#[tokio::test]
async fn host_refusal_is_generic_to_joiner() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(2, false)).await;
    e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    assert_eq!(e.answer(&h, &p, false).await.status(), StatusCode::OK);
    let refused = e.events(&j).await;
    assert_eq!(refused, vec![json!({ "type": "join_declined", "id": p })]);
    // Asking again after a refusal looks the same to the joiner but never reaches the host.
    let p2 = e.join_ok(&j, &id).await;
    assert_eq!(e.join_ok(&j, &id).await, p2, "coalesced");
    assert_eq!(e.hub.queued(&pk(&h)), 0, "no new notice for the host");
    assert_eq!(e.answer(&h, &p2, true).await.status(), StatusCode::NOT_FOUND, "nothing to answer");
    // A listing that went away reads the same.
    let r = e.req(&h, "DELETE", &format!("/v1/listings/{id}"), None).await;
    assert_eq!(r.status(), StatusCode::NO_CONTENT);
    let gone = e.events(&j).await;
    assert_eq!(gone, vec![json!({ "type": "join_declined", "id": p2 })]);
    // As does a request that lapsed (told by the sweep).
    let id = e.publish(&h, listing(2, false)).await;
    let p3 = e.join_ok(&j, &id).await;
    e.clock.advance(31_000);
    e.finder.sweep(e.now());
    assert_eq!(e.events(&j).await, vec![json!({ "type": "join_declined", "id": p3 })]);
    assert_eq!(e.finder.tickets().len(), 0, "no ticket was made for any of them (the host's own lapsed)");
}

#[tokio::test]
async fn unknown_listing_and_blocked_host_answer_identically() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, j_tag) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(2, false)).await;
    e.block(&h, &j_tag).await;
    let a = e.join(&j, &id).await;
    let b = e.join(&j, &"ab".repeat(16)).await;
    let c = e.join(&j, "zz").await;
    let (sa, sb, sc) = (a.status(), b.status(), c.status());
    let (mut ba, mut bb, mut bc) = (body_json(a).await, body_json(b).await, body_json(c).await);
    for v in [&mut ba, &mut bb, &mut bc] {
        v.as_object_mut().unwrap().remove("server_ms");
    }
    assert_eq!((sa, sb, sc), (StatusCode::NOT_FOUND, StatusCode::NOT_FOUND, StatusCode::NOT_FOUND));
    assert_eq!(ba, bb);
    assert_eq!(bb, bc);
    // A friends-only listing of a non-friend answers the same.
    let (f, _) = e.user(3, "Friendly").await;
    let fid = e.publish(&f, listing(2, true)).await;
    let d = e.join(&j, &fid).await;
    assert_eq!(d.status(), StatusCode::NOT_FOUND);
    let mut bd = body_json(d).await;
    bd.as_object_mut().unwrap().remove("server_ms");
    assert_eq!(bd, ba);
}

#[tokio::test]
async fn non_host_cannot_answer_join() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let (x, _) = e.user(3, "Other").await;
    let id = e.publish(&h, listing(2, false)).await;
    e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    for who in [&x, &j] {
        assert_eq!(e.answer(who, &p, true).await.status(), StatusCode::NOT_FOUND);
    }
    assert_eq!(e.hub.queued(&pk(&j)), 0);
    assert_eq!(e.finder.pending_count(), 1, "still waiting for the host");
    assert_eq!(e.answer(&h, &p, true).await.status(), StatusCode::OK);
    // Bad bodies.
    let p = "cd".repeat(16);
    let r = e.req(&h, "POST", &format!("/v1/joins/{p}/answer"), Some(json!({ "accept": "yes" }))).await;
    assert_eq!(r.status(), StatusCode::BAD_REQUEST);
}

#[tokio::test]
async fn ticket_expires_after_30s() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(2, false)).await;
    let (_, host_ticket) = e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    e.answer(&h, &p, true).await;
    let t = e.ticket_of(&j).await.unwrap();
    assert_eq!(e.free_of(&h, &id).await, Some(1));
    e.clock.advance(30_000);
    assert!(e.redeem(&t, &j).is_none(), "expired");
    assert!(e.redeem(&host_ticket, &h).is_none(), "the host's too");
    // The lapsed ticket gives its slot back.
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    assert_eq!(e.free_of(&h, &id).await, Some(2));
    e.finder.sweep(e.now());
    assert_eq!(e.finder.tickets().len(), 0);
}

#[tokio::test]
async fn wrong_joiner_does_not_consume_ticket() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let (x, _) = e.user(3, "Other").await;
    let id = e.publish(&h, listing(2, false)).await;
    e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    e.answer(&h, &p, true).await;
    let t = e.ticket_of(&j).await.unwrap();
    for _ in 0..3 {
        assert!(e.redeem(&t, &x).is_none());
    }
    let s = e.redeem(&t, &j).unwrap();
    assert_eq!(s.slot, 1);
}

#[tokio::test]
async fn rooms_capped_per_key_and_per_address() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (f, f_tag) = e.user(2, "Pal").await;
    e.befriend(&h, &h_tag, &f, &f_tag).await;
    // Per key: 2 rooms (a listing room and an invitation room).
    let id = e.publish(&h, listing(2, false)).await;
    let r = e.room_raw(&h, json!({ "listing_id": id }), addr(1)).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    let first = body_json(r).await["room"].as_str().unwrap().to_string();
    let r = e.room_raw(&h, json!({ "invite_tag": f_tag }), addr(1)).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    assert_eq!(e.finder.rooms().len(), 2);
    let r = e.room_raw(&h, json!({ "invite_tag": f_tag }), addr(2)).await;
    assert_eq!(r.status(), StatusCode::CONFLICT);
    assert_eq!(body_json(r).await["error"], "limit");
    // A closed room frees its place.
    e.finder.rooms().close(&unhex16(&first));
    let r = e.room_raw(&h, json!({ "invite_tag": f_tag }), addr(1)).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    // Per address: 4 rooms, whoever asks (IPv6 by /64).
    let from = |n: u16| SocketAddr::new(IpAddr::V6(format!("2001:db8:1:2::{n:x}").parse().unwrap()), 4000);
    let mut ok = 0;
    for n in 0..6u16 {
        let (k, _) = e.user(10 + n, &format!("K{n}")).await;
        let id = e.publish(&k, listing(1, false)).await;
        let r = e.room_raw(&k, json!({ "listing_id": id }), from(n)).await;
        if r.status() == StatusCode::CREATED {
            ok += 1;
        } else {
            assert_eq!(r.status(), StatusCode::CONFLICT);
        }
    }
    assert_eq!(ok, 4);
    // A room for a listing that is not mine, or twice for one listing, is refused.
    let (o, _) = e.user(50, "Owner").await;
    let oid = e.publish(&o, listing(1, false)).await;
    let r = e.room_raw(&h, json!({ "listing_id": oid }), addr(3)).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    let (orid, _) = e.room_for(&o, &oid).await;
    let r = e.room_raw(&o, json!({ "listing_id": oid }), addr(3)).await;
    assert_eq!(r.status(), StatusCode::CREATED, "the same room, a fresh host ticket");
    assert_eq!(body_json(r).await["room"], orid);
    // Body: exactly one of listing_id and invite_tag.
    let r = e.room_raw(&o, json!({}), addr(3)).await;
    assert_eq!(r.status(), StatusCode::BAD_REQUEST);
    let r = e.room_raw(&o, json!({ "listing_id": oid, "invite_tag": "A#1000" }), addr(3)).await;
    assert_eq!(r.status(), StatusCode::BAD_REQUEST);
}

#[tokio::test]
async fn join_pending_flood_is_bounded() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let id = e.publish(&h, listing(3, false)).await;
    e.room_for(&h, &id).await;
    // Something else the host must not lose.
    let (f, _) = e.user(2, "Friend").await;
    let r = e.req(&f, "POST", "/v1/friends/request", Some(json!({ "tag": h_tag }))).await;
    assert_eq!(r.status(), StatusCode::OK);
    let cap = Config::default().finder_pending_per_listing;
    let mut accepted = 0;
    for n in 0..100u16 {
        let (k, _) = e.user(1000 + n, &format!("Bot{n}")).await;
        let from = addr(10 + (n % 200) as u8);
        let r = e.join_from(&k, &id, from).await;
        match r.status() {
            StatusCode::ACCEPTED => accepted += 1,
            s => {
                assert_eq!(s, StatusCode::CONFLICT);
                assert_eq!(body_json(r).await["error"], "busy");
            }
        }
        // Repeats from one joiner coalesce.
        e.join_from(&k, &id, from).await;
    }
    assert_eq!(accepted, cap);
    assert_eq!(e.finder.pending_count(), cap);
    assert_eq!(e.hub.queued(&pk(&h)), cap + 1, "one notice per pending join, plus the friend request");
    // After they lapse, a second wave replaces the first: the host's queue never grows past the cap.
    e.clock.advance(31_000);
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    for n in 0..100u16 {
        let (k, _) = e.user(3000 + n, &format!("Wave{n}")).await;
        e.join_from(&k, &id, addr(10 + (n % 200) as u8)).await;
    }
    assert_eq!(e.finder.pending_count(), cap);
    assert_eq!(e.hub.queued(&pk(&h)), cap + 1);
    let ev = e.events(&h).await;
    assert!(ev.iter().any(|v| v["type"] == "friend_request"), "not flushed out");
}

#[tokio::test]
async fn listing_slots_decrease_when_accepted_and_free_when_room_member_leaves() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (a, _) = e.user(2, "Ann").await;
    let (b, _) = e.user(3, "Ben").await;
    let (c, _) = e.user(4, "Cid").await;
    let id = e.publish(&h, listing(2, false)).await;
    let (room, host_ticket) = e.room_for(&h, &id).await;
    let room = unhex16(&room);
    e.redeem(&host_ticket, &h).unwrap();
    let pa = e.join_ok(&a, &id).await;
    e.answer(&h, &pa, true).await;
    assert_eq!(e.free_of(&c, &id).await, Some(1));
    let ta = e.ticket_of(&a).await.unwrap();
    let sa = e.redeem(&ta, &a).unwrap();
    assert_eq!(e.free_of(&c, &id).await, Some(1), "a member holds the slot");
    let pb = e.join_ok(&b, &id).await;
    e.answer(&h, &pb, true).await;
    let tb = e.ticket_of(&b).await.unwrap();
    let sb = e.redeem(&tb, &b).unwrap();
    assert_ne!(sa.slot, sb.slot);
    assert_eq!(e.free_of(&c, &id).await, None, "a full listing is not shown");
    // Full: a join is refused, and the host cannot accept past the slots either.
    let r = e.join(&c, &id).await;
    assert_eq!(r.status(), StatusCode::CONFLICT);
    assert_eq!(body_json(r).await["error"], "full");
    // A member leaves: its slot is free again.
    e.finder.rooms().leave(&room, sa.slot, &finder::key_hash(&pk(&a)));
    assert_eq!(e.free_of(&c, &id).await, Some(1));
    let pc = e.join_ok(&c, &id).await;
    assert_eq!(e.answer(&h, &pc, true).await.status(), StatusCode::OK);
    let tc = e.ticket_of(&c).await.unwrap();
    assert_eq!(e.redeem(&tc, &c).unwrap().slot, sa.slot, "the freed slot is reused");
    // The host leaving closes the room.
    e.finder.rooms().leave(&room, 0, &finder::key_hash(&pk(&h)));
    assert!(e.finder.rooms().members(&room).is_none());
    assert_eq!(e.finder.rooms().len(), 0);
}

#[tokio::test]
async fn friends_only_listing_hidden_from_non_friends() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (f, f_tag) = e.user(2, "Friend").await;
    let (s, _) = e.user(3, "Stranger").await;
    e.befriend(&h, &h_tag, &f, &f_tag).await;
    let id = e.publish(&h, listing(2, true)).await;
    assert!(e.list(&s).await.is_empty());
    assert_eq!(e.join(&s, &id).await.status(), StatusCode::NOT_FOUND);
    let got = e.list(&f).await;
    assert_eq!(got.len(), 1);
    assert_eq!(got[0]["friend"], true);
    e.join_ok(&f, &id).await;
    // Ending the friendship hides it again.
    let r = e.req(&h, "POST", "/v1/friends/remove", Some(json!({ "tag": f_tag }))).await;
    assert_eq!(r.status(), StatusCode::OK);
    assert!(e.list(&f).await.is_empty());
}

#[tokio::test]
async fn listing_removed_when_host_deleted_or_banned() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (g, _) = e.user(2, "Gone").await;
    let (v, _) = e.user(3, "Viewer").await;
    let banned_id = e.publish(&h, listing(2, false)).await;
    let gone_id = e.publish(&g, listing(2, false)).await;
    let (room, _) = e.room_for(&g, &gone_id).await;
    assert_eq!(e.list(&v).await.len(), 2);
    e.store.ban_async(pk(&h)).await.unwrap();
    let ids = e.ids(&v).await;
    assert_eq!(ids, vec![gone_id.clone()], "a banned host's listing is not shown");
    assert_eq!(e.join(&v, &banned_id).await.status(), StatusCode::NOT_FOUND);
    e.finder.sweep(e.now());
    assert_eq!(e.finder.listing_count(), 1, "and the sweep drops it");
    let r = e.req(&g, "DELETE", "/v1/me", None).await;
    assert_eq!(r.status(), StatusCode::NO_CONTENT);
    assert!(e.list(&v).await.is_empty());
    assert_eq!(e.finder.listing_count(), 0);
    assert!(e.finder.rooms().members(&unhex16(&room)).is_none(), "its room is closed");
}

#[tokio::test]
async fn invite_flow_gives_friend_a_ticket_only_after_accept() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (f, f_tag) = e.user(2, "Friend").await;
    let (s, s_tag) = e.user(3, "Stranger").await;
    e.befriend(&h, &h_tag, &f, &f_tag).await;
    // Only a friend can be invited; a stranger's tag is a generic not_found and makes no room.
    let r = e.room_raw(&h, json!({ "invite_tag": s_tag }), addr(1)).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    assert_eq!(e.finder.rooms().len(), 0);
    assert_eq!(e.hub.queued(&pk(&s)), 0);
    let r = e.room_raw(&h, json!({ "invite_tag": f_tag }), addr(1)).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    let v = body_json(r).await;
    let room = v["room"].as_str().unwrap().to_string();
    let tickets = e.finder.tickets().len();
    assert_eq!(tickets, 1, "the host's ticket only");
    assert_eq!(e.events(&f).await, vec![json!({ "type": "invite", "room": room, "tag": h_tag })]);
    // The stranger cannot take the invitation.
    let r = e.req(&s, "POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    assert_eq!(e.finder.tickets().len(), 1);
    // The friend accepts and gets a ticket bound to it.
    let r = e.req(&f, "POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    assert_eq!(r.status(), StatusCode::OK);
    let v = body_json(r).await;
    assert_eq!(v["room"], room.as_str());
    assert_eq!(v["host_key_hash"], hex(&finder::key_hash(&pk(&h))).as_str(), "the host's key hash, not the friend's");
    let t = v["ticket"].as_str().unwrap().to_string();
    assert!(e.redeem(&t, &s).is_none());
    let slot = e.redeem(&t, &f).unwrap();
    assert_eq!((hex(&slot.room), slot.host), (room.clone(), false));
    // An invitation is used once.
    let r = e.req(&f, "POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    // More friends join the same room by POST /v1/rooms/{id}/invite.
    let (g, g_tag) = e.user(4, "Gal").await;
    e.befriend(&h, &h_tag, &g, &g_tag).await;
    let r = e.req(&h, "POST", &format!("/v1/rooms/{room}/invite"), Some(json!({ "tag": g_tag }))).await;
    assert_eq!(r.status(), StatusCode::OK);
    assert_eq!(e.events(&g).await.len(), 1);
    // An invitation lapses after 30 s.
    e.clock.advance(30_000);
    let r = e.req(&g, "POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
}

// ---------------------------------------------------------------------------------------------
// Fix round 1.

#[tokio::test]
async fn new_key_cannot_join_public_listing() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (n, n_tag) = e.user_at_now(2, "Newbie").await;
    let id = e.publish(&h, listing(2, false)).await;
    let r = e.join(&n, &id).await;
    assert_eq!(r.status(), StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(body_json(r).await["error"], "too_soon");
    assert_eq!(e.hub.queued(&pk(&h)), 0);
    // A friend of the host is exempt, and so is a friends-only listing.
    e.befriend(&h, &h_tag, &n, &n_tag).await;
    e.join_ok(&n, &id).await;
    let (h2, h2_tag) = e.user(3, "Host2").await;
    e.befriend(&h2, &h2_tag, &n, &n_tag).await;
    let fid = e.publish(&h2, listing(2, true)).await;
    e.join_ok(&n, &fid).await;
}

#[tokio::test]
async fn friends_bypass_full_pending_table() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let id = e.publish(&h, listing(3, false)).await;
    let cap = Config::default().finder_pending_per_listing;
    let reserved = Config::default().finder_pending_friends_reserved;
    for n in 0..cap as u16 {
        let (k, _) = e.user(100 + n, &format!("Bot{n}")).await;
        assert_eq!(e.join_from(&k, &id, addr(10 + n as u8)).await.status(), StatusCode::ACCEPTED);
    }
    let (s, _) = e.user(99, "Stranger").await;
    assert_eq!(e.join_from(&s, &id, addr(200)).await.status(), StatusCode::CONFLICT);
    let mut friends = Vec::new();
    for n in 0..=reserved as u16 {
        let (f, f_tag) = e.user(500 + n, &format!("Pal{n}")).await;
        e.befriend(&h, &h_tag, &f, &f_tag).await;
        friends.push(f);
    }
    for (i, f) in friends.iter().enumerate() {
        let r = e.join(f, &id).await;
        let want = if i < reserved { StatusCode::ACCEPTED } else { StatusCode::CONFLICT };
        assert_eq!(r.status(), want, "friend {i}");
    }
    assert_eq!(e.finder.pending_count(), cap + reserved);
    assert!(e.hub.queued(&pk(&h)) < Config::default().events_queue_cap);
}

#[tokio::test]
async fn pending_joins_capped_per_48() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let id = e.publish(&h, listing(3, false)).await;
    let per = Config::default().finder_pending_per_addr48;
    let site = |n: u16| SocketAddr::new(IpAddr::V6(format!("2001:db8:7:{n:x}::1").parse().unwrap()), 1);
    let mut ok = 0;
    for n in 0..(per as u16 + 3) {
        let (k, _) = e.user(100 + n, &format!("Bot{n}")).await;
        match e.join_from(&k, &id, site(n)).await.status() {
            StatusCode::ACCEPTED => ok += 1,
            st => assert_eq!(st, StatusCode::CONFLICT),
        }
    }
    assert_eq!(ok, per, "one /48 holds at most {per} of a listing's pending joins");
    let (o, _) = e.user(50, "Other").await;
    let other = SocketAddr::new(IpAddr::V6("2001:db8:8::1".parse().unwrap()), 1);
    assert_eq!(e.join_from(&o, &id, other).await.status(), StatusCode::ACCEPTED);
}

/// Publish, room, accept `who` into the room and redeem; the slot.
async fn seat(e: &mut Env, h: &SigningKey, id: &str, who: &SigningKey) -> RoomSlot {
    let p = e.join_ok(who, id).await;
    assert_eq!(e.answer(h, &p, true).await.status(), StatusCode::OK);
    let t = e.ticket_of(who).await.unwrap();
    e.redeem(&t, who).unwrap()
}

#[tokio::test]
async fn stale_kick_does_not_remove_new_member() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (g, g_tag) = e.user(2, "Guest").await;
    let (n, _) = e.user(3, "Newcomer").await;
    let id = e.publish(&h, listing(1, false)).await;
    e.room_for(&h, &id).await;
    let old = seat(&mut e, &h, &id, &g).await;
    assert_eq!(old.slot, 1);
    e.block(&h, &g_tag).await;
    // The kicked slot stays reserved until the relay took the kick or 10 s passed.
    assert_eq!(e.join(&n, &id).await.status(), StatusCode::CONFLICT, "full while the kick is open");
    e.clock.advance(10_000);
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    let new = seat(&mut e, &h, &id, &n).await;
    assert_eq!(new.slot, 1);
    // Now the relay processes the old kick: only the matching member goes.
    let rooms = e.finder.rooms();
    let kicks = rooms.take_kicks(&old.room).unwrap();
    assert_eq!(kicks, vec![(1, old.key_hash)]);
    for (slot, kh) in kicks {
        rooms.leave(&old.room, slot, &kh);
    }
    assert_eq!(rooms.members(&old.room).unwrap(), vec![(1, new.key_hash)]);
}

#[tokio::test]
async fn redeem_never_replaces_another_member() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (g, _) = e.user(2, "Guest").await;
    let (x, _) = e.user(3, "Other").await;
    let id = e.publish(&h, listing(2, false)).await;
    let (room, host_ticket) = e.room_for(&h, &id).await;
    let room = unhex16(&room);
    e.redeem(&host_ticket, &h).unwrap();
    // Two tickets for one slot cannot exist, but a host ticket for another key cannot be made
    // either; the closest case: a second host ticket redeemed while the host sits in slot 0 is a
    // reconnect of the same key and keeps one member.
    let t = e.finder.tickets().mint_host_ticket(&room, &pk(&h), e.now()).unwrap();
    assert_eq!(e.redeem(&hex(&t), &h).unwrap().slot, 0);
    let s = seat(&mut e, &h, &id, &g).await;
    assert_eq!(e.finder.rooms().members(&room).unwrap().len(), 2);
    // A leave with the wrong key hash removes nobody.
    e.finder.rooms().leave(&room, s.slot, &finder::key_hash(&pk(&x)));
    assert_eq!(e.finder.rooms().members(&room).unwrap().len(), 2);
}

#[tokio::test]
async fn rooms_capped_per_48_and_new_keys_limited() {
    let mut e = env();
    let site = |n: u16| SocketAddr::new(IpAddr::V6(format!("2001:db8:9:{n:x}::1").parse().unwrap()), 1);
    let mut ok = 0;
    for n in 0..12u16 {
        let (k, _) = e.user(10 + n, &format!("K{n}")).await;
        let id = e.publish(&k, listing(1, false)).await;
        if e.room_raw(&k, json!({ "listing_id": id }), site(n)).await.status() == StatusCode::CREATED {
            ok += 1;
        }
    }
    assert_eq!(ok, Config::default().relay_rooms_per_addr48 as usize, "one /48 holds 8 rooms");
    // A new key: no room for a public listing (it cannot publish one anyway), one room for a
    // friends-only listing or an invitation.
    let (n, n_tag) = e.user_at_now(100, "Newbie").await;
    let (f, f_tag) = e.user(101, "Pal").await;
    e.befriend(&f, &f_tag, &n, &n_tag).await;
    let id = e.publish(&n, listing(1, true)).await;
    let r = e.room_raw(&n, json!({ "listing_id": id }), addr(50)).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    let r = e.room_raw(&n, json!({ "invite_tag": f_tag }), addr(50)).await;
    assert_eq!(r.status(), StatusCode::CONFLICT, "one room for a new key");
}

#[tokio::test]
async fn listings_reserve_share_for_aged_keys() {
    let config = Config { listings_max: 10, rooms_max: 10, ..cfg() };
    let mut e = env_with(&config);
    // New keys fill at most 80 %.
    let mut ok = 0;
    for n in 0..10u16 {
        let (k, _) = e.user_at_now(10 + n, &format!("New{n}")).await;
        let r = e.req(&k, "POST", "/v1/listings", Some(listing(1, true))).await;
        if r.status() == StatusCode::CREATED {
            ok += 1;
        } else {
            assert_eq!(r.status(), StatusCode::SERVICE_UNAVAILABLE);
        }
    }
    assert_eq!(ok, 8);
    // Aged keys still get the rest.
    for n in 0..2u16 {
        let (k, _) = e.user(100 + n, &format!("Old{n}")).await;
        e.publish(&k, listing(1, false)).await;
    }
    let (k, _) = e.user(200, "Late").await;
    let r = e.req(&k, "POST", "/v1/listings", Some(listing(1, false))).await;
    assert_eq!(r.status(), StatusCode::SERVICE_UNAVAILABLE);
}

#[tokio::test]
async fn publish_at_cap_keeps_old_listing() {
    let config = Config { listings_max: 2, ..cfg() };
    let mut e = env_with(&config);
    let (a, _) = e.user(1, "Ann").await;
    let (b, _) = e.user(2, "Ben").await;
    let (c, _) = e.user(3, "Cid").await;
    e.publish(&a, listing(1, false)).await;
    e.publish(&b, listing(1, false)).await;
    // Replacing one's own listing needs no extra room.
    let a2 = e.publish(&a, listing(2, false)).await;
    let r = e.req(&c, "POST", "/v1/listings", Some(listing(1, false))).await;
    assert_eq!(r.status(), StatusCode::SERVICE_UNAVAILABLE);
    assert_eq!(e.free_of(&c, &a2).await, Some(2), "the full table took nothing away");
}

#[tokio::test]
async fn host_gets_new_ticket_for_own_room() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let id = e.publish(&h, listing(2, false)).await;
    let (room, t1) = e.room_for(&h, &id).await;
    e.clock.advance(31_000);
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    assert!(e.redeem(&t1, &h).is_none(), "lapsed");
    let (room2, t2) = e.room_for(&h, &id).await;
    assert_eq!(room2, room);
    let (_, t3) = e.room_for(&h, &id).await;
    assert!(e.redeem(&t2, &h).is_none(), "replaced by the newer one");
    assert_eq!(e.redeem(&t3, &h).unwrap().slot, 0);
    assert_eq!(e.finder.rooms().len(), 1);
}

#[tokio::test]
async fn idle_member_released_and_can_rejoin() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (g, _) = e.user(2, "Guest").await;
    let id = e.publish(&h, listing(1, false)).await;
    let (room, ht) = e.room_for(&h, &id).await;
    let room = unhex16(&room);
    e.redeem(&ht, &h).unwrap();
    let s = seat(&mut e, &h, &id, &g).await;
    assert_eq!(e.join(&g, &id).await.status(), StatusCode::CONFLICT, "already in");
    // The relay keeps the host fresh; the guest vanished without a leave.
    let host_touch = e.finder.rooms().toucher(&room, &finder::key_hash(&pk(&h))).unwrap();
    for _ in 0..4 {
        e.clock.advance(10_000);
        assert!(host_touch.touch(e.now()));
        e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    }
    e.finder.sweep(e.now());
    assert_eq!(e.finder.rooms().members(&room).unwrap(), vec![(0, finder::key_hash(&pk(&h)))]);
    assert_eq!(e.finder.rooms().take_kicks(&room), Some(vec![(s.slot, s.key_hash)]), "the relay drops it");
    // The guest can come back.
    e.clock.advance(10_000);
    assert!(host_touch.touch(e.now()));
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    let again = seat(&mut e, &h, &id, &g).await;
    assert_eq!(again.slot, s.slot);
}

#[tokio::test]
async fn block_race_is_closed() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let (k, _) = e.user(3, "Kid").await;
    let id = e.publish(&h, listing(2, false)).await;
    e.room_for(&h, &id).await;
    let p = e.join_ok(&k, &id).await;
    // A block the store has not committed yet (it raced the request) still counts: the finder
    // remembers the pair even with no shared room.
    e.finder.on_block(&pk(&h), &pk(&j), e.now());
    assert_eq!(e.join(&j, &id).await.status(), StatusCode::NOT_FOUND);
    e.finder.on_block(&pk(&k), &pk(&h), e.now());
    assert_eq!(e.answer(&h, &p, true).await.status(), StatusCode::NOT_FOUND);
    assert_eq!(e.ticket_of(&k).await, None);
}

#[tokio::test]
async fn invite_accept_checks_holder_and_keeps_invite_when_full() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (f, f_tag) = e.user(2, "Pal").await;
    let (j, _) = e.user(3, "Joiner").await;
    e.befriend(&h, &h_tag, &f, &f_tag).await;
    let id = e.publish(&h, listing(1, false)).await;
    let (room, _) = e.room_for(&h, &id).await;
    let r = e.req(&h, "POST", &format!("/v1/rooms/{room}/invite"), Some(json!({ "tag": f_tag }))).await;
    assert_eq!(r.status(), StatusCode::OK);
    // The only slot fills before the friend accepts: full, but the invitation survives.
    seat(&mut e, &h, &id, &j).await;
    let r = e.req(&f, "POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    assert_eq!(r.status(), StatusCode::CONFLICT);
    let rid = unhex16(&room);
    e.finder.rooms().leave(&rid, 1, &finder::key_hash(&pk(&j)));
    let r = e.req(&f, "POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    assert_eq!(r.status(), StatusCode::OK);
    // Holding a ticket, a second invitation cannot be taken twice.
    let r = e.req(&h, "POST", &format!("/v1/rooms/{room}/invite"), Some(json!({ "tag": f_tag }))).await;
    assert_eq!(r.status(), StatusCode::CONFLICT);
}

#[tokio::test]
async fn host_key_hash_is_the_rooms_host_and_vanishes_with_a_deleted_host() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (f, f_tag) = e.user(2, "Pal").await;
    let (j, _) = e.user(3, "Joiner").await;
    let (k, k_tag) = e.user(4, "Kin").await;
    e.befriend(&h, &h_tag, &f, &f_tag).await;
    let hh = hex(&finder::key_hash(&pk(&h)));
    // Every guest of one room hears the same host hash, never its own.
    let id = e.publish(&h, listing(3, false)).await;
    let (room, host_ticket) = e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    assert_eq!(e.answer(&h, &p, true).await.status(), StatusCode::OK);
    let ev = e.accepted_of(&j).await;
    assert_eq!(ev.len(), 1);
    assert_eq!(ev[0]["host_key_hash"], hh.as_str());
    let r = e.req(&h, "POST", &format!("/v1/rooms/{room}/invite"), Some(json!({ "tag": f_tag }))).await;
    assert_eq!(r.status(), StatusCode::OK);
    let r = e.req(&f, "POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    assert_eq!(body_json(r).await["host_key_hash"], hh.as_str());
    // The host's own answers (host ticket) carry no such field: the host knows its own key.
    let r = e.room_raw(&h, json!({ "listing_id": id }), addr(1)).await;
    let v = body_json(r).await;
    assert_eq!(v["ticket"].as_str().unwrap().len(), 32);
    assert!(v.get("host_key_hash").is_none(), "{v}");
    assert_ne!(v["ticket"], host_ticket.as_str());
    // A declined join and a plain failure carry no hash.
    let (d, _) = e.user(5, "Decl").await;
    let p = e.join_ok(&d, &id).await;
    assert_eq!(e.answer(&h, &p, false).await.status(), StatusCode::OK);
    assert!(e.accepted_of(&d).await.is_empty());
    // A host who deletes the account after accepting: its events are dropped, the guest hears no
    // hash (and no ticket); the invitation of its room answers a plain 404.
    let (g, g_tag) = e.user(6, "Gone").await;
    e.befriend(&g, &g_tag, &k, &k_tag).await;
    let gid = e.publish(&g, listing(2, false)).await;
    let (groom, _) = e.room_for(&g, &gid).await;
    let p = e.join_ok(&j, &gid).await;
    assert_eq!(e.answer(&g, &p, true).await.status(), StatusCode::OK);
    let r = e.req(&g, "POST", &format!("/v1/rooms/{groom}/invite"), Some(json!({ "tag": k_tag }))).await;
    assert_eq!(r.status(), StatusCode::OK);
    assert_eq!(e.req(&g, "DELETE", "/v1/me", None).await.status(), StatusCode::NO_CONTENT);
    assert!(e.accepted_of(&j).await.is_empty(), "no join_accepted from a deleted host");
    let r = e.req(&k, "POST", &format!("/v1/rooms/{groom}/invite/accept"), None).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    assert!(body_json(r).await.get("host_key_hash").is_none());
}

/// The guest's key hash (wire doc 2.7) reaches the host of the room only: in the `join_request`
/// of somebody who asked to join, and in the answer of a successful invitation of a friend. No
/// refusal carries it, and nobody else hears it.
#[tokio::test]
async fn guest_key_hash_reaches_the_host_only() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (f, f_tag) = e.user(2, "Pal").await;
    let (j, j_tag) = e.user(3, "Joiner").await;
    let (v, v_tag) = e.user(4, "Viewer").await;
    e.befriend(&h, &h_tag, &f, &f_tag).await;
    e.befriend(&v, &v_tag, &f, &f_tag).await;
    let jh = hex(&Sha256::digest(pk(&j)));
    let fh = hex(&Sha256::digest(pk(&f)));
    assert_eq!(jh, hex(&finder::key_hash(&pk(&j))));

    let id = e.publish(&h, listing(3, false)).await;
    let (room, _) = e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    assert_eq!(e.events(&h).await, vec![json!({ "type": "join_request", "id": p, "tag": j_tag, "key_hash": jh })]);
    assert!(e.events(&v).await.is_empty() && e.events(&f).await.is_empty() && e.events(&j).await.is_empty());
    assert_eq!(e.answer(&h, &p, true).await.status(), StatusCode::OK);
    let ticket = e.ticket_of(&j).await.unwrap();
    assert_eq!(hex(&e.redeem(&ticket, &j).unwrap().key_hash), jh, "what the relay will announce");

    // Refused invitations carry no hash: not a friend, an unknown tag, somebody else's room.
    let path = format!("/v1/rooms/{room}/invite");
    for (who, tag) in [(&h, &v_tag), (&h, &j_tag), (&h, &"Nobody#1234".to_string()), (&v, &f_tag), (&j, &f_tag)] {
        let r = e.req(who, "POST", &path, Some(json!({ "tag": tag }))).await;
        assert_eq!(r.status(), StatusCode::NOT_FOUND, "{tag}");
        let b = body_json(r).await;
        assert!(b.get("key_hash").is_none() && b["error"] == "not_found", "{b}");
    }
    // Somebody who already holds a place: refused, no hash.
    e.befriend(&h, &h_tag, &j, &j_tag).await;
    let r = e.req(&h, "POST", &path, Some(json!({ "tag": j_tag }))).await;
    assert_eq!(r.status(), StatusCode::CONFLICT);
    assert!(body_json(r).await.get("key_hash").is_none());
    e.events(&h).await;
    e.events(&j).await;

    // A friend: the answer names the invitee's hash; the invitee's event names nobody's.
    let r = e.req(&h, "POST", &path, Some(json!({ "tag": f_tag }))).await;
    assert_eq!(r.status(), StatusCode::OK);
    assert_eq!(body_json(r).await, json!({ "ok": true, "tag": f_tag, "key_hash": fh }));
    assert_eq!(e.events(&f).await, vec![json!({ "type": "invite", "room": room, "tag": h_tag })]);
    assert!(e.events(&h).await.is_empty());
    let r = e.req(&f, "POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    let t = body_json(r).await["ticket"].as_str().unwrap().to_string();
    assert_eq!(hex(&e.redeem(&t, &f).unwrap().key_hash), fh);

    // A block in either direction: refused, no hash.
    let (g, g_tag) = e.user(5, "Gal").await;
    e.befriend(&h, &h_tag, &g, &g_tag).await;
    e.block(&g, &h_tag).await;
    let r = e.req(&h, "POST", &path, Some(json!({ "tag": g_tag }))).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    assert!(body_json(r).await.get("key_hash").is_none());
}

/// Tags resolve by look-alike skeleton, so a caller may spell a friend's tag its own way. Both
/// answers that invite name the friend as the server has the tag, never as the caller typed it
/// (the client keys its pins by that string).
#[tokio::test]
async fn invite_answers_name_the_registered_tag_not_the_callers_spelling() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (m, m_tag) = e.user(2, "Misty").await;
    let (s, s_tag) = e.user(3, "Stranger").await;
    e.befriend(&h, &h_tag, &m, &m_tag).await;
    let mh = hex(&Sha256::digest(pk(&m)));
    let number = m_tag.rsplit_once('#').unwrap().1;
    // Not a friend, by any spelling: nothing about it comes back.
    let r = e.room_raw(&h, json!({ "invite_tag": s_tag.to_lowercase() }), addr(1)).await;
    assert_eq!(r.status(), StatusCode::NOT_FOUND);
    let b = body_json(r).await;
    assert!(b.get("tag").is_none() && b.get("key_hash").is_none(), "{b}");
    assert!(e.events(&s).await.is_empty());

    let r = e.room_raw(&h, json!({ "invite_tag": format!("misty#{number}") }), addr(1)).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    let v = body_json(r).await;
    assert_eq!((v["tag"].as_str(), v["key_hash"].as_str()), (Some(m_tag.as_str()), Some(mh.as_str())), "{v}");
    assert_eq!(v.as_object().unwrap().len(), 5, "room, ticket, slot, tag, key_hash: {v}");
    let room = v["room"].as_str().unwrap().to_string();
    for typed in [format!("MISTY#{number}"), format!("M1sty#{number}")] {
        let r = e.req(&h, "POST", &format!("/v1/rooms/{room}/invite"), Some(json!({ "tag": typed }))).await;
        assert_eq!(r.status(), StatusCode::OK, "{typed}");
        assert_eq!(body_json(r).await, json!({ "ok": true, "tag": m_tag, "key_hash": mh }), "{typed}");
    }
    // The host's ticket for a listing names nobody.
    let id = e.publish(&h, listing(2, false)).await;
    let r = e.room_raw(&h, json!({ "listing_id": id }), addr(1)).await;
    let v = body_json(r).await;
    assert!(v.get("tag").is_none() && v.get("key_hash").is_none(), "{v}");
}

#[tokio::test]
async fn republish_after_lapse_reattaches_room() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(2, false)).await;
    let (room, ht) = e.room_for(&h, &id).await;
    let rid = unhex16(&room);
    e.redeem(&ht, &h).unwrap();
    let host_touch = e.finder.rooms().toucher(&rid, &finder::key_hash(&pk(&h))).unwrap();
    e.clock.advance(61_000);
    assert!(host_touch.touch(e.now()));
    let id2 = e.publish(&h, listing(2, false)).await;
    let s = seat(&mut e, &h, &id2, &j).await;
    assert_eq!(hex(&s.room), room, "the live room serves the new listing");
}

#[tokio::test]
async fn banned_guest_kicked_by_sweep() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (g, _) = e.user(2, "Guest").await;
    let id = e.publish(&h, listing(2, false)).await;
    e.room_for(&h, &id).await;
    let s = seat(&mut e, &h, &id, &g).await;
    e.store.ban_async(pk(&g)).await.unwrap();
    e.finder.sweep(e.now());
    let rooms = e.finder.rooms();
    assert!(rooms.members(&s.room).unwrap().is_empty());
    assert_eq!(rooms.take_kicks(&s.room), Some(vec![(s.slot, s.key_hash)]));
    assert!(rooms.is_blocked(&s.room, &s.key_hash));
}

#[tokio::test]
async fn invites_coalesce_per_inviter() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (f, f_tag) = e.user(2, "Pal").await;
    e.befriend(&h, &h_tag, &f, &f_tag).await;
    let r = e.room_raw(&h, json!({ "invite_tag": f_tag }), addr(1)).await;
    let room = body_json(r).await["room"].as_str().unwrap().to_string();
    for _ in 0..5 {
        let r = e.req(&h, "POST", &format!("/v1/rooms/{room}/invite"), Some(json!({ "tag": f_tag }))).await;
        assert_eq!(r.status(), StatusCode::OK);
    }
    assert_eq!(e.hub.queued(&pk(&f)), 1);
}

#[tokio::test]
async fn unknown_rom_refused() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let mut b = listing(2, false);
    b["rom"] = json!(format!("eu-{}", "ab".repeat(20)));
    let r = e.req(&h, "POST", "/v1/listings", Some(b)).await;
    assert_eq!(r.status(), StatusCode::BAD_REQUEST);
    assert_eq!(body_json(r).await["error"], "invalid");
    // The table is config: a test fixture can list its own.
    let config = Config { known_roms: vec![format!("us-{}", "cd".repeat(20))], ..cfg() };
    let mut e = env_with(&config);
    let (h, _) = e.user(1, "Host").await;
    let mut b = listing(2, false);
    b["rom"] = json!(format!("us-{}", "cd".repeat(20)));
    assert_eq!(e.req(&h, "POST", "/v1/listings", Some(b)).await.status(), StatusCode::CREATED);
}

#[tokio::test]
async fn min_build_zero_skips_check() {
    let config = Config { min_build: 0, ..cfg() };
    let mut e = env_with(&config);
    let (h, _) = e.user(1, "Host").await;
    e.build = None;
    assert_eq!(e.req(&h, "GET", "/v1/listings", None).await.status(), StatusCode::OK);
    e.build = Some("junk".into());
    assert_eq!(e.req(&h, "GET", "/v1/listings", None).await.status(), StatusCode::OK);
}


// ---------------------------------------------------------------------------------------------
// Fix round 2.

#[tokio::test]
async fn room_removal_is_observable_by_the_relay() {
    let mut e = env();
    // A banned host: the sweep removes the room; the relay sees it through both handles.
    let (h, _) = e.user(1, "Host").await;
    let id = e.publish(&h, listing(2, false)).await;
    let (room, ht) = e.room_for(&h, &id).await;
    let rid = unhex16(&room);
    let hs = e.redeem(&ht, &h).unwrap();
    let rooms = e.finder.rooms();
    let t = rooms.toucher(&rid, &hs.key_hash).unwrap();
    assert!(t.touch(e.now()));
    assert_eq!(rooms.take_kicks(&rid), Some(vec![]));
    e.store.ban_async(pk(&h)).await.unwrap();
    e.finder.sweep(e.now());
    assert_eq!(rooms.take_kicks(&rid), None, "room gone: drop everyone");
    assert!(!t.touch(e.now()), "a toucher of a removed room says so");
    // A deleted host likewise.
    let (d, _) = e.user(2, "Gone").await;
    let id = e.publish(&d, listing(2, false)).await;
    let (room, dt) = e.room_for(&d, &id).await;
    let rid = unhex16(&room);
    let ds = e.redeem(&dt, &d).unwrap();
    let t = rooms.toucher(&rid, &ds.key_hash).unwrap();
    let r = e.req(&d, "DELETE", "/v1/me", None).await;
    assert_eq!(r.status(), StatusCode::NO_CONTENT);
    assert_eq!(rooms.take_kicks(&rid), None);
    assert!(!t.touch(e.now()));
    // A lapsed room is not revived by a late touch.
    let (l, _) = e.user(3, "Lapse").await;
    let id = e.publish(&l, listing(2, false)).await;
    let (room, lt) = e.room_for(&l, &id).await;
    let rid = unhex16(&room);
    let ls = e.redeem(&lt, &l).unwrap();
    let t = rooms.toucher(&rid, &ls.key_hash).unwrap();
    e.clock.advance(121_000);
    assert!(!t.touch(e.now()));
    e.finder.sweep(e.now());
    assert_eq!(rooms.take_kicks(&rid), None);
}

#[tokio::test]
async fn reconnect_keeps_old_toucher_counting() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (g, _) = e.user(2, "Guest").await;
    let id = e.publish(&h, listing(1, false)).await;
    let (room, ht) = e.room_for(&h, &id).await;
    let rid = unhex16(&room);
    let hs = e.redeem(&ht, &h).unwrap();
    let host_t = e.finder.rooms().toucher(&rid, &hs.key_hash).unwrap();
    let s = seat(&mut e, &h, &id, &g).await;
    let old_t = e.finder.rooms().toucher(&rid, &s.key_hash).unwrap();
    // The guest's connection stalls past the idle time (not yet swept) and it reconnects with
    // a fresh ticket into the same slot.
    e.clock.advance(31_000);
    assert!(host_t.touch(e.now()));
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    let again = seat(&mut e, &h, &id, &g).await;
    assert_eq!(again.slot, s.slot);
    // The relay keeps using the handle it already had.
    for _ in 0..3 {
        e.clock.advance(20_000);
        assert!(host_t.touch(e.now()));
        assert!(old_t.touch(e.now()));
    }
    e.finder.sweep(e.now());
    assert_eq!(e.finder.rooms().members(&rid).unwrap().len(), 2, "the old toucher still counts");
}

#[tokio::test]
async fn redeem_refused_while_old_member_is_live_and_slot_not_leaked() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (g, _) = e.user(2, "Guest").await;
    let (n, _) = e.user(3, "Newcomer").await;
    let id = e.publish(&h, listing(1, false)).await;
    let (room, _) = e.room_for(&h, &id).await;
    let rid = unhex16(&room);
    let s = seat(&mut e, &h, &id, &g).await;
    let g_t = e.finder.rooms().toucher(&rid, &s.key_hash).unwrap();
    // g idles past 30 s (not swept yet): its slot counts as free and n is accepted into it.
    e.clock.advance(31_000);
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    let p = e.join_ok(&n, &id).await;
    assert_eq!(e.answer(&h, &p, true).await.status(), StatusCode::OK);
    let t = e.ticket_of(&n).await.unwrap();
    // g comes back to life before n arrives: n's redeem is refused, nobody is replaced.
    assert!(g_t.touch(e.now()));
    assert!(e.redeem(&t, &n).is_none());
    assert_eq!(e.finder.rooms().members(&rid).unwrap(), vec![(s.slot, s.key_hash)]);
    // The refused ticket lapses and leaks nothing.
    e.clock.advance(30_000);
    assert!(g_t.touch(e.now()));
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    e.finder.sweep(e.now());
    assert!(e.finder.tickets().is_empty());
    e.finder.rooms().leave(&rid, s.slot, &s.key_hash);
    assert_eq!(e.free_of(&h, &id).await, Some(1));
}

#[tokio::test]
async fn idle_holder_is_replaced_and_kicked() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (g, _) = e.user(2, "Guest").await;
    let (n, _) = e.user(3, "Newcomer").await;
    let id = e.publish(&h, listing(1, false)).await;
    let (room, _) = e.room_for(&h, &id).await;
    let rid = unhex16(&room);
    let s = seat(&mut e, &h, &id, &g).await;
    e.clock.advance(31_000);
    e.req(&h, "POST", &format!("/v1/listings/{id}/heartbeat"), None).await;
    let ns = seat(&mut e, &h, &id, &n).await;
    assert_eq!(ns.slot, s.slot);
    assert_eq!(e.finder.rooms().members(&rid).unwrap(), vec![(ns.slot, ns.key_hash)]);
    assert_eq!(e.finder.rooms().take_kicks(&rid), Some(vec![(s.slot, s.key_hash)]));
}

#[tokio::test]
async fn declined_ghost_gets_the_same_full_answer() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let (m, _) = e.user(3, "Member").await;
    let (o, _) = e.user(4, "Other").await;
    let id = e.publish(&h, listing(1, false)).await;
    e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    e.answer(&h, &p, false).await;
    seat(&mut e, &h, &id, &m).await;
    let a = e.join(&j, &id).await;
    let b = e.join(&o, &id).await;
    assert_eq!((a.status(), b.status()), (StatusCode::CONFLICT, StatusCode::CONFLICT));
    assert_eq!(body_json(a).await["error"], body_json(b).await["error"]);
}

#[tokio::test]
async fn declined_survives_republish() {
    let mut e = env();
    let (h, _) = e.user(1, "Host").await;
    let (j, _) = e.user(2, "Joiner").await;
    let id = e.publish(&h, listing(2, false)).await;
    let p = e.join_ok(&j, &id).await;
    e.answer(&h, &p, false).await;
    e.events(&h).await;
    let id2 = e.publish(&h, listing(3, false)).await;
    e.join_ok(&j, &id2).await;
    assert_eq!(e.hub.queued(&pk(&h)), 0, "still refused after the republish");
}

#[tokio::test]
async fn answer_gives_no_second_ticket_to_a_holder() {
    let mut e = env();
    let (h, h_tag) = e.user(1, "Host").await;
    let (j, j_tag) = e.user(2, "Joiner").await;
    e.befriend(&h, &h_tag, &j, &j_tag).await;
    let id = e.publish(&h, listing(2, false)).await;
    let (room, _) = e.room_for(&h, &id).await;
    let p = e.join_ok(&j, &id).await;
    // Meanwhile j took an invitation to the same room.
    let r = e.req(&h, "POST", &format!("/v1/rooms/{room}/invite"), Some(json!({ "tag": j_tag }))).await;
    assert_eq!(r.status(), StatusCode::OK);
    let r = e.req(&j, "POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    assert_eq!(r.status(), StatusCode::OK);
    let tickets = e.finder.tickets().len();
    let r = e.answer(&h, &p, true).await;
    assert_eq!(r.status(), StatusCode::CONFLICT);
    assert_eq!(body_json(r).await["error"], "already_joined");
    assert_eq!(e.finder.tickets().len(), tickets, "no second ticket");
}
