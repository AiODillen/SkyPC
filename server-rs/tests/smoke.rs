//! Smoke test: the binary starts and reports its version.

use std::process::Command;
use std::sync::Arc;
use skypc_server::SystemClock;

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

#[test]
fn admin_subcommand_works_on_the_store_file() {
    let dir = std::env::temp_dir().join(format!("skypc-admin-bin-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let conf = dir.join("c.toml");
    std::fs::write(&conf, format!("store_path = \"{}\"\n", dir.join("s.db").display())).unwrap();
    // A missing store file is refused (the tool never creates one).
    let first = Command::new(env!("CARGO_BIN_EXE_skypc-server"))
        .arg("--config").arg(&conf).args(["admin", "purge-expired"]).output().unwrap();
    assert_eq!(first.status.code(), Some(1));
    assert!(String::from_utf8_lossy(&first.stderr).contains("no store file"));
    drop(skypc_server::Store::open(&dir.join("s.db"), Arc::new(SystemClock)).unwrap());
    let run = |args: &[&str]| {
        Command::new(env!("CARGO_BIN_EXE_skypc-server"))
            .arg("--config")
            .arg(&conf)
            .arg("admin")
            .args(args)
            .output()
            .expect("run skypc-server admin")
    };
    let out = run(&["purge-expired"]);
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
    assert!(String::from_utf8_lossy(&out.stdout).starts_with("purged: 0 reports"));
    let out = run(&["ban", "Nobody#1234"]);
    assert_eq!(out.status.code(), Some(2));
    assert!(String::from_utf8_lossy(&out.stderr).contains("no such tag"));
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn admin_backup_writes_a_consistent_private_copy() {
    use std::os::unix::fs::PermissionsExt as _;
    let dir = std::env::temp_dir().join(format!("skypc-backup-bin-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let conf = dir.join("c.toml");
    let db = dir.join("s.db");
    std::fs::write(&conf, format!("store_path = \"{}\"\n", db.display())).unwrap();
    drop(skypc_server::Store::open(&db, Arc::new(SystemClock)).unwrap());
    let run = |target: &std::path::Path| {
        Command::new(env!("CARGO_BIN_EXE_skypc-server"))
            .arg("--config").arg(&conf).args(["admin", "backup"]).arg(target)
            .output().unwrap()
    };
    let copy = dir.join("copy.db");
    let out = run(&copy);
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
    assert!(String::from_utf8_lossy(&out.stdout).starts_with("backup written:"));
    assert_eq!(std::fs::metadata(&copy).unwrap().permissions().mode() & 0o777, 0o600);
    // The copy opens as a store of the same schema version.
    drop(skypc_server::Store::open(&copy, Arc::new(SystemClock)).unwrap());
    // An existing target is refused and left alone.
    let before = std::fs::read(&copy).unwrap();
    let again = run(&copy);
    assert_eq!(again.status.code(), Some(2));
    assert!(String::from_utf8_lossy(&again.stderr).contains("must not exist"));
    assert_eq!(std::fs::read(&copy).unwrap(), before);
    // A missing parent directory is created owner-only.
    let nested = dir.join("backups/a/x.db");
    let out = run(&nested);
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
    assert_eq!(std::fs::metadata(dir.join("backups")).unwrap().permissions().mode() & 0o777, 0o700);
    assert!(nested.exists());
    let _ = std::fs::remove_dir_all(&dir);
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
            allow_shared_client_address: true,
            ..Config::default()
        }
    }

    /// Review C2: without the trusted client header the server starts only when the operator
    /// allowed a shared client address explicitly, whatever the bind address.
    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn start_refuses_without_the_header_unless_allowed() {
        let (_tx, rx) = tokio::sync::watch::channel(false);
        for bind in ["127.0.0.1:0", "0.0.0.0:0"] {
            let cfg = Config {
                http_bind: bind.into(),
                allow_shared_client_address: false,
                ..config()
            };
            let e = skypc_server::run::start(&cfg, Arc::new(SystemClock), rx.clone())
                .await
                .err()
                .expect("refused");
            assert!(
                e.contains("trusted_client_header is not set")
                    && e.contains("allow_shared_client_address"),
                "{e}"
            );
        }
        let proxied = Config {
            allow_shared_client_address: false,
            trusted_client_header: Some("X-Real-IP".into()),
            trusted_proxy_source: Some("127.0.0.1".into()),
            ..config()
        };
        let r = skypc_server::run::start(&proxied, Arc::new(SystemClock), rx.clone())
            .await
            .unwrap();
        drop(r);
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
        let resp = tokio::task::spawn_blocking(move || get_raw(http, "/healthz")).await.unwrap();
        assert!(resp.starts_with("HTTP/1.1 200") && resp.ends_with("ok\n"), "{resp}");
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
        // No relay member is connected: nothing to keep relaying for, the drain does not wait its
        // (default 20 s) time.
        let cfg = config();
        let r = skypc_server::run::start(&cfg, Arc::new(SystemClock), rx.clone()).await.unwrap();
        let mut tasks = r.tasks;
        tx.send(true).unwrap();
        let mut ended = Vec::new();
        while ended.len() < 3 {
            let (name, res) = tokio::time::timeout(Duration::from_secs(5), tasks.join_next()).await.unwrap().unwrap().unwrap();
            assert!(res.is_ok(), "{name}: {res:?}");
            ended.push(name);
        }
        ended.sort_unstable();
        // With nothing in flight and nobody on the relay everything stops at once.
        assert_eq!(ended, ["http", "relay", "sweep"]);
        assert_eq!(skypc_server::run::supervise(&mut tasks, rx).await, Ok(()));
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn supervisor_reports_a_panicking_relay_worker() {
        use skypc_server::relay::Relay;
        use skypc_server::relay::serve::{ServeOpts, Shed, serve};

        let (tx, rx) = tokio::sync::watch::channel(false);
        let r = skypc_server::run::start(&config(), Arc::new(SystemClock), rx.clone()).await.unwrap();
        let mut tasks = r.tasks;
        // A second relay worker with the test hook armed: its first datagram panics it.
        let sock = tokio::net::UdpSocket::bind("127.0.0.1:0").await.unwrap();
        let addr = sock.local_addr().unwrap();
        let mut relay = Relay::new(&config(), &r.state.finder(), 0);
        relay.inject_panic();
        let opts = ServeOpts { queue: 8, log_every: Duration::from_secs(60), conn_pkts_per_s: 200, conn_pkts_burst: 400 };
        let (clock, shed, srx) = (Arc::new(SystemClock), Arc::new(Shed::default()), rx.clone());
        tasks.spawn(async move { ("relay-test", serve(sock, relay, clock, opts, shed, srx).await.map_err(|e| e.to_string())) });
        let c = std::net::UdpSocket::bind("127.0.0.1:0").unwrap();
        c.send_to(&client::hello(), addr).unwrap();
        let got = tokio::time::timeout(Duration::from_secs(5), skypc_server::run::supervise(&mut tasks, rx)).await.unwrap();
        assert!(got.is_err(), "{got:?}");
        drop(tx);
        tasks.abort_all();
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn supervisor_reports_a_task_that_ends() {
        let (_tx, rx) = tokio::sync::watch::channel(false);
        let mut tasks = tokio::task::JoinSet::new();
        tasks.spawn(async { ("http", Ok(())) });
        let got = skypc_server::run::supervise(&mut tasks, rx).await;
        assert_eq!(got, Err("http stopped".to_string()));
    }

    /// Completed connections the kernel queues for `listener` before accept (nobody accepts).
    async fn queued(listener: &tokio::net::TcpListener, n: usize) -> usize {
        let addr = listener.local_addr().unwrap();
        let tries: Vec<_> = (0..n)
            .map(|_| tokio::spawn(async move { tokio::time::timeout(Duration::from_millis(400), tokio::net::TcpStream::connect(addr)).await }))
            .collect();
        let mut held = Vec::new();
        for t in tries {
            if let Ok(Ok(s)) = t.await.unwrap() {
                held.push(s);
            }
        }
        held.len()
    }

    /// The API listener gets the configured backlog (Linux queues backlog + 1 completed
    /// connections; a SYN beyond that waits for a retransmit), and the default is 4096.
    #[tokio::test]
    async fn http_listener_uses_the_configured_backlog() {
        let bind = "127.0.0.1:0".parse().unwrap();
        let small = skypc_server::run::http_listener(bind, 2).unwrap();
        let n = queued(&small, 40).await;
        assert!(n <= 6, "backlog 2 queued {n} connections");
        let large = skypc_server::run::http_listener(bind, 64).unwrap();
        assert_eq!(queued(&large, 40).await, 40, "backlog 64 queues all 40");
        assert_eq!(Config::default().http_listen_backlog, 4096);
    }

    /// Review I1/M5: one loud line when every client would share one address, and when the
    /// open-file limit is below what the connection cap needs.
    #[test]
    fn startup_warnings_for_a_shared_address_and_a_low_file_limit() {
        use skypc_server::run::startup_warnings;
        let local = Config { http_bind: "127.0.0.1:8080".into(), ..Config::default() };
        let w = startup_warnings(&local, Some(1 << 20));
        assert_eq!(w.len(), 1, "{w:?}");
        assert!(w[0].contains("all clients share one address"), "{w:?}");
        let private = Config { http_bind: "10.1.2.3:8080".into(), ..Config::default() };
        assert_eq!(startup_warnings(&private, Some(1 << 20)).len(), 1);
        // A public bind without the header (allow_shared_client_address) still gets a line.
        let public = Config {
            http_bind: "0.0.0.0:8080".into(),
            ..Config::default()
        };
        let w = startup_warnings(&public, Some(1 << 20));
        assert!(
            w.len() == 1 && w[0].contains("allow_shared_client_address"),
            "{w:?}"
        );
        let proxied_public = Config {
            trusted_client_header: Some("x-forwarded-for".into()),
            trusted_proxy_source: Some("127.0.0.1".into()),
            ..public.clone()
        };
        let proxied = Config {
            trusted_client_header: Some("x-forwarded-for".into()),
            trusted_proxy_source: Some("127.0.0.1".into()),
            ..local.clone()
        };
        assert!(startup_warnings(&proxied, Some(1 << 20)).is_empty());
        let low = startup_warnings(&proxied_public, Some(1024));
        assert_eq!(low.len(), 1, "{low:?}");
        assert!(
            low[0].contains("LimitNOFILE") && low[0].contains("1024"),
            "{low:?}"
        );
        assert!(
            startup_warnings(&proxied_public, Some(65_536)).is_empty(),
            "65536 covers 16384 connections"
        );
        assert!(
            startup_warnings(&proxied_public, None).is_empty(),
            "unknown limit: no guess"
        );
        use skypc_server::run::bind_is_local;
        for b in [
            "127.0.0.1:8080",
            "10.0.0.5:80",
            "192.168.1.2:1",
            "172.20.0.1:80",
            "[::1]:8080",
            "[fd00::1]:80",
        ] {
            assert!(bind_is_local(b), "{b}");
        }
        // Config::validate refuses anything but an address and port, so a name is never judged.
        for b in [
            "0.0.0.0:8080",
            "[::]:8080",
            "203.0.113.5:80",
            "100.100.1.1:80",
            "api.example.org:443",
            "172.32.0.1:80",
            "localhost:8080",
            "127.0.0.1",
        ] {
            assert!(!bind_is_local(b), "{b}");
        }
    }
}
