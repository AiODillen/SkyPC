//! Shared harness of the abuse and load suites (`tests/abuse.rs`, `tests/load.rs`):
//!
//! - [`Api`]: the real HTTP router in process (no sockets), driven through `oneshot` with a
//!   [`TestClock`], any client address and signed requests made here;
//! - [`Harness`]: the whole server ([`run::start`]) on loopback ports with a [`TestClock`]
//!   (`Harness::start(Config)`), for tests that need real TCP or UDP;
//! - [`Table`]: the summary rows every scenario prints (`--nocapture` shows them).
//!
//! Test code: unwraps and panics are fine here.
#![allow(dead_code, clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing, clippy::panic)]

use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr};
use std::sync::Arc;

use axum::Router;
use axum::body::{Body, to_bytes};
use axum::extract::ConnectInfo;
use axum::http::Request;
use ed25519_dalek::{Signer, SigningKey};
use serde_json::Value;
use skypc_server::auth::{self, canonical, key_id};
use skypc_server::finder;
use skypc_server::run::{self, Running};
use skypc_server::server::{AppState, router};
use skypc_server::store::Store;
use skypc_server::{Clock, Config, TestClock};
use tokio::sync::watch;
use tower::ServiceExt;

pub const T0: u64 = 1_800_000_000_000;
pub const AUD: &str = "online.skypc.test";
pub const DAY: u64 = 86_400_000;
pub const BUILD: &str = "120-1a2b3c";
pub const ROM: &str = "eu-c838a5adf1ed32d2da8454976e5b1a1aa189c139";

pub fn sk(seed: u32) -> SigningKey {
    let mut s = [0u8; 32];
    s[..4].copy_from_slice(&seed.to_be_bytes());
    s[31] = 0xab;
    SigningKey::from_bytes(&s)
}

pub fn pk(k: &SigningKey) -> [u8; 32] {
    k.verifying_key().to_bytes()
}

pub fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

/// 198.51.`a`.`b`:40000 (TEST-NET-2).
pub fn v4(a: u8, b: u8) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(198, 51, a, b)), 40000)
}

/// 2001:db8:`p48`:`p64`::`host` port 40000: one /48 per `p48`, one /64 per (`p48`, `p64`).
pub fn v6(p48: u16, p64: u16, host: u16) -> SocketAddr {
    SocketAddr::new(IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb8, p48, p64, 0, 0, 0, host)), 40000)
}

/// One answer of the router.
#[derive(Debug, Clone)]
pub struct Ans {
    pub status: u16,
    pub json: Value,
    pub server_time: Option<String>,
}

/// The HTTP router in process.
pub struct Api {
    pub app: Router,
    pub state: AppState,
    pub clock: Arc<TestClock>,
    pub store: Store,
    pub nonce: u64,
    pub build: Option<String>,
}

impl Api {
    /// Router over an in-memory store; the clock starts one skew (+1 s) before [`T0`] so that
    /// requests at T0 are past the start warm-up.
    pub fn new(config: &Config) -> Self {
        let start = T0 - config.clock_skew_s * 1000 - 1000;
        let clock = Arc::new(TestClock::new(start));
        let store = Store::open_configured(std::path::Path::new(":memory:"), clock.clone() as Arc<dyn Clock>, config).unwrap();
        let state = AppState::new(config, clock.clone() as Arc<dyn Clock>, store.clone()).unwrap();
        clock.advance(T0 - start);
        Self { app: router(state.clone()), state, clock, store, nonce: 0, build: Some(BUILD.into()) }
    }

    pub fn now(&self) -> u64 {
        self.clock.now_ms()
    }

    /// A registered key of age `age_ms` (store directly: no proof of work).
    pub async fn user(&self, seed: u32, name: &str, age_ms: u64) -> (SigningKey, String) {
        let k = sk(seed);
        let tag = self.store.assign_tag_async(pk(&k), name, self.now() - age_ms).await.unwrap();
        (k, tag.to_string())
    }

    pub fn next_nonce(&mut self) -> [u8; 16] {
        self.nonce += 1;
        let mut n = [0u8; 16];
        n[..8].copy_from_slice(&self.nonce.to_be_bytes());
        n
    }

