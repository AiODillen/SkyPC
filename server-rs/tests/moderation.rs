//! Reports, automatic actions, bans and the admin CLI.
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
        report_daily_cap_young: 1000,
        report_mutes_per_reporter_per_day: 1000,
        report_auto_mute_max_per_day: 1000,
        admin_actions_max: 5000,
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

/// Status, every header and the body (without `server_ms`): what a client can see.
async fn full(r: Response) -> (StatusCode, Vec<(String, String)>, Value) {
    let mut h: Vec<(String, String)> =
        r.headers().iter().map(|(k, v)| (k.to_string(), v.to_str().unwrap_or("").to_string())).collect();
    h.sort();
    let (s, v) = shape(r).await;
    (s, h, v)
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

    async fn report_listing(&mut self, key: &SigningKey, id: &str) -> Response {
        self.req(key, "POST", "/v1/reports", Some(json!({ "listing_id": id, "reason": 2 }))).await
    }

    async fn needs_review(&self) -> String {
        self.admin("list-reports --pending").unwrap().lines().next().unwrap().to_string()
    }

    async fn user_at(&self, seed: u16, name: &str, created: u64) -> (SigningKey, String) {
        let k = sk(seed);
        let tag = self.store.assign_tag_async(pk(&k), name, created).await.unwrap();
        (k, tag.to_string())
    }

    /// An account registered four days ago (report weight 2).
    async fn user_old(&self, seed: u16, name: &str) -> (SigningKey, String) {
        self.user_at(seed, name, self.now() - 4 * DAY).await
    }

    /// An account registered a day ago (report weight 1).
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

    /// `n` established accounts (weight 2, seeds from `first`) each report `tag`.
    async fn pile_on(&mut self, first: u16, n: u16, tag: &str) {
        for i in 0..n {
            let (r, _) = self.user_old(first + i, &format!("Rep{}", first + i)).await;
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
    assert_eq!(cols, ["id", "reported", "reporter", "title", "created_ms", "reason", "weight"]);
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
async fn duplicate_report_within_30_days_ignored_generically() {
    let mut e = env();
    let (a, _) = e.user(1, "Ash").await;
    let (_b, tb) = e.user(2, "Brock").await;
    let first = full(e.report(&a, &tb, 1).await).await;
    let again = full(e.report(&a, &tb, 2).await).await;
    assert_eq!(first, again, "the answer does not say it was a repeat");
    assert_eq!(e.count(SQL_REPORTS).await, 1);
    e.clock.advance(25 * HOUR);
    assert_eq!(e.report(&a, &tb, 1).await.status(), StatusCode::OK);
    assert_eq!(e.count(SQL_REPORTS).await, 1, "a reporter counts once per target per 30 days");
    e.clock.advance(28 * DAY);
    assert_eq!(e.report(&a, &tb, 1).await.status(), StatusCode::OK);
    assert_eq!(e.count(SQL_REPORTS).await, 1, "still inside 30 days");
    e.clock.advance(2 * DAY);
    assert_eq!(e.report(&a, &tb, 1).await.status(), StatusCode::OK);
    assert_eq!(e.count(SQL_REPORTS).await, 2, "after 30 days it is a new report");
}

#[tokio::test]
async fn unknown_and_self_target_answer_identically() {
    let mut e = env();
    let (a, ta) = e.user(1, "Ash").await;
    let (_b, tb) = e.user(2, "Brock").await;
    let (c, tc) = e.user(3, "Cilan").await;
    let (young, _) = e.user_at(4, "Young", e.now()).await;
    e.store.ban_async(pk(&c)).await.unwrap();
    // Status, headers and body: a real report, your own tag, an unknown tag, a banned key, a
    // repeat and a report by a key too young to count are indistinguishable.
    let real = full(e.report(&a, &tb, 1).await).await;
    assert_eq!(real.0, StatusCode::OK);
    for (who, tag) in [(&a, ta.as_str()), (&a, "Nobody#4242"), (&a, tc.as_str()), (&a, tb.as_str()), (&young, tb.as_str())] {
        assert_eq!(full(e.report(who, tag, 1).await).await, real, "{tag}");
    }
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

/// Review I2: the sweep (and with it a CLI ban) has its own lane to the store writer, polled
/// first: with the request queue full and slow, the ban still lands within one sweep tick.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn cli_ban_lands_while_the_request_queue_is_full() {
    let dir = std::env::temp_dir().join(format!("skypc-mod-prio-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("store.sqlite");
    let _ = std::fs::remove_file(&path);
    let config = cfg();
    let e = env_at(&config, &path);
    let (_, tag) = e.user(2, "Guest").await;
    let cli = Store::open_configured(&path, e.clock.clone() as Arc<dyn Clock>, &config).unwrap();
    skypc_server::admin::run(&args(&format!("ban {tag}")), &cli, "ops", e.now()).unwrap();
    // Hold the writer, then fill its request queue with slow jobs (5 ms each: about 5 s).
    let (release, wait) = std::sync::mpsc::channel::<()>();
    let st = e.store.clone();
    let held = tokio::spawn(async move {
        st.call_async(move |_| {
            let _ = wait.recv();
        })
        .await
    });
    tokio::time::sleep(Duration::from_millis(50)).await;
    let mut queued = Vec::new();
    loop {
        let st = e.store.clone();
        let mut f = Box::pin(async move {
            st.call_async(|_| std::thread::sleep(Duration::from_millis(5)))
                .await
        });
        match futures_poll_once(&mut f).await {
            Some(Err(skypc_server::store::StoreError::Busy)) => break,
            _ => queued.push(tokio::spawn(f)),
        }
    }
    assert!(
        queued.len() >= skypc_server::store::QUEUE_LEN - 1,
        "{} queued",
        queued.len()
    );
    release.send(()).unwrap();
    let t = std::time::Instant::now();
    let r = skypc_server::sweep::run_once_checked(&e.state).await;
    assert!(r.is_ok(), "{r:?}");
    assert!(e.banned(&sk(2)), "the CLI ban is applied by this sweep");
    assert!(
        t.elapsed() < Duration::from_secs(2),
        "not behind the full request queue: {:?}",
        t.elapsed()
    );
    let _ = held.await;
    for q in queued {
        let _ = q.await;
    }
    drop(cli);
    drop(e);
    let _ = std::fs::remove_dir_all(&dir);
}

/// Poll a future once: its result if it is ready at once.
async fn futures_poll_once<F: std::future::Future + Unpin>(f: &mut F) -> Option<F::Output> {
    use std::task::Poll;
    std::future::poll_fn(|cx| match std::pin::Pin::new(&mut *f).poll(cx) {
        Poll::Ready(v) => Poll::Ready(Some(v)),
        Poll::Pending => Poll::Ready(None),
    })
    .await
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
    // The muted player can be told: only the caller's own answer carries the end time.
    let r = e.req(&h, "POST", "/v1/listings", Some(listing(2, false))).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    let own = body_json(r).await;
    let until = own["muted_until_ms"].as_u64().unwrap();
    assert_eq!(until, e.store.cache().muted_until(&pk(&h)).unwrap());
    assert!(until > e.now() && until <= e.now() + 24 * HOUR);
    let r = e.req(&f, "POST", "/v1/listings", Some(listing(2, false))).await;
    assert!(body_json(r).await.get("muted_until_ms").is_none());
    // The mute ends by itself.
    e.clock.advance(25 * HOUR);
    e.sweep().await;
    assert!(!e.muted(&h));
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
    assert!(shown.contains("needs_review_count: 0"), "{shown}");
    let list = run("list-reports").unwrap();
    assert!(list.starts_with("needs_review_count: 0\n"), "{list}");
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
    assert!(run("dismiss Nobody#1234").is_err() && run("list-reports --pending extra").is_err());
    let rows = e.count("SELECT COUNT(*) FROM admin_actions WHERE operator = 'ops'").await;
    assert!(rows >= 5, "audit rows with the label only: {rows}");
    drop(cli);
    drop(e);
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test]
async fn admin_actions_bounded() {
    let config = Config { admin_actions_max: 120, report_auto_mute_max_per_day: 20, admin_actions_retention_days: 180, ..cfg() };
    let e = env_with(&config);
    let (_a, ta) = e.user(1, "Ash").await;
    for i in 0..300 {
        let line = if i % 2 == 0 { format!("ban {ta}") } else { format!("unban {ta}") };
        e.admin(&line).unwrap();
    }
    assert_eq!(e.count("SELECT COUNT(*) FROM admin_actions").await, 120, "oldest rows go first");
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
    assert_eq!(e.count("SELECT COUNT(*) FROM admin_actions").await, 120);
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
             ALTER TABLE bans DROP COLUMN reason; ALTER TABLE reports DROP COLUMN weight; DROP TABLE mutes; \
             DROP TABLE admin_actions; DROP TABLE mod_state; DROP TABLE report_daily; DROP TABLE mute_feeds; PRAGMA user_version = 3;",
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
        assert_eq!(v, 6);
        let reason: i64 = c.query_row("SELECT reason FROM reports", [], |r| r.get(0)).unwrap();
        assert_eq!(reason, 0);
        c.query_row("SELECT COUNT(*) FROM mod_state", [], |r| r.get::<_, i64>(0)).unwrap();
        c.query_row("SELECT COUNT(*) FROM report_daily", [], |r| r.get::<_, i64>(0)).unwrap();
        assert_eq!(c.query_row("SELECT weight FROM reports", [], |r| r.get::<_, i64>(0)).unwrap(), 1);
        c.query_row("SELECT COUNT(*) FROM mutes", [], |r| r.get::<_, i64>(0)).unwrap();
        c.query_row("SELECT COUNT(*) FROM admin_actions", [], |r| r.get::<_, i64>(0)).unwrap();
        c.query_row("SELECT until_ms FROM bans", [], |r| r.get::<_, Option<i64>>(0)).unwrap();
    }
    let _ = std::fs::remove_dir_all(&dir);
}
#[tokio::test]
async fn daily_cap_is_spent_by_every_well_formed_report() {
    let config = Config { report_daily_cap: 3, report_daily_cap_young: 3, ..cfg() };
    let mut e = env_with(&config);
    let (a, ta) = e.user(1, "Ash").await;
    let (_b, tb) = e.user(2, "Brock").await;
    // Unknown, own and real targets each cost one unit, and answer the same.
    let unknown = full(e.report(&a, "Nobody#1234", 1).await).await;
    let own = full(e.report(&a, &ta, 1).await).await;
    let real = full(e.report(&a, &tb, 1).await).await;
    assert_eq!(unknown.0, StatusCode::OK);
    assert_eq!((&own, &real), (&unknown, &unknown));
    // Now the cap answers 429 whatever the target is: it reveals nothing.
    let capped_real = full(e.report(&a, &tb, 1).await).await;
    let capped_unknown = full(e.report(&a, "Nobody#4321", 1).await).await;
    assert_eq!(capped_real.0, StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(capped_real, capped_unknown);
    e.clock.advance(DAY + 1);
    assert_eq!(e.report(&a, "Nobody#4321", 1).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn fresh_key_reports_are_not_stored_but_cost_the_cap() {
    let config = Config { report_daily_cap: 2, report_daily_cap_young: 2, ..cfg() };
    let mut e = env_with(&config);
    let (_v, tv) = e.user(1, "Victim").await;
    let (f, _) = e.user_at(2, "Fresh", e.now()).await;
    assert_eq!(e.report(&f, &tv, 1).await.status(), StatusCode::OK);
    assert_eq!(e.report(&f, &tv, 1).await.status(), StatusCode::OK);
    assert_eq!(e.report(&f, &tv, 1).await.status(), StatusCode::TOO_MANY_REQUESTS);
    assert_eq!(e.count(SQL_REPORTS).await, 0, "nothing is stored for a key younger than the new-key wait");
    // Once the key is old enough its reports are stored.
    e.clock.advance(31 * 60_000 + DAY);
    assert_eq!(e.report(&f, &tv, 1).await.status(), StatusCode::OK);
    assert_eq!(e.count(SQL_REPORTS).await, 1);
}

#[tokio::test]
async fn weak_keys_cannot_mute_established_keys_can() {
    let mut e = env();
    let (v, tv) = e.user(1, "Victim").await;
    // Eight keys older than 30 minutes but younger than 3 days: stored, flagged, never a mute.
    for i in 0..8 {
        let (r, _) = e.user(10 + i, &format!("Weak{i}")).await;
        assert_eq!(e.report(&r, &tv, 1).await.status(), StatusCode::OK);
    }
    assert!(!e.muted(&v), "weight-1 reporters never trigger the automatic mute");
    let weights: Vec<i64> = e
        .store
        .call_async(|db| {
            let mut st = db.conn().prepare("SELECT weight FROM reports").unwrap();
            st.query_map([], |r| r.get(0)).unwrap().map(Result::unwrap).collect()
        })
        .await
        .unwrap();
    assert_eq!(weights, [1; 8]);
    assert_eq!(e.needs_review().await, "needs_review_count: 1", "but a moderator is told");
    let pending = e.admin("list-reports --pending").unwrap();
    assert_eq!(pending.matches("reported=").count(), 8, "{pending}");
    // Three established keys (weight 2 each, threshold 6) do.
    e.pile_on(30, 2, &tv).await;
    assert!(!e.muted(&v));
    e.pile_on(40, 1, &tv).await;
    assert!(e.muted(&v), "8 weak units are not counted, 3 established keys are");
    assert!(!e.banned(&v), "reports never ban");
}

#[tokio::test]
async fn reports_never_ban_they_mute_and_flag_review() {
    let mut e = env();
    let (v, tv) = e.user(1, "Victim").await;
    for i in 0..8 {
        let (r, _) = e.user_old(100 + i, &format!("Old{i}")).await;
        assert_eq!(e.report(&r, &tv, 1).await.status(), StatusCode::OK);
    }
    assert!(!e.banned(&v), "no automatic ban, however many reports");
    assert!(e.muted(&v));
    assert_eq!(e.req(&v, "GET", "/v1/friends", None).await.status(), StatusCode::OK, "still authenticates");
    assert_eq!(e.needs_review().await, "needs_review_count: 1");
    let pending = e.admin("list-reports --pending").unwrap();
    assert!(pending.contains(&format!("reported={}", hex(&key_id(&pk(&v))))), "{pending}");
    let shown = e.admin(&format!("show {tv}")).unwrap();
    assert!(shown.contains("needs review: since") && shown.contains("needs_review_count: 1"), "{shown}");
    e.admin(&format!("dismiss {tv}")).unwrap();
    assert_eq!(e.needs_review().await, "needs_review_count: 0");
}

#[tokio::test]
async fn same_reporters_cannot_retrigger_after_window_or_unban() {
    let mut e = env();
    let (v, tv) = e.user(1, "Victim").await;
    e.pile_on(10, 3, &tv).await;
    assert!(e.muted(&v));
    // The mute ends; the same three reports do not mute again, and a single new one is not enough.
    e.clock.advance(25 * HOUR);
    e.sweep().await;
    assert!(!e.muted(&v));
    e.pile_on(20, 1, &tv).await;
    assert!(!e.muted(&v), "reports before the last action no longer count");
    // The same reporters may not report the same key again for 30 days.
    for i in 0..3 {
        let k = sk(10 + i);
        assert_eq!(e.report(&k, &tv, 1).await.status(), StatusCode::OK);
    }
    assert_eq!(e.count(SQL_REPORTS).await, 4, "repeats are not stored");
    assert!(!e.muted(&v));
    // After the window (72 h) old reports are out even without a moderator.
    e.clock.advance(73 * HOUR);
    e.pile_on(30, 2, &tv).await;
    assert!(!e.muted(&v), "two new ones alone are below the threshold");
    e.pile_on(40, 1, &tv).await;
    assert!(e.muted(&v), "three new ones inside the window do mute");
    // An unban is a moderator action: everything before it stops counting.
    e.admin(&format!("unban {tv}")).unwrap();
    e.clock.advance(1000);
    assert!(!e.muted(&v));
    e.pile_on(50, 1, &tv).await;
    assert!(!e.muted(&v), "the old reports do not count after the unban");
}

#[tokio::test]
async fn unban_and_manual_ban_reset_earlier_reports() {
    let mut e = env();
    let (v, tv) = e.user(1, "Victim").await;
    e.pile_on(10, 2, &tv).await;
    e.clock.advance(1000);
    e.admin(&format!("unban {tv}")).unwrap();
    e.clock.advance(1000);
    e.pile_on(20, 1, &tv).await;
    assert!(!e.muted(&v), "the two earlier reports do not count after an unban");
    // A manual ban is a moderator action too (even when its ban row is removed behind its back).
    e.pile_on(30, 1, &tv).await;
    e.clock.advance(1000);
    e.admin(&format!("ban {tv} --days 1")).unwrap();
    e.store.call_async(|db| db.conn().execute("DELETE FROM bans", []).unwrap()).await.unwrap();
    e.store.refresh_moderation_async().await.unwrap();
    e.clock.advance(1000);
    e.pile_on(40, 1, &tv).await;
    assert!(!e.muted(&v), "reports before the manual ban do not count");
}

#[tokio::test]
async fn banned_reporters_stop_counting() {
    let mut e = env();
    let (v, tv) = e.user(1, "Victim").await;
    e.pile_on(10, 2, &tv).await;
    e.store.ban_async(pk(&sk(10))).await.unwrap();
    e.pile_on(20, 1, &tv).await;
    assert!(!e.muted(&v), "one banned of three reporters: 4 units, not 6");
    e.pile_on(30, 1, &tv).await;
    assert!(e.muted(&v));
}

#[tokio::test]
async fn one_reporter_feeds_at_most_three_mutes_a_day() {
    let config = Config { report_mute_threshold: 2, report_mutes_per_reporter_per_day: 3, ..cfg() };
    let mut e = env_with(&config);
    let mut victims = Vec::new();
    for i in 0..5 {
        victims.push(e.user(i, &format!("Vic{i}")).await);
    }
    let (r, _) = e.user_old(100, "Busy").await;
    for (_, t) in &victims {
        assert_eq!(e.report(&r, t, 1).await.status(), StatusCode::OK);
    }
    let muted = victims.iter().filter(|(v, _)| e.muted(v)).count();
    assert_eq!(muted, 3, "four keys cannot mute twenty players: one key feeds three a day");
    assert_eq!(e.needs_review().await, "needs_review_count: 5", "the other two are still flagged");
    // Another established key can finish the job.
    let (r2, _) = e.user_old(101, "Second").await;
    assert_eq!(e.report(&r2, &victims[4].1, 1).await.status(), StatusCode::OK);
    assert!(e.muted(&victims[4].0));
    // A day later the first key counts again.
    e.clock.advance(DAY + 1);
    e.sweep().await;
    let (x, tx_) = e.user(500, "Fresh").await;
    let _ = x;
    let (r3, _) = e.user_old(102, "Third").await;
    assert_eq!(e.report(&r3, &tx_, 1).await.status(), StatusCode::OK);
}

#[tokio::test]
async fn young_keys_have_a_smaller_daily_cap() {
    let config = Config { report_daily_cap: 8, report_daily_cap_young: 5, ..cfg() };
    let mut e = env_with(&config);
    let (young, _) = e.user(1, "Young").await;
    let (old, _) = e.user_old(2, "Old").await;
    for i in 0..5 {
        assert_eq!(e.report(&young, &format!("Nobody#{}", 1000 + i), 1).await.status(), StatusCode::OK);
        assert_eq!(e.report(&old, &format!("Nobody#{}", 1000 + i), 1).await.status(), StatusCode::OK);
    }
    assert_eq!(e.report(&young, "Nobody#2000", 1).await.status(), StatusCode::TOO_MANY_REQUESTS);
    for i in 5..8 {
        assert_eq!(e.report(&old, &format!("Nobody#{}", 1000 + i), 1).await.status(), StatusCode::OK);
    }
    assert_eq!(e.report(&old, "Nobody#2000", 1).await.status(), StatusCode::TOO_MANY_REQUESTS);
    assert!(Config::default().report_daily_cap_young < Config::default().report_daily_cap);
}

#[tokio::test]
async fn dismissed_reports_cannot_remute_and_unmute_keeps_them_counting() {
    let mut e = env();
    let (v, tv) = e.user(1, "Innocent").await;
    e.pile_on(10, 3, &tv).await;
    assert!(e.muted(&v));
    assert_eq!(e.needs_review().await, "needs_review_count: 1");
    e.clock.advance(1000);
    e.admin(&format!("dismiss {tv}")).unwrap();
    assert!(!e.muted(&v), "an innocent muted key is unmuted by dismiss");
    assert_eq!(e.count("SELECT COUNT(*) FROM mutes").await, 0);
    assert_eq!(e.needs_review().await, "needs_review_count: 0");
    assert_eq!(e.count("SELECT COUNT(*) FROM admin_actions WHERE action = 'dismiss'").await, 1);
    e.clock.advance(1000);
    e.pile_on(20, 2, &tv).await;
    assert!(!e.muted(&v), "the dismissed reports do not count: 2 new ones are 4 units");
    e.pile_on(30, 1, &tv).await;
    assert!(e.muted(&v), "three new established reporters mute again");
    // unmute lifts the mute only.
    e.clock.advance(1000);
    e.admin(&format!("unmute {tv}")).unwrap();
    assert!(!e.muted(&v));
    assert_eq!(e.needs_review().await, "needs_review_count: 1", "the review mark stays");
    assert_eq!(e.count("SELECT COUNT(*) FROM admin_actions WHERE action = 'unmute'").await, 1);
    // Nothing but a key's own state changed: unknown targets are errors.
    assert!(e.admin("dismiss Nobody#1234").is_err() && e.admin("unmute Nobody#1234").is_err());
}

#[tokio::test]
async fn permanent_ban_not_shortened_and_reports_read_the_database() {
    let dir = std::env::temp_dir().join(format!("skypc-mod-perm-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("store.sqlite");
    let _ = std::fs::remove_file(&path);
    let config = cfg();
    let mut e = env_at(&config, &path);
    let (v, tv) = e.user(1, "Victim").await;
    let cli = Store::open_configured(&path, e.clock.clone() as Arc<dyn Clock>, &config).unwrap();
    let clock = e.clock.clone();
    let run = |line: &str| skypc_server::admin::run(&args(line), &cli, "ops", clock.now_ms());
    assert!(run(&format!("ban {tv}")).unwrap().contains("permanent"));
    // A later, shorter ban does not shorten it.
    let out = run(&format!("ban {tv} --days 1")).unwrap();
    assert!(out.contains("permanent"), "{out}");
    let until: Option<i64> = cli
        .call(|db| db.conn().query_row("SELECT until_ms FROM bans", [], |r| r.get(0)).unwrap())
        .unwrap();
    assert_eq!(until, None);
    // The running server's cache has not seen the ban yet: reports must still not touch the key.
    assert!(!e.banned(&v));
    e.pile_on(10, 5, &tv).await;
    assert!(!e.muted(&v), "a mute never overrides a ban");
    assert_eq!(e.count(SQL_REPORTS).await, 0, "reports about a banned key are not stored");
    // A temporary ban upgraded to permanent, and an ended one replaced by a fresh one.
    let (_w, tw) = e.user(2, "Second").await;
    run(&format!("ban {tw} --days 2")).unwrap();
    let out = run(&format!("ban {tw} --days 1")).unwrap();
    assert!(out.contains("until"), "{out}");
    let later = e.now() + 2 * DAY;
    assert!(out.contains(&format!("until {}", later / 1000)), "the longer end wins: {out}");
    e.clock.advance(3 * DAY);
    let out = run(&format!("ban {tw} --days 1")).unwrap();
    assert!(out.contains(&format!("until {}", (e.now() + DAY) / 1000)), "an ended ban is replaced: {out}");
    drop(cli);
    drop(e);
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test]
async fn auto_mute_ceiling_never_blocks_storing_a_report() {
    let config = Config { report_mute_threshold: 2, report_auto_mute_max_per_day: 2, ..cfg() };
    let mut e = env_with(&config);
    let mut victims = Vec::new();
    for i in 0..4 {
        victims.push(e.user(i, &format!("Vic{i}")).await);
    }
    // Fifty fresh keys report everyone: not stored, no effect.
    for i in 0..50 {
        let (r, _) = e.user_at(1000 + i, &format!("Fresh{i}"), e.now()).await;
        for (_, t) in &victims {
            assert_eq!(e.report(&r, t, 1).await.status(), StatusCode::OK);
        }
    }
    assert_eq!(e.count(SQL_REPORTS).await, 0);
    assert!(victims.iter().all(|(v, _)| !e.muted(v)));
    // Two aged keys report all four victims: the ceiling allows two mutes, all eight reports are stored.
    for i in 0..2 {
        let (r, _) = e.user_old(2000 + i, &format!("Aged{i}")).await;
        for (_, t) in &victims {
            assert_eq!(e.report(&r, t, 1).await.status(), StatusCode::OK);
        }
    }
    assert_eq!(e.count(SQL_REPORTS).await, 8, "the ceiling does not stop reports being stored");
    assert_eq!(victims.iter().filter(|(v, _)| e.muted(v)).count(), 2);
    assert!(victims.iter().all(|(v, _)| !e.banned(v)), "nobody is banned");
    assert_eq!(e.needs_review().await, "needs_review_count: 4", "muted or over the ceiling, all are flagged");
    // A day later the ceiling has room again: one more report on an unmuted victim mutes it.
    e.clock.advance(DAY + 1);
    e.sweep().await;
    let (r, _) = e.user_old(3000, "Late").await;
    // (Victims 2 and 3 were only flagged; the mutes of 0 and 1 have ended with their reports.)
    let unmuted = &victims[2];
    assert!(!e.muted(&unmuted.0));
    assert_eq!(e.report(&r, &unmuted.1, 1).await.status(), StatusCode::OK);
    assert!(e.muted(&unmuted.0));
}

#[tokio::test]
async fn table_full_keeps_aged_reporters_able_to_report() {
    let config = Config { reports_max_rows: 3, ..cfg() };
    let mut e = env_with(&config);
    let mut tags = Vec::new();
    for i in 0..5 {
        tags.push(e.user(i, &format!("Vic{i}")).await.1);
    }
    // Five reporters each file one report; the table holds three: the oldest go first.
    for i in 0..5u16 {
        let (r, _) = e.user(100 + i, &format!("Rep{i}")).await;
        assert_eq!(e.report(&r, &tags[usize::from(i)], 1).await.status(), StatusCode::OK);
        e.clock.advance(1000);
    }
    assert_eq!(e.count(SQL_REPORTS).await, 3);
    let reporters: Vec<Vec<u8>> = e
        .store
        .call_async(|db| {
            let mut st = db.conn().prepare("SELECT reporter FROM reports ORDER BY id").unwrap();
            st.query_map([], |r| r.get(0)).unwrap().map(Result::unwrap).collect()
        })
        .await
        .unwrap();
    let want: Vec<Vec<u8>> = (102..105).map(|i| pk(&sk(i)).to_vec()).collect();
    assert_eq!(reporters, want, "the newest three are kept");
}

#[tokio::test]
async fn report_by_listing_id_including_anonymous_hosts() {
    let mut e = env();
    let (h, th) = e.user(1, "Host").await;
    let (a, _) = e.user(2, "Ash").await;
    let mut body = listing(2, false);
    body["show_tag"] = json!(false);
    let r = e.req(&h, "POST", "/v1/listings", Some(body)).await;
    assert_eq!(r.status(), StatusCode::CREATED);
    let id = body_json(r).await["id"].as_str().unwrap().to_string();
    // The anonymous listing has no tag in the list, but can be reported by its id.
    let listed = body_json(e.req(&a, "GET", "/v1/listings", None).await).await;
    assert!(listed[0]["tag"].is_null());
    let real = full(e.report_listing(&a, &id).await).await;
    assert_eq!(real, (StatusCode::OK, real.1.clone(), json!({ "ok": true })));
    let (title, reported): (String, Vec<u8>) = e
        .store
        .call_async(|db| db.conn().query_row("SELECT title, reported FROM reports", [], |r| Ok((r.get(0)?, r.get(1)?))).unwrap())
        .await
        .unwrap();
    assert_eq!((title.as_str(), reported), ("1", pk(&h).to_vec()), "the preset id is stored, not text");
    // Unknown listing, own listing and a repeat all look the same.
    let unknown = full(e.report_listing(&a, &"00".repeat(16)).await).await;
    let own = full(e.report_listing(&h, &id).await).await;
    let again = full(e.report_listing(&a, &id).await).await;
    assert_eq!((&unknown, &own, &again), (&real, &real, &real));
    assert_eq!(e.count(SQL_REPORTS).await, 1);
    // An expired listing is unknown.
    e.clock.advance(61_000);
    assert_eq!(full(e.report_listing(&a, &id).await).await, real);
    // Exactly one of tag and listing_id; the id must be 32 hex digits.
    for body in [
        json!({ "tag": th, "listing_id": id, "reason": 1 }),
        json!({ "reason": 1 }),
        json!({ "listing_id": "zz", "reason": 1 }),
        json!({ "listing_id": id.to_uppercase(), "reason": 1, "session_with": "00" }),
    ] {
        let r = e.req(&a, "POST", "/v1/reports", Some(body)).await;
        assert_eq!(shape(r).await, (StatusCode::BAD_REQUEST, json!({ "error": "invalid" })));
    }
}

#[tokio::test]
async fn delete_me_clears_mutes_state_and_names_in_the_audit() {
    let mut e = env();
    let (v, tv) = e.user(1, "Victim").await;
    e.pile_on(10, 3, &tv).await;
    assert!(e.muted(&v));
    e.admin(&format!("ban {tv} --days 5")).unwrap();
    e.admin(&format!("unban {tv}")).unwrap();
    e.clock.advance(1000);
    let (kv, kid) = (pk(&v), key_id(&pk(&v)));
    // The victim also files a report (a row in report_daily) and is muted again.
    let (_o, to) = e.user(2, "Other").await;
    assert_eq!(e.report(&v, &to, 1).await.status(), StatusCode::OK);
    e.pile_on(20, 3, &tv).await;
    assert!(e.muted(&v));
    let store = e.store.clone();
    let n = |sql: &'static str, k: [u8; 32]| {
        let store = store.clone();
        async move { store.call_async(move |db| db.conn().query_row(sql, [k.as_slice()], |r| r.get::<_, i64>(0)).unwrap()).await.unwrap() }
    };
    assert_eq!(n("SELECT COUNT(*) FROM mutes WHERE key = ?1", kv).await, 1);
    assert_eq!(n("SELECT COUNT(*) FROM admin_actions WHERE target = ?1", kv).await, 4);
    assert_eq!(e.req(&v, "DELETE", "/v1/me", None).await.status(), StatusCode::NO_CONTENT);
    assert!(!e.muted(&v));
    assert_eq!(n("SELECT COUNT(*) FROM mutes WHERE key = ?1", kv).await, 0);
    assert_eq!(n("SELECT COUNT(*) FROM mod_state WHERE key = ?1", kv).await, 0);
    assert_eq!(n("SELECT COUNT(*) FROM report_daily WHERE reporter = ?1", kv).await, 0);
    assert_eq!(n("SELECT COUNT(*) FROM mute_feeds WHERE target = ?1 OR reporter = ?1", kv).await, 0);
    assert_eq!(n("SELECT COUNT(*) FROM admin_actions WHERE target = ?1", kv).await, 0, "no full key left in the audit");
    let by_id = e
        .store
        .call_async(move |db| {
            db.conn()
                .query_row("SELECT COUNT(*) FROM admin_actions WHERE target = ?1 AND length(target) = 8", [kid.as_slice()], |r| r.get::<_, i64>(0))
                .unwrap()
        })
        .await
        .unwrap();
    assert_eq!(by_id, 4, "action and time stay, the key shrinks to its 8-byte id");
    assert_eq!(n("SELECT COUNT(*) FROM reports WHERE reported = ?1", kv).await, 6, "reports about it stay");
    assert_eq!(n("SELECT COUNT(*) FROM reports WHERE reporter = ?1", kv).await, 0, "reports it made go");
    // A ban survives deletion by design.
    let w = pk(&sk(77));
    e.store.assign_tag_async(w, "Wanted", e.now()).await.unwrap();
    e.store.ban_async(w).await.unwrap();
    assert!(e.store.delete_key_async(w, e.now()).await.unwrap());
    assert_eq!(n("SELECT COUNT(*) FROM bans WHERE key = ?1", w).await, 1);
}

#[tokio::test]
async fn sweep_stops_when_a_newer_build_changed_the_schema() {
    let dir = std::env::temp_dir().join(format!("skypc-mod-schema-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("store.sqlite");
    let _ = std::fs::remove_file(&path);
    let e = env_at(&cfg(), &path);
    assert!(skypc_server::sweep::run_once_checked(&e.state).await.is_ok());
    let c = rusqlite::Connection::open(&path).unwrap();
    c.pragma_update(None, "user_version", 99).unwrap();
    drop(c);
    let r = skypc_server::sweep::run_once_checked(&e.state).await;
    assert!(matches!(r, Err(skypc_server::store::StoreError::Schema(99))), "{r:?}");
    drop(e);
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn config_ties_the_audit_bound_to_the_ceiling() {
    let c = Config { admin_actions_max: 50, report_auto_mute_max_per_day: 20, ..Config::default() };
    assert!(c.validate().is_err());
    assert!(Config { report_window_hours: 721, ..Config::default() }.validate().is_err());
    assert!(Config::default().validate().is_ok());
    // The old automatic-ban settings are gone.
    assert!(Config::from_toml("report_ban_threshold = 8\n").is_err());
}

#[tokio::test]
async fn v4_development_file_is_cleaned_on_upgrade() {
    let dir = std::env::temp_dir().join(format!("skypc-v4-test-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("store.sqlite");
    let _ = std::fs::remove_file(&path);
    let clock = Arc::new(TestClock::new(T0));
    let (old, young, target) = (pk(&sk(1)), pk(&sk(2)), pk(&sk(3)));
    let (auto_banned, manual_banned) = ([7u8; 32], [8u8; 32]);
    {
        let s = Store::open(&path, clock.clone() as Arc<dyn Clock>).unwrap();
        s.assign_tag(old, "Old", T0 - 10 * DAY).unwrap();
        s.assign_tag(young, "Young", T0 - DAY).unwrap();
        s.assign_tag(target, "Target", T0 - 10 * DAY).unwrap();
        drop(s);
        let c = rusqlite::Connection::open(&path).unwrap();
        c.execute_batch(
            "DROP TABLE mod_state; DROP TABLE report_daily; DROP TABLE mute_feeds; \
             ALTER TABLE reports DROP COLUMN weight; PRAGMA user_version = 4;",
        )
        .unwrap();
        let t = i64::try_from(T0).unwrap();
        for reporter in [old, young] {
            c.execute(
                "INSERT INTO reports (reported, reporter, title, created_ms, reason) VALUES (?1, ?2, '', ?3, 1)",
                rusqlite::params![target.as_slice(), reporter.as_slice(), t],
            )
            .unwrap();
        }
        c.execute("INSERT INTO mutes (key, until_ms) VALUES (?1, ?2)", rusqlite::params![target.as_slice(), t + 1000]).unwrap();
        for k in [auto_banned, manual_banned] {
            c.execute("INSERT INTO bans (key, created_ms, until_ms, reason) VALUES (?1, ?2, ?3, 1)", rusqlite::params![k.as_slice(), t, t + DAY as i64]).unwrap();
        }
        c.execute("INSERT INTO admin_actions (action, target, at_ms, operator) VALUES ('auto_ban', ?1, ?2, 'auto')", rusqlite::params![auto_banned.as_slice(), t]).unwrap();
    }
    let s = Store::open(&path, clock.clone() as Arc<dyn Clock>).unwrap();
    let (weights, mutes, bans): (Vec<i64>, i64, Vec<Vec<u8>>) = s
        .call(|db| {
            let mut st = db.conn().prepare("SELECT weight FROM reports ORDER BY id").unwrap();
            let w = st.query_map([], |r| r.get(0)).unwrap().map(Result::unwrap).collect();
            let m = db.conn().query_row("SELECT COUNT(*) FROM mutes", [], |r| r.get(0)).unwrap();
            let mut st = db.conn().prepare("SELECT key FROM bans").unwrap();
            let b = st.query_map([], |r| r.get(0)).unwrap().map(Result::unwrap).collect();
            (w, m, b)
        })
        .unwrap();
    assert_eq!(weights, [2, 1], "weight recomputed from the reporter's key age");
    assert_eq!(mutes, 0, "old automatic mutes are gone");
    assert_eq!(bans, vec![manual_banned.to_vec()], "the automatic ban is gone, the other stays");
    assert!(!s.cache().banned(&auto_banned) && s.cache().banned(&manual_banned));
    drop(s);
    let _ = std::fs::remove_dir_all(&dir);
}
