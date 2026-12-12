//! Smoke test: the binary starts and reports its version.

use std::process::Command;

#[test]
fn binary_prints_version() {
    let out = Command::new(env!("CARGO_BIN_EXE_skypc-server"))
        .arg("--version")
        .output()
        .expect("run skypc-server");
    assert!(out.status.success());
    assert_eq!(
        String::from_utf8_lossy(&out.stdout).trim(),
        "skypc-server 0.1.0"
    );
}

mod serving {
    #![allow(clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing)]

    use std::io::{Read, Write};
    use std::net::TcpStream;
    use std::sync::Arc;
    use std::time::{Duration, Instant};

    use axum::Router;
    use axum::body::Body;
    use axum::http::{Request, StatusCode};
    use axum::routing::get;
    use skypc_server::http::{HttpOpts, with_timeouts};
    use skypc_server::relay::wire::{self, client, ty};
    use skypc_server::{Config, SystemClock};
    use tower::ServiceExt;

    fn config() -> Config {
        Config {
            http_bind: "127.0.0.1:0".into(),
            relay_bind: "127.0.0.1:0".into(),
            relay_enabled: true,
            store_path: ":memory:".into(),
            http_header_timeout_s: 1,
            audience: "online.skypc.test".into(),
            ..Config::default()
        }
    }

    fn get_raw(addr: std::net::SocketAddr, path: &str) -> String {
        let mut s = TcpStream::connect(addr).unwrap();
        s.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
        write!(s, "GET {path} HTTP/1.1\r\nHost: test\r\nConnection: close\r\n\r\n").unwrap();
        let mut out = String::new();
        s.read_to_string(&mut out).unwrap();
        out
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn start_boots_api_and_relay_on_ephemeral_ports() {
        let (_tx, rx) = tokio::sync::watch::channel(false);
        let r = skypc_server::run::start(&config(), Arc::new(SystemClock), rx).await.unwrap();
        let http = r.http_addr;
        // The real router, with the peer address wired in (it fails closed without it).
        let resp = tokio::task::spawn_blocking(move || get_raw(http, "/v1/register/challenge")).await.unwrap();
        assert!(resp.starts_with("HTTP/1.1 200"), "{resp}");
        assert!(resp.contains("difficulty"), "{resp}");
        let resp = tokio::task::spawn_blocking(move || get_raw(http, "/v1/nothing")).await.unwrap();
        assert!(resp.starts_with("HTTP/1.1 404"), "{resp}");
        // The relay answers a HELLO.
        let relay = r.relay_addr.unwrap();
        let s = tokio::net::UdpSocket::bind("127.0.0.1:0").await.unwrap();
        s.send_to(&client::hello(), relay).await.unwrap();
        let mut buf = [0u8; 128];
        let (n, _) = tokio::time::timeout(Duration::from_secs(5), s.recv_from(&mut buf)).await.unwrap().unwrap();
        assert_eq!((n, buf[1]), (wire::COOKIE_LEN, ty::COOKIE));
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn slow_headers_are_cut_off() {
        let (_tx, rx) = tokio::sync::watch::channel(false);
        let r = skypc_server::run::start(&config(), Arc::new(SystemClock), rx).await.unwrap();
        let http = r.http_addr;
        let (closed, took) = tokio::task::spawn_blocking(move || {
            let mut s = TcpStream::connect(http).unwrap();
            s.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
            let t = Instant::now();
            s.write_all(b"GET /v1/register/challenge HTTP/1.1\r\nHost: te").unwrap();
            let mut buf = Vec::new();
            // The server closes the connection (possibly after a 408) when the header time is up.
            let closed = s.read_to_end(&mut buf).is_ok();
            (closed, t.elapsed())
        })
        .await
        .unwrap();
        assert!(closed, "the server closed the connection");
        assert!(took < Duration::from_secs(5), "after about the 1 s header timeout, took {took:?}");
    }

    #[tokio::test(start_paused = true)]
    async fn request_timeout_exempts_events() {
        let slow = || async {
            tokio::time::sleep(Duration::from_secs(20)).await;
            "done"
        };
        let app = Router::new().route("/slow", get(slow)).route("/v1/events", get(slow));
        let opts = HttpOpts::from_config(&Config::default());
        assert_eq!((opts.request_timeout.as_secs(), opts.events_timeout.as_secs()), (15, 35));
        let app = with_timeouts(app, opts);
        let r = app.clone().oneshot(Request::get("/slow").body(Body::empty()).unwrap()).await.unwrap();
        assert_eq!(r.status(), StatusCode::REQUEST_TIMEOUT);
        let r = app.oneshot(Request::get("/v1/events").body(Body::empty()).unwrap()).await.unwrap();
        assert_eq!(r.status(), StatusCode::OK, "a long-poll gets its own, longer limit");
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn shutdown_stops_accepting() {
        let (tx, rx) = tokio::sync::watch::channel(false);
        let r = skypc_server::run::start(&config(), Arc::new(SystemClock), rx).await.unwrap();
        tx.send(true).unwrap();
        let mut tasks = r.tasks;
        tasks.remove(0).abort(); // the sweep runs until the process ends
        for t in tasks {
            tokio::time::timeout(Duration::from_secs(5), t).await.unwrap().unwrap();
        }
    }
}
