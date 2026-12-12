//! Reports, automatic actions, bans and the admin CLI.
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
use skypc_server::auth::{self, BanCheck, canonical, key_id};
use skypc_server::finder::key_hash;
use skypc_server::server::{AppState, router};
use skypc_server::store::Store;
use skypc_server::tags::TagError;
use skypc_server::{Clock, Config, TestClock};
use tower::ServiceExt;

const T0: u64 = 1_800_000_000_000;
const AUD: &str = "online.skypc.test";
const SKEW: u64 = 60_000;
const START: u64 = T0 - SKEW - 1000;
const DAY: u64 = 86_400_000;
const HOUR: u64 = 3_600_000;
const BUILD: &str = "120-1a2b3c";
const ROM: &str = "eu-c838a5adf1ed32d2da8454976e5b1a1aa189c139";
const SQL_REPORTS: &str = "SELECT COUNT(*) FROM reports";

struct Env {
    app: Router,
    clock: Arc<TestClock>,
    store: Store,
    state: AppState,
    config: Config,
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
        finder_create_per_min: 6000,
        finder_create_burst: 1000,
        finder_write_per_min: 6000,
        finder_write_burst: 1000,
        finder_read_per_min: 6000,
        finder_read_burst: 1000,
        finder_addr_per_min: 600_000,
        finder_addr_burst: 100_000,
        auth_addr_per_s: 100_000,
        auth_addr_burst: 100_000,
        // Most tests are not about the report bucket.
        report_per_min: 60_000,
        report_burst: 10_000,
        report_daily_cap: 1000,
        ..Config::default()
    }
}

fn env_with(config: &Config) -> Env {
    env_at(config, std::path::Path::new(":memory:"))
}

