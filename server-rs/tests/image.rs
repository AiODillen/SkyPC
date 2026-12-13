//! Image test (ignored by default): talks to a running `skypc-server` container.
//! Run `deploy/image-test.sh` on the host (it builds the image, starts it with a read-only root,
//! runs this test through `./dev server image-test`, then stops it with SIGTERM and checks the
//! exit code and time). The container must use `deploy/config.container.toml` and publish its API on
//! `127.0.0.1:18080`.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing, clippy::panic)]

mod testclient;

use std::net::SocketAddr;
use std::sync::Arc;
use std::time::{Duration, Instant};

use skypc_server::SystemClock;
use testclient::{Player, http};

const ADDR: &str = "127.0.0.1:18080";
const AUDIENCE: &str = "online.example.org";

#[tokio::test]
#[ignore = "needs the container started by deploy/image-test.sh"]
async fn container_answers_health_and_a_signed_request() {
    let api: SocketAddr = ADDR.parse().unwrap();
    let h = http(api, "GET", "/healthz", &[], b"").await;
    assert_eq!((h.status, h.body.as_slice()), (200, b"ok\n".as_slice()));
    // A fresh start refuses signed requests for one clock skew (`401 clock` with `Retry-After`).
    let mut p = Player::new(7, api, AUDIENCE, Arc::new(SystemClock));
    let t = Instant::now();
    let tag = loop {
        let r = p.register("ImageTest").await;
        if r.status == 200 {
            break r.json()["tag"].as_str().unwrap().to_string();
        }
        assert!(r.status == 401 && t.elapsed() < Duration::from_secs(120), "register: {} {:?}", r.status, r.json());
        tokio::time::sleep(Duration::from_secs(5)).await;
    };
    assert!(tag.starts_with("ImageTest#"), "{tag}");
    let friends = p.signed("GET", "/v1/friends", None).await;
    assert_eq!(friends.status, 200, "{:?}", friends.json());
}
