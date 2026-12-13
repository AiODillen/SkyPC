//! Arbitrary method, path, headers and body through the real router (signed-request check, then
//! the handlers), in process on a current-thread runtime with an in-memory store: never panic,
//! never a 5xx other than 503. Byte 0 picks the shape:
//!
//! - bit 0: sign the request with a registered key over exactly what is sent (so the verify
//!   passes and the handler parses the arbitrary body), else the four signature headers come
//!   from the input (garbage or near misses);
//! - bits 1-3: the route (all signed routes, register and challenge, or a fuzzed path);
//! - bit 4: add a fuzzed extra header;
//! - bits 5-6: the timestamp (now, skewed, from the input).
#![no_main]

use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::sync::{Arc, OnceLock};

use axum::Router;
use axum::body::Body;
use axum::extract::ConnectInfo;
use axum::http::Request;
use ed25519_dalek::{Signer, SigningKey};
use libfuzzer_sys::fuzz_target;
use skypc_server::auth::{self, canonical, key_id};
use skypc_server::server::{AppState, router};
use skypc_server::store::Store;
use skypc_server::{Clock, Config, TestClock};
use tower::ServiceExt;

const T0: u64 = 1_800_000_000_000;
const AUD: &str = "online.skypc.test";

struct World {
    rt: tokio::runtime::Runtime,
    app: Router,
    clock: Arc<TestClock>,
    key: SigningKey,
}

fn world() -> &'static World {
    static W: OnceLock<World> = OnceLock::new();
    W.get_or_init(|| {
        // Loose buckets, so that signed inputs reach the handlers instead of a 429.
        let config = Config {
            audience: AUD.into(),
            auth_addr_per_s: 1_000_000,
            auth_addr_burst: 1_000_000,
            auth_global_per_s: 1_000_000,
            auth_global_burst: 1_000_000,
            auth_key_per_s: 500,
            auth_key_burst: 1000,
            // Most fuzz inputs fail verification from one address: without this the source gate
            // answers 429 to everything after the first few and the handlers are never reached.
            auth_fail_per_src_per_s: 60_000,
            auth_fail_per_48_per_s: 60_000,
            auth_fail_per_32_per_s: 60_000,
            auth_fail_shared_per_s: 60_000,
            friend_req_key_per_min: 60_000,
            friend_req_key_burst: 1000,
            friend_req_addr_per_min: 60_000,
            friend_req_addr_burst: 1000,
            friend_write_per_min: 60_000,
            friend_write_burst: 1000,
            friend_read_per_min: 60_000,
            friend_read_burst: 1000,
            presence_key_per_min: 60_000,
            presence_key_burst: 1000,
            finder_create_per_min: 60_000,
            finder_create_burst: 1000,
            finder_write_per_min: 60_000,
            finder_write_burst: 1000,
            finder_read_per_min: 60_000,
            finder_read_burst: 1000,
            finder_addr_per_min: 600_000,
            finder_addr_burst: 10_000,
            report_per_min: 60_000,
            report_burst: 1000,
            ..Config::default()
        };
        let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
        let clock = Arc::new(TestClock::new(T0 - 61_000));
        let store = Store::open_configured(std::path::Path::new(":memory:"), clock.clone() as Arc<dyn Clock>, &config).unwrap();
        let state = AppState::new(&config, clock.clone() as Arc<dyn Clock>, store.clone()).unwrap();
        clock.advance(61_000);
        let key = SigningKey::from_bytes(&[7; 32]);
        rt.block_on(store.assign_tag_async(key.verifying_key().to_bytes(), "Ash", T0 - 86_400_000)).unwrap();
        World { rt, app: router(state), clock, key }
    })
}

const ROUTES: [(&str, &str); 8] = [
    ("POST", "/v1/friends/request"),
    ("POST", "/v1/presence"),
    // (Not /v1/events: a long-poll would hold every input for a second.)
    ("GET", "/v1/friends/requests"),
    ("POST", "/v1/listings"),
    ("POST", "/v1/reports"),
    ("POST", "/v1/register"),
    ("GET", "/v1/register/challenge"),
    ("POST", "/v1/rooms"),
];

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

/// Split `data` at the first 0xFF (or the end).
fn take<'a>(data: &mut &'a [u8]) -> &'a [u8] {
    let i = data.iter().position(|b| *b == 0xFF).unwrap_or(data.len());
    let (a, b) = data.split_at(i);
    *data = b.get(1..).unwrap_or(&[]);
    a
}

fuzz_target!(|input: &[u8]| {
    let [sel, rest @ ..] = input else { return };
    let w = world();
    let mut data = rest;
    let sel = *sel;
    let r = usize::from((sel >> 1) & 7);
    let fuzzed_path = String::from_utf8_lossy(take(&mut data)).to_string();
    let (method, path) = if r < ROUTES.len() - 1 { ROUTES[r] } else { ("POST", fuzzed_path.as_str()) };
    let path = if path.starts_with('/') { path.to_string() } else { format!("/{path}") };
    let extra = take(&mut data);
    let raw_sig = take(&mut data);
    let body = data.to_vec();
    let now = w.clock.now_ms();
    let ts = match (sel >> 5) & 3 {
        0 => now,
        1 => now + 61_000,
        2 => now.saturating_sub(200_000),
        _ => u64::from_be_bytes(raw_sig.get(..8).and_then(|s| s.try_into().ok()).unwrap_or([0; 8])),
    };
    let mut nonce = [0u8; 16];
    for (n, b) in nonce.iter_mut().zip(input.iter().rev()) {
        *n = *b;
    }
    let mut b = Request::builder().method(method).uri(path.as_str());
    if b.uri_ref().is_none() {
        return;
    }
    if sel & 1 != 0 {
        let kid = key_id(&w.key.verifying_key().to_bytes());
        let sig = w.key.sign(&canonical(AUD, method, &path, &body, ts, &nonce, &kid)).to_bytes();
        b = b
            .header(auth::HDR_KEY_ID, hex(&kid))
            .header(auth::HDR_TS, ts.to_string())
            .header(auth::HDR_NONCE, hex(&nonce))
            .header(auth::HDR_SIG, hex(&sig));
    } else {
        let s = String::from_utf8_lossy(raw_sig);
        let mut parts = s.split('\n');
        for h in [auth::HDR_KEY_ID, auth::HDR_TS, auth::HDR_NONCE, auth::HDR_SIG] {
            if let Some(v) = parts.next() {
                b = b.header(h, v);
            }
        }
    }
    if sel & 16 != 0 {
        let s = String::from_utf8_lossy(extra);
        if let Some((k, v)) = s.split_once(':') {
            b = b.header(k.trim(), v.trim());
        }
    }
    b = b.header("x-skypc-build", "120-1a2b3c");
    let Ok(mut req) = b.body(Body::from(body)) else { return };
    req.extensions_mut().insert(ConnectInfo(SocketAddr::new(IpAddr::V4(Ipv4Addr::new(198, 51, 100, sel)), 4000)));
    let app = w.app.clone();
    let status = w.rt.block_on(async move { app.oneshot(req).await.map(|r| r.status().as_u16()) });
    let Ok(status) = status else { return };
    assert!(status < 500 || status == 503, "status {status} for {method} {path}");
    // Keep the nonce window and buckets moving.
    w.clock.advance(7);
});