fn env_at(config: &Config, path: &std::path::Path) -> Env {
    let clock = Arc::new(TestClock::new(START));
    let store = Store::open_configured(path, clock.clone() as Arc<dyn Clock>, config).unwrap();
    let state = AppState::new(config, clock.clone() as Arc<dyn Clock>, store.clone()).unwrap();
    clock.advance(T0 - START);
    Env { app: router(state.clone()), clock, store, state, config: config.clone(), nonce_ctr: 0 }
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

/// Status and body of an answer without the `server_ms` field (it differs between calls).
async fn shape(r: Response) -> (StatusCode, Value) {
    let s = r.status();
    let mut v = body_json(r).await;
    if let Some(o) = v.as_object_mut() {
        o.remove("server_ms");
    }
    (s, v)
}

fn args(s: &str) -> Vec<String> {
    s.split_whitespace().map(str::to_string).collect()
}

impl Env {
    fn now(&self) -> u64 {
        self.clock.now_ms()
    }

    fn signed(&mut self, key: &SigningKey, method: &str, pq: &str, body: &[u8]) -> Request<Body> {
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
        r.extensions_mut().insert(ConnectInfo(addr(1)));
        r
    }

    async fn req(&mut self, key: &SigningKey, method: &str, path: &str, body: Option<Value>) -> Response {
        let b = body.map(|v| v.to_string()).unwrap_or_default();
        let r = self.signed(key, method, path, b.as_bytes());
        self.app.clone().oneshot(r).await.unwrap()
    }

    async fn report(&mut self, key: &SigningKey, tag: &str, reason: u8) -> Response {
        self.req(key, "POST", "/v1/reports", Some(json!({ "tag": tag, "reason": reason }))).await
    }

    async fn user_at(&self, seed: u16, name: &str, created: u64) -> (SigningKey, String) {
        let k = sk(seed);
        let tag = self.store.assign_tag_async(pk(&k), name, created).await.unwrap();
        (k, tag.to_string())
    }

    /// An account registered a day ago (aged).
    async fn user(&self, seed: u16, name: &str) -> (SigningKey, String) {
        self.user_at(seed, name, self.now() - DAY).await
    }

    async fn count(&self, sql: &'static str) -> i64 {
        self.store
            .call_async(move |db| db.conn().query_row(sql, [], |r| r.get::<_, i64>(0)).unwrap())
            .await
            .unwrap()
    }

    async fn sweep(&self) {
        skypc_server::sweep::run_once(&self.state).await;
    }

    fn banned(&self, k: &SigningKey) -> bool {
        self.store.cache().banned(&pk(k))
    }

    fn muted(&self, k: &SigningKey) -> bool {
        self.store.cache().muted(&pk(k))
    }

    /// `n` aged accounts (seeds from `first`) each report `tag`.
    async fn pile_on(&mut self, first: u16, n: u16, tag: &str) {
        for i in 0..n {
            let (r, _) = self.user(first + i, &format!("Rep{}", first + i)).await;
            assert_eq!(self.report(&r, tag, 1).await.status(), StatusCode::OK);
        }
    }

    fn admin(&self, line: &str) -> Result<String, String> {
        skypc_server::admin::run(&args(line), &self.store, &self.config.admin_label, self.now())
    }
}

fn listing(slots: u8, friends_only: bool) -> Value {
    json!({
        "preset": 1, "tags": [0, 2], "place": 7, "slots": slots, "build": BUILD, "rom": ROM,
        "show_tag": true, "friends_only": friends_only,
    })
}

#[tokio::test]
async fn report_kept_30_days_then_deleted() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    let (_b, tb) = e.user(2, "Brock").await;
    let r = e.report(&a, &tb, 3).await;
    assert_eq!(shape(r).await, (StatusCode::OK, json!({ "ok": true })));
    // Only keys, a preset reason and the time: no address, no free text.
    let cols: Vec<String> = e
        .store
        .call_async(|db| {
            let mut st = db.conn().prepare("SELECT name FROM pragma_table_info('reports') ORDER BY cid").unwrap();
            st.query_map([], |r| r.get::<_, String>(0)).unwrap().map(Result::unwrap).collect()
        })
        .await
        .unwrap();
    assert_eq!(cols, ["id", "reported", "reporter", "title", "created_ms", "reason"]);
    let (reason, title): (i64, String) = e
        .store
        .call_async(|db| db.conn().query_row("SELECT reason, title FROM reports", [], |r| Ok((r.get(0)?, r.get(1)?))).unwrap())
        .await
        .unwrap();
    assert_eq!((reason, title.as_str()), (3, ""));
    e.clock.advance(29 * DAY);
    e.store.sweep_async().await.unwrap();
    assert_eq!(e.count(SQL_REPORTS).await, 1, "still kept on day 29");
    e.clock.advance(2 * DAY);
    e.store.sweep_async().await.unwrap();
    assert_eq!(e.count(SQL_REPORTS).await, 0, "deleted after 30 days");
}

#[tokio::test]
async fn report_survives_account_deletion() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    assert_eq!(e.report(&a, &tb, 1).await.status(), StatusCode::OK);
    assert_eq!(e.report(&b, &ta, 2).await.status(), StatusCode::OK);
    assert_eq!(e.req(&b, "DELETE", "/v1/me", None).await.status(), StatusCode::NO_CONTENT);
    // The report about the deleted key stays; the one it made goes.
    assert_eq!(e.count(SQL_REPORTS).await, 1);
    let about = pk(&b);
    let n = e
        .store
        .call_async(move |db| db.conn().query_row("SELECT COUNT(*) FROM reports WHERE reported = ?1", [about.as_slice()], |r| r.get::<_, i64>(0)).unwrap())
        .await
        .unwrap();
    assert_eq!(n, 1);
}