    /// A request signed by `key` at `ts` with `nonce`, from `from`.
    #[allow(clippy::too_many_arguments)]
    pub fn signed_at(&self, key: &SigningKey, method: &str, pq: &str, body: &[u8], from: SocketAddr, ts: u64, nonce: &[u8; 16]) -> Request<Body> {
        let kid = key_id(&pk(key));
        let sig = key.sign(&canonical(AUD, method, pq, body, ts, nonce, &kid)).to_bytes();
        let mut b = Request::builder()
            .method(method)
            .uri(pq)
            .header("content-type", "application/json")
            .header(auth::HDR_KEY_ID, hex(&kid))
            .header(auth::HDR_TS, ts.to_string())
            .header(auth::HDR_NONCE, hex(nonce))
            .header(auth::HDR_SIG, hex(&sig));
        if let Some(build) = &self.build {
            b = b.header(finder::HDR_BUILD, build.as_str());
        }
        let mut r = b.body(Body::from(body.to_vec())).unwrap();
        r.extensions_mut().insert(ConnectInfo(from));
        r
    }

    pub fn signed(&mut self, key: &SigningKey, method: &str, pq: &str, body: &[u8], from: SocketAddr) -> Request<Body> {
        let n = self.next_nonce();
        self.signed_at(key, method, pq, body, from, self.now(), &n)
    }

    pub async fn send(&self, r: Request<Body>) -> Ans {
        let resp = self.app.clone().oneshot(r).await.unwrap();
        let status = resp.status().as_u16();
        let server_time = resp.headers().get("x-server-time").and_then(|v| v.to_str().ok()).map(str::to_string);
        let b = to_bytes(resp.into_body(), 1 << 20).await.unwrap();
        Ans { status, json: serde_json::from_slice(&b).unwrap_or(Value::Null), server_time }
    }

    pub async fn req(&mut self, key: &SigningKey, method: &str, pq: &str, body: Option<Value>, from: SocketAddr) -> Ans {
        let b = body.map(|v| v.to_string()).unwrap_or_default();
        let r = self.signed(key, method, pq, b.as_bytes(), from);
        self.send(r).await
    }

    /// An unsigned request.
    pub async fn raw(&self, method: &str, pq: &str, body: Vec<u8>, from: SocketAddr) -> Ans {
        let mut r = Request::builder().method(method).uri(pq).body(Body::from(body)).unwrap();
        r.extensions_mut().insert(ConnectInfo(from));
        self.send(r).await
    }
}

/// The whole server on loopback ports (API and relay) with a [`TestClock`].
pub struct Harness {
    pub r: Running,
    pub tx: watch::Sender<bool>,
    pub clock: Arc<TestClock>,
    pub api: SocketAddr,
    pub relay: Option<SocketAddr>,
}

impl Harness {
    /// Start; the clock is then moved past the signed-request warm-up.
    pub async fn start(config: Config) -> Self {
        // Tests reach the server directly: a shared client address is what they mean.
        let config = Config {
            allow_shared_client_address: config.allow_shared_client_address
                || config.trusted_client_header.is_none(),
            ..config
        };
        let clock = Arc::new(TestClock::new(T0));
        let (tx, rx) = watch::channel(false);
        let r = run::start(&config, clock.clone() as Arc<dyn Clock>, rx).await.unwrap();
        clock.advance(config.clock_skew_s * 1000 + 1000);
        let (api, relay) = (r.http_addr, r.relay_addr);
        Self { r, tx, clock, api, relay }
    }

    /// True while no server task has ended (crashed or stopped).
    pub fn alive(&mut self) -> bool {
        self.r.tasks.try_join_next().is_none()
    }
}

/// Summary rows: `| scenario | attack | bound asserted | measured |`.
pub fn row(scenario: &str, attack: &str, bound: &str, measured: &str) {
    println!("ROW | {scenario} | {attack} | {bound} | {measured} |");
}

/// `a / b` as a ratio string.
#[allow(clippy::cast_precision_loss)]
pub fn ratio(a: u64, b: u64) -> f64 {
    if b == 0 { 0.0 } else { a as f64 / b as f64 }
}

/// Scale for wall-clock deadlines on a shared, loaded box: 1 + the 1-minute load average per
/// CPU of this process, clamped to 1..=4. Deadlines stay finite (the assertions keep meaning
/// something), they only stretch while game servers or builds run beside the tests.
pub fn slack() -> f64 {
    let load = std::fs::read_to_string("/proc/loadavg")
        .ok()
        .and_then(|s| s.split_whitespace().next().and_then(|v| v.parse::<f64>().ok()))
        .unwrap_or(0.0);
    let cpus = std::thread::available_parallelism().map_or(1, std::num::NonZero::get) as f64;
    (1.0 + load / cpus).clamp(1.0, 4.0)
}

/// `ms` milliseconds times [`slack`].
pub fn scaled_ms(ms: u64) -> std::time::Duration {
    std::time::Duration::from_secs_f64(ms as f64 / 1000.0 * slack())
}