#[tokio::test]
async fn report_rows_survive_delete_me_for_30_days_then_swept() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    assert_eq!(e.report(&a, &tb, 4).await.status(), StatusCode::OK);
    assert_eq!(e.req(&b, "DELETE", "/v1/me", None).await.status(), StatusCode::NO_CONTENT);
    e.clock.advance(29 * DAY);
    e.sweep().await;
    assert_eq!(e.count(SQL_REPORTS).await, 1, "kept 29 days after the deletion");
    e.clock.advance(2 * DAY);
    e.sweep().await;
    assert_eq!(e.count(SQL_REPORTS).await, 0, "swept after 30");
    assert_eq!(e.count("SELECT COUNT(*) FROM accounts").await, 1, "only the reporter's account is left");
}

#[tokio::test]
async fn banned_key_cannot_register_again_with_same_key() {
    let e = env();
    let k = pk(&sk(5));
    let created = e.now();
    e.store.assign_tag_async(k, "Zed", created).await.unwrap();
    e.store.ban_async(k).await.unwrap();
    assert!(e.store.delete_key_async(k, created).await.unwrap());
    let again = e.store.assign_tag_async(k, "Zed", created).await;
    assert!(matches!(again, Err(TagError::Banned)), "{again:?}");
    // A temporary ban also holds until it ends, then the key may register.
    let k2 = pk(&sk(6));
    e.store.ban_until_async(k2, Some(e.now() + HOUR), 0).await.unwrap();
    assert!(matches!(e.store.assign_tag_async(k2, "Yan", e.now()).await, Err(TagError::Banned)));
    e.clock.advance(2 * HOUR);
    e.store.sweep_async().await.unwrap();
    assert!(e.store.assign_tag_async(k2, "Yan", e.now()).await.is_ok());
}

#[tokio::test]
async fn report_requires_authentication_and_is_rate_limited() {
    let config = Config { report_per_min: 6, report_burst: 3, ..cfg() };
    let mut e = env_with(&config);
    let (a, _) = e.user(1, "Ash").await;
    let mut tags = Vec::new();
    for i in 0..5 {
        tags.push(e.user(10 + i, &format!("Tgt{i}")).await.1);
    }
    // Unsigned: refused before anything else.
    let mut r = Request::builder()
        .method("POST")
        .uri("/v1/reports")
        .body(Body::from(json!({ "tag": tags[0], "reason": 1 }).to_string()))
        .unwrap();
    r.extensions_mut().insert(ConnectInfo(addr(1)));
    let r = e.app.clone().oneshot(r).await.unwrap();
    assert_eq!(r.status(), StatusCode::UNAUTHORIZED);
    assert_eq!(e.count(SQL_REPORTS).await, 0);
    // The key's bucket: the burst, then 429.
    for t in &tags[..3] {
        assert_eq!(e.report(&a, t, 1).await.status(), StatusCode::OK);
    }
    let r = e.report(&a, &tags[3], 1).await;
    assert_eq!(shape(r).await.0, StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(e.count(SQL_REPORTS).await, 3);
    // Refilled by time (6 per minute: one every 10 s).
    e.clock.advance(10_000);
    assert_eq!(e.report(&a, &tags[3], 1).await.status(), StatusCode::OK);
    // Malformed bodies are 400 and never reach the store.
    for body in [json!({ "tag": tags[4], "reason": 0 }), json!({ "tag": tags[4], "reason": 99 }), json!({ "tag": "nohash", "reason": 1 }), json!({ "tag": tags[4], "reason": 1, "text": "x" })] {
        e.clock.advance(10_000);
        let r = e.req(&a, "POST", "/v1/reports", Some(body)).await;
        assert_eq!(shape(r).await, (StatusCode::BAD_REQUEST, json!({ "error": "invalid" })));
    }
}

#[tokio::test]
async fn daily_cap_per_reporter() {
    let config = Config { report_daily_cap: 2, ..cfg() };
    let mut e = env_with(&config);
    let (a, _) = e.user(1, "Ash").await;
    let mut tags = Vec::new();
    for i in 0..3 {
        tags.push(e.user(10 + i, &format!("Tgt{i}")).await.1);
    }
    assert_eq!(e.report(&a, &tags[0], 1).await.status(), StatusCode::OK);
    assert_eq!(e.report(&a, &tags[1], 1).await.status(), StatusCode::OK);
    assert_eq!(e.report(&a, &tags[2], 1).await.status(), StatusCode::TOO_MANY_REQUESTS);
    // The cap does not depend on the target: an unknown tag is capped too.
    assert_eq!(e.report(&a, "Nobody#1234", 1).await.status(), StatusCode::TOO_MANY_REQUESTS);
    e.clock.advance(DAY + 1);
    assert_eq!(e.report(&a, &tags[2], 1).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn reports_from_new_keys_count_zero() {
    let mut e = env();
    let (_v, tv) = e.user(1, "Victim").await;
    // Twelve brand-new keys: stored, but they weigh nothing.
    for i in 0..12 {
        let (r, _) = e.user_at(100 + i, &format!("New{i}"), e.now()).await;
        assert_eq!(e.report(&r, &tv, 1).await.status(), StatusCode::OK);
    }
    assert_eq!(e.count(SQL_REPORTS).await, 12);
    let v = sk(1);
    assert!(!e.muted(&v) && !e.banned(&v));
    // Aged keys count: three mute (the default threshold), the keys above still do not add.
    e.pile_on(200, 2, &tv).await;
    assert!(!e.muted(&v));
    e.pile_on(300, 1, &tv).await;
    assert!(e.muted(&v) && !e.banned(&v));
    let shown = e.admin(&format!("show {tv}")).unwrap();
    assert!(shown.contains("3 distinct aged reporters"), "{shown}");
}

#[tokio::test]
async fn mass_report_by_fresh_keys_cannot_ban() {
    let config = Config {
        report_mute_threshold: 2,
        report_ban_threshold: 3,
        report_auto_ban_max_per_day: 2,
        ..cfg()
    };
    let mut e = env_with(&config);
    let mut victims = Vec::new();
    for i in 0..4 {
        victims.push(e.user(i, &format!("Vic{i}")).await);
    }
    // Fifty fresh keys report everyone: nothing happens.
    for i in 0..50 {
        let (r, _) = e.user_at(1000 + i, &format!("Fresh{i}"), e.now()).await;
        for (_, t) in &victims {
            assert_eq!(e.report(&r, t, 1).await.status(), StatusCode::OK);
        }
    }
    for (v, _) in &victims {
        assert!(!e.banned(v) && !e.muted(v));
    }
    // Aged keys can: but only two bans a day in total; the other victims are muted.
    for i in 0..3 {
        let (r, _) = e.user(2000 + i, &format!("Aged{i}")).await;
        for (_, t) in &victims {
            assert_eq!(e.report(&r, t, 1).await.status(), StatusCode::OK);
        }
    }
    let banned = victims.iter().filter(|(v, _)| e.banned(v)).count();
    let muted = victims.iter().filter(|(v, _)| e.muted(v) && !e.banned(v)).count();
    assert_eq!(banned, 2, "the ceiling");
    assert_eq!(muted, 2, "the rest are muted instead");
    // A day later the ceiling is fresh again.
    e.clock.advance(DAY + 1);
    let (_, t) = &victims[2];
    let t = t.clone();
    e.store.call_async({ let k = pk(&victims[2].0); move |db| db.conn().execute("DELETE FROM mutes WHERE key = ?1", [k.as_slice()]).unwrap() }).await.unwrap();
    e.sweep().await;
    for i in 0..3 {
        let (r, _) = e.user(3000 + i, &format!("Late{i}")).await;
        assert_eq!(e.report(&r, &t, 1).await.status(), StatusCode::OK);
    }
    assert!(e.banned(&victims[2].0), "banned once the day's ceiling has room");
}

#[tokio::test]
async fn duplicate_report_within_24h_ignored_generically() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    let (_b, tb) = e.user(2, "Brock").await;
    let first = shape(e.report(&a, &tb, 1).await).await;
    let again = shape(e.report(&a, &tb, 2).await).await;
    assert_eq!(first, again, "the answer does not say it was a repeat");
    assert_eq!(e.count(SQL_REPORTS).await, 1);
    e.clock.advance(23 * HOUR);
    let _ = e.report(&a, &tb, 1).await;
    assert_eq!(e.count(SQL_REPORTS).await, 1, "still inside 24 hours");
    e.clock.advance(2 * HOUR);
    assert_eq!(e.report(&a, &tb, 1).await.status(), StatusCode::OK);
    assert_eq!(e.count(SQL_REPORTS).await, 2, "a new day, a new report");
}

#[tokio::test]
async fn unknown_and_self_target_answer_identically() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (_b, tb) = e.user(2, "Brock").await;
    let (c, tc) = e.user(3, "Cilan").await;
    e.store.ban_async(pk(&c)).await.unwrap();
    let real = shape(e.report(&a, &tb, 1).await).await;
    let own = shape(e.report(&a, &ta, 1).await).await;
    let unknown = shape(e.report(&a, "Nobody#4242", 1).await).await;
    let banned = shape(e.report(&a, &tc, 1).await).await;
    assert_eq!(real.0, StatusCode::OK);
    assert_eq!(own, real);
    assert_eq!(unknown, real);
    assert_eq!(banned, real);
    assert_eq!(e.count(SQL_REPORTS).await, 1, "only the real one is stored");
}

#[tokio::test]
async fn banned_key_cannot_authenticate_and_is_hidden() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    let (v, _) = e.user(3, "View").await;
    for (x, tx, y, ty) in [(&a, &ta, &b, &tb)] {
        assert_eq!(e.req(x, "POST", "/v1/friends/request", Some(json!({ "tag": ty }))).await.status(), StatusCode::OK);
        assert_eq!(e.req(y, "POST", "/v1/friends/accept", Some(json!({ "tag": tx }))).await.status(), StatusCode::OK);
    }
    let id = {
        let r = e.req(&b, "POST", "/v1/listings", Some(listing(2, false))).await;
        assert_eq!(r.status(), StatusCode::CREATED);
        body_json(r).await["id"].as_str().unwrap().to_string()
    };
    assert_eq!(e.req(&v, "GET", "/v1/listings", None).await.status(), StatusCode::OK);
    // The admin bans from another process: the server learns at its next sweep.
    e.admin(&format!("ban {tb}")).unwrap();
    assert_eq!(e.req(&b, "GET", "/v1/friends", None).await.status(), StatusCode::UNAUTHORIZED);
    // Hidden: not in listings, no friend request reaches it, a friend sees it offline.
    let l = body_json(e.req(&v, "GET", "/v1/listings", None).await).await;
    assert!(l.as_array().unwrap().iter().all(|x| x["id"] != id.as_str()));
    let r = e.req(&v, "POST", "/v1/friends/request", Some(json!({ "tag": tb }))).await;
    assert_eq!(shape(r).await.0, StatusCode::NOT_FOUND);
    let f = body_json(e.req(&a, "GET", "/v1/friends", None).await).await;
    assert_eq!(f[0]["status"], "offline");
    // The key is refused at registration after a delete, too (see the store test).
    e.admin(&format!("unban {tb}")).unwrap();
    assert_eq!(e.req(&b, "GET", "/v1/friends", None).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn ban_closes_rooms_and_kicks_members() {
    let dir = std::env::temp_dir().join(format!("skypc-mod-rooms-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("store.sqlite");
    let _ = std::fs::remove_file(&path);
    let config = cfg();
    let e = env_at(&config, &path);
    e.user(1, "Host").await;
    e.user(2, "Guest").await;
    let (host, guest) = (pk(&sk(1)), pk(&sk(2)));
    let finder = e.state.finder();
    let ip = IpAddr::from([198, 51, 100, 1]);
    let (rid, _ht, ts) = finder.room_with_tickets(&host, &[guest], ip, e.now()).unwrap();
    let slot = finder.tickets().redeem(&ts[0].0, &key_hash(&guest), e.now()).unwrap();
    assert_eq!(finder.rooms().members(&rid).unwrap().len(), 1);
    // The ban is made by another process (the CLI); the next sweep applies it.
    let cli = Store::open_configured(&path, e.clock.clone() as Arc<dyn Clock>, &config).unwrap();
    let tag = e.store.account_async(guest).await.unwrap().unwrap().tag().to_string();
    skypc_server::admin::run(&args(&format!("ban {tag} --days 1 --reason cheating")), &cli, "ops", e.now()).unwrap();
    assert!(!e.banned(&sk(2)), "not yet: the CLI is another process");
    e.sweep().await;
    assert!(e.banned(&sk(2)));
    assert!(finder.rooms().members(&rid).unwrap().is_empty(), "the member is kicked");
    assert_eq!(finder.rooms().take_kicks(&rid), Some(vec![(slot.slot, slot.key_hash)]));
    assert!(finder.rooms().is_blocked(&rid, &slot.key_hash));
    // A banned host closes the room.
    let host_tag = e.store.account_async(host).await.unwrap().unwrap().tag().to_string();
    skypc_server::admin::run(&args(&format!("ban {host_tag}")), &cli, "ops", e.now()).unwrap();
    e.sweep().await;
    assert_eq!(finder.rooms().take_kicks(&rid), None, "room gone");
    drop(cli);
    drop(e);
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test]
async fn muted_key_is_hidden_from_public_listings_only() {
    let mut e = env();
    let (h, ht) = e.user(1, "Host").await;
    let (f, ft) = e.user(2, "Pal").await;
    let (v, _) = e.user(3, "Viewer").await;
    assert_eq!(e.req(&h, "POST", "/v1/friends/request", Some(json!({ "tag": ft }))).await.status(), StatusCode::OK);
    assert_eq!(e.req(&f, "POST", "/v1/friends/accept", Some(json!({ "tag": ht }))).await.status(), StatusCode::OK);
    let r = e.req(&h, "POST", "/v1/listings", Some(listing(2, false))).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    let ids = |l: Value| l.as_array().unwrap().len();
    assert_eq!(ids(body_json(e.req(&v, "GET", "/v1/listings", None).await).await), 1);
    e.pile_on(10, 3, &ht).await;
    assert!(e.muted(&h) && !e.banned(&h));
    assert_eq!(ids(body_json(e.req(&v, "GET", "/v1/listings", None).await).await), 0, "hidden from strangers");
    assert_eq!(ids(body_json(e.req(&f, "GET", "/v1/listings", None).await).await), 1, "friends still see it");
    assert_eq!(ids(body_json(e.req(&h, "GET", "/v1/listings", None).await).await), 1, "and so does the host");
    // The mute ends by itself.
    e.clock.advance(25 * HOUR);
    e.sweep().await;
    assert!(!e.muted(&h));
}

#[tokio::test]
async fn temp_auto_ban_expires() {
    let config = Config { report_mute_threshold: 1, report_ban_threshold: 2, ..cfg() };
    let mut e = env_with(&config);
    let (v, tv) = e.user(1, "Victim").await;
    e.pile_on(10, 2, &tv).await;
    assert!(e.banned(&v));
    assert_eq!(e.req(&v, "GET", "/v1/friends", None).await.status(), StatusCode::UNAUTHORIZED);
    e.clock.advance(23 * HOUR);
    e.sweep().await;
    assert!(e.banned(&v));
    e.clock.advance(2 * HOUR);
    e.sweep().await;
    assert!(!e.banned(&v), "the ban ended");
    assert_eq!(e.req(&v, "GET", "/v1/friends", None).await.status(), StatusCode::OK);
    // The same reports do not ban it again; it takes new ones.
    let (r, _) = e.user(50, "Late").await;
    assert_eq!(e.report(&r, &tv, 1).await.status(), StatusCode::OK);
    assert!(!e.banned(&v));
}

#[tokio::test]
async fn admin_cli_ban_unban_roundtrip() {
    let dir = std::env::temp_dir().join(format!("skypc-mod-test-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("store.sqlite");
    let _ = std::fs::remove_file(&path);
    let config = Config { admin_label: "ops".into(), ..cfg() };
    let mut e = env_at(&config, &path);
    let (a, ta) = e.user(1, "Ash").await;
    let (b, tb) = e.user(2, "Brock").await;
    assert_eq!(e.report(&a, &tb, 2).await.status(), StatusCode::OK);
    // The CLI opens the same file as another process would.
    let cli = Store::open_configured(&path, e.clock.clone() as Arc<dyn Clock>, &config).unwrap();
    let clock = e.clock.clone();
    let run = |line: &str| skypc_server::admin::run(&args(line), &cli, "ops", clock.now_ms());
    let out = run(&format!("ban {tb} --days 2 --reason harassment")).unwrap();
    assert!(out.starts_with(&format!("banned {}", hex(&key_id(&pk(&b))))), "{out}");
    assert!(!e.banned(&b), "the running server has not looked yet");
    e.sweep().await;
    assert!(e.banned(&b));
    assert_eq!(e.req(&b, "GET", "/v1/friends", None).await.status(), StatusCode::UNAUTHORIZED);
    let shown = run(&format!("show {}", hex(&key_id(&pk(&b))))).unwrap();
    assert!(shown.contains("ban until"), "{shown}");
    assert!(shown.contains("action ban") && shown.contains("by=ops"), "{shown}");
    let list = run("list-reports").unwrap();
    assert!(list.contains("reason=cheating") && list.contains(&hex(&key_id(&pk(&a)))), "{list}");
    assert!(run(&format!("list-reports --tag {ta}")).unwrap().contains("no reports"));
    assert!(run(&format!("list-reports --tag {tb}")).unwrap().contains("reported="));
    // Nothing printed or stored is an address.
    for text in [&out, &shown, &list] {
        assert!(!text.contains("198.51.100"), "{text}");
    }
    assert!(run("unban Nobody#1234").is_err());
    assert!(run("ban").is_err() && run("frobnicate").is_err() && run(&format!("ban {tb} --days 0")).is_err());
    assert!(run(&format!("ban {tb} --reason nonsense")).is_err());
    let out = run(&format!("unban {tb}")).unwrap();
    assert!(out.starts_with("unbanned"), "{out}");
    e.sweep().await;
    assert!(!e.banned(&b));
    assert_eq!(e.req(&b, "GET", "/v1/friends", None).await.status(), StatusCode::OK);
    // A ban by key id of a key that deleted its account still works (its reports name it).
    assert_eq!(e.req(&b, "DELETE", "/v1/me", None).await.status(), StatusCode::NO_CONTENT);
    assert!(run(&format!("ban {}", hex(&key_id(&pk(&b))))).unwrap().starts_with("banned"));
    assert!(run(&format!("ban {}", hex(&pk(&b)))).unwrap().starts_with("banned"));
    // Expiry: purge-expired removes the ended temporary ban and the old report.
    run(&format!("unban {}", hex(&pk(&b)))).unwrap();
    run(&format!("ban {} --days 1", hex(&pk(&b)))).unwrap();
    e.clock.advance(31 * DAY);
    let purged = skypc_server::admin::run(&args("purge-expired"), &cli, "ops", e.now()).unwrap();
    assert!(purged.starts_with("purged: 1 reports, 1 bans, 0 mutes"), "{purged}");
    let rows = e.count("SELECT COUNT(*) FROM admin_actions WHERE operator = 'ops'").await;
    assert!(rows >= 5, "audit rows with the label only: {rows}");
    drop(cli);
    drop(e);
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test]
async fn admin_actions_bounded() {
    let config = Config { admin_actions_max: 5, admin_actions_retention_days: 180, ..cfg() };
    let e = env_with(&config);
    let (_a, ta) = e.user(1, "Ash").await;
    for i in 0..20 {
        let line = if i % 2 == 0 { format!("ban {ta}") } else { format!("unban {ta}") };
        e.admin(&line).unwrap();
    }
    assert_eq!(e.count("SELECT COUNT(*) FROM admin_actions").await, 5, "oldest rows go first");
    let newest: String = e
        .store
        .call_async(|db| db.conn().query_row("SELECT action FROM admin_actions ORDER BY id DESC LIMIT 1", [], |r| r.get(0)).unwrap())
        .await
        .unwrap();
    assert_eq!(newest, "unban");
    // No operator identity but the label; no free text.
    let ops: i64 = e.count("SELECT COUNT(DISTINCT operator) FROM admin_actions").await;
    assert_eq!(ops, 1);
    e.clock.advance(179 * DAY);
    e.store.sweep_async().await.unwrap();
    assert_eq!(e.count("SELECT COUNT(*) FROM admin_actions").await, 5);
    e.clock.advance(2 * DAY);
    e.store.sweep_async().await.unwrap();
    assert_eq!(e.count("SELECT COUNT(*) FROM admin_actions").await, 0, "swept after 180 days");
}

#[tokio::test]
async fn v3_file_upgrades_idempotently() {
    let dir = std::env::temp_dir().join(format!("skypc-v3-test-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("store.sqlite");
    let _ = std::fs::remove_file(&path);
    let clock = Arc::new(TestClock::new(T0));
    let (banned, reported) = ([1u8; 32], [2u8; 32]);
    {
        let s = Store::open(&path, clock.clone() as Arc<dyn Clock>).unwrap();
        drop(s);
        // Make it look like a version 3 file with an old ban and an old report.
        let c = rusqlite::Connection::open(&path).unwrap();
        c.execute_batch(
            "ALTER TABLE reports DROP COLUMN reason; ALTER TABLE bans DROP COLUMN until_ms; \
             ALTER TABLE bans DROP COLUMN reason; DROP TABLE mutes; DROP TABLE admin_actions; PRAGMA user_version = 3;",
        )
        .unwrap();
        c.execute("INSERT INTO bans (key, created_ms) VALUES (?1, 5)", [banned.as_slice()]).unwrap();
        c.execute(
            "INSERT INTO reports (reported, reporter, title, created_ms) VALUES (?1, ?2, 'x', 5)",
            [reported.as_slice(), banned.as_slice()],
        )
        .unwrap();
    }
    for _ in 0..2 {
        let s = Store::open(&path, clock.clone() as Arc<dyn Clock>).unwrap();
        assert!(s.cache().banned(&banned), "an old ban is permanent");
        drop(s);
        let c = rusqlite::Connection::open(&path).unwrap();
        let v: i64 = c.pragma_query_value(None, "user_version", |r| r.get(0)).unwrap();
        assert_eq!(v, 4);
        let reason: i64 = c.query_row("SELECT reason FROM reports", [], |r| r.get(0)).unwrap();
        assert_eq!(reason, 0);
        c.query_row("SELECT COUNT(*) FROM mutes", [], |r| r.get::<_, i64>(0)).unwrap();
        c.query_row("SELECT COUNT(*) FROM admin_actions", [], |r| r.get::<_, i64>(0)).unwrap();
        c.query_row("SELECT until_ms FROM bans", [], |r| r.get::<_, Option<i64>>(0)).unwrap();
    }
    let _ = std::fs::remove_dir_all(&dir);
}
