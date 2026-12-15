//! Load and soak runs (Task 11), ignored by default: `./dev server load [filter]` runs them in
//! release mode, one at a time.
//!
//! The server runs in this process on **one thread** (a current-thread Tokio runtime: the relay's
//! reader and worker, the API and the sweep share it), pinned with `taskset` to the first CPU of
//! the process's allowed set (`Cpus_allowed_list`); the load generator runs on the others. The
//! server-thread CPU figure is that thread's `schedstat`: the store's writer thread (a separate
//! OS thread, SQLite) is not in it, but in the whole-process figure. Measured: relay throughput, per-packet latency percentiles
//! (send to open at the receiver), server-thread CPU time per packet (`/proc/.../schedstat`),
//! process RSS growth, shed and drop counters (the relay's own counter line, every second).
//!
//! - `ed25519_verifies_per_second_one_core`: `verify_strict` on one pinned core.
//! - `relay_load_{100,250,500,1000}_rooms`: N rooms x 4 members on loopback UDP, every member sends
//!   20 DATA/s with a 200-byte body (host to all guests, guests to the host), 30 s measured.
//! - `relay_soak_500_rooms_5_min`: the 500-room run for 5 minutes (RSS once a minute).
//! - `presence_5000_sessions`: 5000 keys send signed heartbeats every 15 s and hold a long-poll.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing, clippy::panic, dead_code)]

mod harness;
mod testclient;

use std::net::SocketAddr;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use ed25519_dalek::{Signer, SigningKey, Verifier};
use skypc_server::finder::Finder;
use skypc_server::relay::serve::Shed;
use skypc_server::relay::wire::client::{self, Relayed};
use skypc_server::relay::wire::{self, ty};
use skypc_server::run;
use skypc_server::server::AppState;
use skypc_server::{Clock, Config};
use testclient::{JumpClock, RelayClient};
use tokio::net::UdpSocket;
use tokio::sync::{oneshot, watch};

const MEASURE: Duration = Duration::from_secs(30);
const WARMUP: Duration = Duration::from_secs(5);

/// The CPUs this process may run on (`Cpus_allowed_list` of `/proc/self/status`, e.g. "0-5" or
/// "2,4-7"), expanded.
fn allowed_cpus() -> Vec<u32> {
    let status = std::fs::read_to_string("/proc/self/status").unwrap();
    let list = status.lines().find_map(|l| l.strip_prefix("Cpus_allowed_list:")).unwrap().trim().to_string();
    let mut cpus = Vec::new();
    for part in list.split(',') {
        match part.split_once('-') {
            Some((a, b)) => cpus.extend(a.parse::<u32>().unwrap()..=b.parse::<u32>().unwrap()),
            None => cpus.push(part.parse().unwrap()),
        }
    }
    cpus
}

/// (server CPU, load-generator CPUs) for `taskset -c`: the first allowed CPU for the server,
/// the rest for the generator. Read at run time, not hard-coded, so a container or cgroup with
/// another CPU set works. Needs at least two CPUs.
/// Read once, before any pinning narrows the set.
fn cpu_split() -> (String, String) {
    static SPLIT: std::sync::OnceLock<(String, String)> = std::sync::OnceLock::new();
    SPLIT
        .get_or_init(|| {
            let cpus = allowed_cpus();
            assert!(cpus.len() >= 2, "load runs need at least 2 CPUs, have {cpus:?}");
            let rest: Vec<String> = cpus[1..].iter().map(u32::to_string).collect();
            (cpus[0].to_string(), rest.join(","))
        })
        .clone()
}

fn taskset(args: &[&str]) {
    let ok = std::process::Command::new("taskset").args(args).output().map(|o| o.status.success()).unwrap_or(false);
    assert!(ok, "taskset {args:?} failed");
}

fn my_tid() -> String {
    let link = std::fs::read_link("/proc/thread-self").unwrap();
    link.file_name().unwrap().to_string_lossy().to_string()
}

/// Nanoseconds a thread has run (`/proc/self/task/<tid>/schedstat`, first field).
fn cpu_ns(tid: &str) -> u64 {
    let s = std::fs::read_to_string(format!("/proc/self/task/{tid}/schedstat")).unwrap();
    s.split_whitespace().next().unwrap().parse().unwrap()
}

/// All threads of the process (user + system), nanoseconds.
fn process_cpu_ns() -> u64 {
    let s = std::fs::read_to_string("/proc/self/stat").unwrap();
    let f: Vec<&str> = s.rsplit(')').next().unwrap().split_whitespace().collect();
    let ticks: u64 = f[11].parse::<u64>().unwrap() + f[12].parse::<u64>().unwrap();
    ticks * 10_000_000
}

fn rss_kib() -> u64 {
    let s = std::fs::read_to_string("/proc/self/status").unwrap();
    s.lines().find(|l| l.starts_with("VmRSS:")).unwrap().split_whitespace().nth(1).unwrap().parse().unwrap()
}

/// The latest value of `name=` in the relay's counter lines.
fn counter(log: &str, name: &str) -> u64 {
    let key = format!(" {name}=");
    log.lines()
        .filter(|l| l.contains("skypc::relay"))
        .filter_map(|l| l.split(&key).nth(1).and_then(|r| r.split_whitespace().next()).and_then(|v| v.parse().ok()))
        .next_back()
        .unwrap_or(0)
}

fn pct(v: &mut [u32], p: f64) -> u32 {
    if v.is_empty() {
        return 0;
    }
    v.sort_unstable();
    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, clippy::cast_precision_loss)]
    let i = ((v.len() as f64 - 1.0) * p).round() as usize;
    v[i]
}

/// The server, on its own pinned thread.
struct Server {
    api: SocketAddr,
    relay: SocketAddr,
    finder: Finder,
    state: AppState,
    shed: Arc<Shed>,
    tid: String,
    clock: Arc<JumpClock>,
    log: Arc<Mutex<String>>,
    stop: Option<oneshot::Sender<()>>,
    thread: Option<std::thread::JoinHandle<()>>,
}

struct Ready {
    api: SocketAddr,
    relay: SocketAddr,
    finder: Finder,
    state: AppState,
    shed: Arc<Shed>,
    tid: String,
}

impl Server {
    fn start(config: Config) -> Self {
        let pid = std::process::id().to_string();
        taskset(&["-a", "-p", "-c", &cpu_split().1, &pid]);
        let clock = Arc::new(JumpClock::new(harness::T0));
        let (logger, log) = skypc_server::logging::LineLogger::capture();
        let (ready_tx, ready_rx) = std::sync::mpsc::channel::<Ready>();
        let (stop_tx, stop_rx) = oneshot::channel::<()>();
        let c2 = clock.clone();
        let skew_ms = config.clock_skew_s * 1000;
        let thread = std::thread::spawn(move || {
            let tid = my_tid();
            taskset(&["-p", "-c", &cpu_split().0, &tid]);
            let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
            tracing::subscriber::with_default(logger, || {
                rt.block_on(async move {
                    let (tx, rx) = watch::channel(false);
                    let mut r = run::start(&config, c2.clone() as Arc<dyn Clock>, rx.clone()).await.unwrap();
                    ready_tx
                        .send(Ready {
                            api: r.http_addr,
                            relay: r.relay_addr.unwrap(),
                            finder: r.state.finder(),
                            state: r.state.clone(),
                            shed: r.relay_shed.clone(),
                            tid,
                        })
                        .unwrap();
                    let _ = stop_rx.await;
                    tx.send(true).unwrap();
                    let _ = run::supervise(&mut r.tasks, rx).await;
                    let _ = tokio::time::timeout(Duration::from_secs(15), run::finish(&mut r, 1)).await;
                });
            });
        });
        let r = ready_rx.recv_timeout(Duration::from_secs(30)).unwrap();
        // Past the signed-request warm-up.
        clock.advance(skew_ms + 1000);
        Self {
            api: r.api,
            relay: r.relay,
            finder: r.finder,
            state: r.state,
            shed: r.shed,
            tid: r.tid,
            clock,
            log,
            stop: Some(stop_tx),
            thread: Some(thread),
        }
    }

    fn log(&self) -> String {
        self.log.lock().unwrap().clone()
    }

    fn stop(mut self) {
        let _ = self.stop.take().unwrap().send(());
        let _ = self.thread.take().unwrap().join();
    }
}

fn load_config() -> Config {
    Config {
        audience: harness::AUD.into(),
        http_bind: "127.0.0.1:0".into(),
        relay_bind: "127.0.0.1:0".into(),
        relay_enabled: true,
        store_path: ":memory:".into(),
        relay_log_every_s: 1,
        drain_s: 1,
        // Every load client is on 127.0.0.1: the per-source handshake limits (a hostile-source
        // brake, not a capacity limit) would otherwise make 2000 joins take minutes.
        relay_hello_per_src_per_s: 60_000,
        relay_hello_per_48_per_s: 60_000,
        relay_hello_per_32_per_s: 60_000,
        relay_join_per_src_per_s: 60_000,
        relay_join_per_48_per_s: 60_000,
        relay_join_per_32_per_s: 60_000,
        relay_join_global_per_s: 60_000,
        relay_join_global_burst: 60_000,
        trusted_client_header: Some("x-test-client".into()),
        trusted_proxy_source: Some("127.0.0.1".into()),
        allow_shared_client_address: true,
        // Room members are registered up front under a handful of names.
        name_new_owners_per_hour: 1_000_000,
        ..Config::default()
    }
}

fn key(seed: u32) -> SigningKey {
    let mut s = [0u8; 32];
    s[..4].copy_from_slice(&seed.to_be_bytes());
    s[31] = 0x10;
    SigningKey::from_bytes(&s)
}

// ------------------------------------------------------------------------------------------

#[test]
#[ignore = "load: ./dev server load"]
fn ed25519_verifies_per_second_one_core() {
    let h = std::thread::spawn(|| {
        taskset(&["-p", "-c", &cpu_split().0, &my_tid()]);
        let k = key(1);
        let vk = k.verifying_key();
        let msgs: Vec<(Vec<u8>, ed25519_dalek::Signature)> = (0..256u32)
            .map(|i| {
                let m = format!("SKYPC-API\0 message {i} with a body hash and nonce").into_bytes();
                let s = k.sign(&m);
                (m, s)
            })
            .collect();
        let tid = my_tid();
        let (t, c0) = (Instant::now(), cpu_ns(&tid));
        let mut n = 0u64;
        while t.elapsed() < Duration::from_secs(3) {
            for (m, s) in &msgs {
                assert!(vk.verify_strict(m, s).is_ok());
                n += 1;
            }
        }
        let cpu = (cpu_ns(&tid) - c0) as f64 / 1e9;
        let wall = t.elapsed().as_secs_f64();
        // The cheaper plain verify, for reference.
        let t2 = Instant::now();
        let mut n2 = 0u64;
        while t2.elapsed() < Duration::from_secs(1) {
            for (m, s) in &msgs {
                assert!(vk.verify(m, s).is_ok());
                n2 += 1;
            }
        }
        (n as f64 / cpu, n as f64 / wall, n2 as f64 / t2.elapsed().as_secs_f64())
    });
    let (per_cpu_s, per_wall_s, plain) = h.join().unwrap();
    println!("LOAD | ed25519 verify_strict | {per_cpu_s:.0}/s per CPU-second ({per_wall_s:.0}/s wall on a shared vCPU); verify {plain:.0}/s |");
    assert!(per_cpu_s > 1000.0);
}

// ------------------------------------------------------------------------------------------

/// Latency histogram: 10 us buckets up to 200 ms (fixed memory, so RSS shows the server).
const BUCKET_US: u64 = 10;
const BUCKETS: usize = 20_000;

struct Tally {
    sent: AtomicU64,
    expected: AtomicU64,
    got: AtomicU64,
    hist: Vec<AtomicU64>,
    max_us: AtomicU64,
}

impl Tally {
    fn new() -> Self {
        Self {
            sent: AtomicU64::new(0),
            expected: AtomicU64::new(0),
            got: AtomicU64::new(0),
            hist: (0..BUCKETS).map(|_| AtomicU64::new(0)).collect(),
            max_us: AtomicU64::new(0),
        }
    }

    fn record(&self, us: u64) {
        let i = usize::try_from(us / BUCKET_US).unwrap_or(BUCKETS - 1).min(BUCKETS - 1);
        self.hist[i].fetch_add(1, Ordering::Relaxed);
        self.max_us.fetch_max(us, Ordering::Relaxed);
    }

    /// The upper edge of the bucket holding quantile `p`, microseconds.
    fn pct(&self, p: f64) -> u64 {
        let total: u64 = self.hist.iter().map(|h| h.load(Ordering::Relaxed)).sum();
        #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, clippy::cast_precision_loss)]
        let want = ((total as f64) * p).ceil() as u64;
        let mut acc = 0;
        for (i, h) in self.hist.iter().enumerate() {
            acc += h.load(Ordering::Relaxed);
            if acc >= want.max(1) {
                return (i as u64 + 1) * BUCKET_US;
            }
        }
        BUCKETS as u64 * BUCKET_US
    }
}

fn now_ns(epoch: Instant) -> u64 {
    u64::try_from(epoch.elapsed().as_nanos()).unwrap()
}

/// One member's traffic: 20 DATA/s of 200 bytes (the host to all guests, a guest to the host),
/// plus taking in everything the relay sends it, until `stop`.
async fn member(mut c: RelayClient, guests: u64, epoch: Instant, measuring: Arc<std::sync::atomic::AtomicBool>, stop: Arc<std::sync::atomic::AtomicBool>, tally: Arc<Tally>) {
    let to = if c.slot() == 0 { wire::TO_ALL } else { 0 };
    let fan = if c.slot() == 0 { guests } else { 1 };
    let (up, conn) = (c.sess.up, c.sess.conn);
    let sock = c.sock.clone();
    let relay = c.relay;
    // A random phase inside the 50 ms period.
    tokio::time::sleep(Duration::from_millis(u64::from(skypc_server::relay::session::random32()[0]) % 50)).await;
    let mut tick = tokio::time::interval(Duration::from_millis(50));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Delay);
    let mut buf = [0u8; 1500];
    let mut body = [0u8; 200];
    while !stop.load(Ordering::Relaxed) {
        tokio::select! {
            _ = tick.tick() => {
                c.ctr += 1;
                body[..8].copy_from_slice(&now_ns(epoch).to_be_bytes());
                let d = client::member(&up, ty::DATA, &conn, c.ctr, &[to], &body);
                let _ = sock.send_to(&d, relay).await;
                if measuring.load(Ordering::Relaxed) {
                    tally.sent.fetch_add(1, Ordering::Relaxed);
                    tally.expected.fetch_add(fan, Ordering::Relaxed);
                }
            }
            r = sock.recv_from(&mut buf) => {
                let Ok((n, _)) = r else { continue };
                if let Some(Relayed::Deliver { body, .. }) = c.sess.inbound.open(&buf[..n])
                    && body.len() >= 8
                {
                    let t = u64::from_be_bytes(body[..8].try_into().unwrap());
                    if measuring.load(Ordering::Relaxed) {
                        tally.got.fetch_add(1, Ordering::Relaxed);
                        tally.record(now_ns(epoch).saturating_sub(t) / 1000);
                    }
                }
            }
        }
    }
}

fn relay_load(rooms: u32, egress: Option<u32>, measure: Duration) {
    let mut cfg = load_config();
    if let Some(e) = egress {
        cfg.relay_egress_bytes_per_s = e;
    }
    let server = Server::start(cfg);
    let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(4).enable_all().build().unwrap();
    let epoch = Instant::now();
    let measuring = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let stop = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let tally = Arc::new(Tally::new());
    let setup = Instant::now();
    // Rooms admit registered keys only (final review C1): register every member first.
    rt.block_on(async {
        let store = server.state.store();
        for r in 0..rooms * 4 {
            let name = format!("Load{}", r % 8);
            store
                .assign_tag_async(
                    key(r).verifying_key().to_bytes(),
                    &name,
                    server.clock.now_ms(),
                )
                .await
                .unwrap();
        }
    });
    let tasks = rt.block_on(async {
        let mut tasks = Vec::new();
        // Rooms in batches of 25 (tickets live 30 s), all members joining at once.
        for batch in 0..rooms.div_ceil(25) {
            let mut joins = Vec::new();
            for r in batch * 25..((batch + 1) * 25).min(rooms) {
                let host = key(r * 4);
                let guests: Vec<SigningKey> = (1..=3).map(|i| key(r * 4 + i)).collect();
                let gpk: Vec<[u8; 32]> = guests.iter().map(|g| g.verifying_key().to_bytes()).collect();
                let ip = std::net::IpAddr::V4(std::net::Ipv4Addr::new(10, u8::try_from(r / 250).unwrap(), u8::try_from(r % 250).unwrap(), 1));
                let (_rid, ht, gts) = server.finder.room_with_tickets(&host.verifying_key().to_bytes(), &gpk, ip, server.clock.now_ms()).unwrap();
                let relay = server.relay;
                let mut members = vec![(host, ht)];
                members.extend(guests.into_iter().zip(gts.into_iter().map(|(t, _)| t)));
                for (k, t) in members {
                    joins.push(tokio::spawn(async move {
                        let sock = Arc::new(UdpSocket::bind("127.0.0.1:0").await.unwrap());
                        RelayClient::join(sock, relay, &k, &t).await
                    }));
                }
            }
            for j in joins {
                let c = j.await.unwrap().expect("join");
                tasks.push(tokio::spawn(member(c, 3, epoch, measuring.clone(), stop.clone(), tally.clone())));
            }
        }
        tasks
    });
    let setup_s = setup.elapsed();
    rt.block_on(async { tokio::time::sleep(WARMUP).await });
    let log0 = server.log();
    let (fwd0, shed0) = (counter(&log0, "forwarded"), server.shed.get());
    let (c0, p0, rss0, t0) = (cpu_ns(&server.tid), process_cpu_ns(), rss_kib(), Instant::now());
    measuring.store(true, Ordering::Relaxed);
    let mut rss_peak = rss0;
    let mut rss_at: Vec<u64> = Vec::new();
    for i in 0..measure.as_secs() {
        rt.block_on(async { tokio::time::sleep(Duration::from_secs(1)).await });
        rss_peak = rss_peak.max(rss_kib());
        if i % 60 == 59 {
            rss_at.push(rss_kib() / 1024);
        }
    }
    measuring.store(false, Ordering::Relaxed);
    let wall = t0.elapsed().as_secs_f64();
    let (c1, p1, rss1) = (cpu_ns(&server.tid), process_cpu_ns(), rss_kib());
    // Let the last packets land, then read the counters.
    rt.block_on(async { tokio::time::sleep(Duration::from_millis(1500)).await });
    let log1 = server.log();
    stop.store(true, Ordering::Relaxed);
    rt.block_on(async {
        for t in tasks {
            let _ = t.await;
        }
    });
    let fwd = counter(&log1, "forwarded") - fwd0;
    let shed = server.shed.get() - shed0;
    let (sent, expected, got) = (tally.sent.load(Ordering::Relaxed), tally.expected.load(Ordering::Relaxed), tally.got.load(Ordering::Relaxed));
    let (p50, p99, p999, max) = (tally.pct(0.5), tally.pct(0.99), tally.pct(0.999), tally.max_us.load(Ordering::Relaxed));
    let server_cpu = (c1 - c0) as f64 / 1e9;
    let proc_cpu = (p1 - p0) as f64 / 1e9;
    let pkts_in = sent as f64 / wall;
    let pkts_out = got as f64 / wall;
    let us_per_pkt = server_cpu * 1e6 / (sent + got).max(1) as f64;
    let over = |n: &str| counter(&log1, n) - counter(&log0, n);
    println!(
        "LOAD | relay {rooms} rooms x 4 (egress cap {} MiB/s) | in {pkts_in:.0} pkt/s, out {pkts_out:.0} pkt/s, delivered {:.2} % | latency p50 {p50} us, p99 {p99} us, p99.9 {p999} us, max {max} us | server thread CPU {:.1} % of one core ({us_per_pkt:.2} us per packet in+out), whole process {:.1} cores | RSS {} -> {} MiB (peak {}) | forwarded {fwd}, shed {shed}, over_budget {}, egress_limited {}, conn_limited {} | setup {setup_s:.1?} | RSS per minute {rss_at:?} MiB |",
        egress.unwrap_or(load_config().relay_egress_bytes_per_s) >> 20,
        100.0 * got as f64 / expected.max(1) as f64,
        100.0 * server_cpu / wall,
        proc_cpu / wall,
        rss0 / 1024,
        rss1 / 1024,
        rss_peak / 1024,
        over("over_budget"),
        over("egress_limited"),
        over("conn_limited"),
    );
    server.stop();
    assert!(sent > 0 && got > 0);
}

#[test]
#[ignore = "load: ./dev server load"]
fn relay_load_100_rooms() {
    relay_load(100, None, MEASURE);
}

#[test]
#[ignore = "load: ./dev server load"]
fn relay_load_250_rooms() {
    relay_load(250, None, MEASURE);
}

#[test]
#[ignore = "load: ./dev server load"]
fn relay_load_500_rooms() {
    relay_load(500, None, MEASURE);
}

/// Soak: 500 rooms for 5 minutes (RSS growth, counters over time).
#[test]
#[ignore = "load: ./dev server load"]
fn relay_soak_500_rooms_5_min() {
    relay_load(500, None, Duration::from_secs(300));
}

/// Beyond the target: where the single relay thread runs out.
#[test]
#[ignore = "load: ./dev server load"]
fn relay_load_1000_rooms() {
    relay_load(1000, None, MEASURE);
}

/// 1000 rooms under the old 16 MiB/s egress cap (an operator with a ~134 Mbit/s uplink).
#[test]
#[ignore = "load: ./dev server load"]
fn relay_load_1000_rooms_egress_16mib() {
    relay_load(1000, Some(16 << 20), MEASURE);
}

// ------------------------------------------------------------------------------------------

/// A signed request with the client address header, on its own connection.
#[allow(clippy::too_many_arguments)]
async fn signed(api: SocketAddr, k: &SigningKey, clock: &JumpClock, nonce: u64, ip: &str, method: &str, path: &str, body: &[u8]) -> u16 {
    let mut n = [0u8; 16];
    n[..8].copy_from_slice(&nonce.to_be_bytes());
    n[8..].copy_from_slice(&k.verifying_key().to_bytes()[..8]);
    let mut h = testclient::sign_headers(k, harness::AUD, method, path, body, clock.now_ms(), &n);
    h.push(("X-Test-Client", ip.to_string()));
    http_status(api, method, path, &h, body).await.unwrap_or(0)
}

/// One request on its own connection; `None` on a connection error (counted, not a panic).
async fn http_status(api: SocketAddr, method: &str, path: &str, headers: &[(&str, String)], body: &[u8]) -> Option<u16> {
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    let mut s = tokio::net::TcpStream::connect(api).await.ok()?;
    let mut req = format!("{method} {path} HTTP/1.1\r\nHost: skypc\r\nConnection: close\r\nContent-Length: {}\r\n", body.len());
    for (k, v) in headers {
        req.push_str(&format!("{k}: {v}\r\n"));
    }
    req.push_str("\r\n");
    s.write_all(req.as_bytes()).await.ok()?;
    s.write_all(body).await.ok()?;
    let mut raw = Vec::new();
    s.read_to_end(&mut raw).await.ok()?;
    String::from_utf8_lossy(&raw).get(9..12)?.parse().ok()
}

#[test]
#[ignore = "load: ./dev server load"]
fn presence_5000_sessions() {
    const N: u32 = 5000;
    let server = Server::start(load_config());
    let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(4).enable_all().build().unwrap();
    let store = server.state.store().clone();
    let clock = server.clock.clone();
    let keys: Vec<SigningKey> = (0..N).map(|i| key(1_000_000 + i)).collect();
    rt.block_on(async {
        for (i, k) in keys.iter().enumerate() {
            let name = format!("Load{}", i % 10);
            store.assign_tag_async(k.verifying_key().to_bytes(), &name, clock.now_ms() - harness::DAY).await.unwrap();
        }
    });
    let rss_base = rss_kib();
    let stop = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let measuring = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let lat = Arc::new(Mutex::new(Vec::<u32>::new()));
    let (ok, bad, polls_ok) = (Arc::new(AtomicU64::new(0)), Arc::new(AtomicU64::new(0)), Arc::new(AtomicU64::new(0)));
    let bad_setup = Arc::new(AtomicU64::new(0));
    let api = server.api;
    let tasks: Vec<_> = keys
        .into_iter()
        .enumerate()
        .map(|(i, k)| {
            let (stop, measuring, lat, ok, bad, polls_ok, clock) =
                (stop.clone(), measuring.clone(), lat.clone(), ok.clone(), bad.clone(), polls_ok.clone(), clock.clone());
            let bad_setup = bad_setup.clone();
            let ip = format!("10.{}.{}.{}", i / 62500, (i / 250) % 250, i % 250 + 1);
            rt.spawn(async move {
                let k = Arc::new(k);
                // The long-poll, renewed whenever it answers.
                let (k2, ip2, stop2, clock2, polls_ok2) = (k.clone(), ip.clone(), stop.clone(), clock.clone(), polls_ok.clone());
                let start = Duration::from_millis(u64::try_from(i).unwrap() * 15_000 / u64::from(N));
                let poller = tokio::spawn(async move {
                    tokio::time::sleep(start).await;
                    let mut n = 1u64 << 32;
                    while !stop2.load(Ordering::Relaxed) {
                        n += 1;
                        if signed(api, &k2, &clock2, n, &ip2, "GET", "/v1/events?wait=25", b"").await == 200 {
                            polls_ok2.fetch_add(1, Ordering::Relaxed);
                        } else {
                            tokio::time::sleep(Duration::from_secs(1)).await;
                        }
                    }
                });
                tokio::time::sleep(Duration::from_millis(u64::try_from(i).unwrap() * 15_000 / u64::from(N))).await;
                let mut tick = tokio::time::interval(Duration::from_secs(15));
                let mut n = 0u64;
                let body = br#"{"status":"town","hidden":false}"#;
                while !stop.load(Ordering::Relaxed) {
                    tick.tick().await;
                    n += 1;
                    let t = Instant::now();
                    let st = signed(api, &k, &clock, n, &ip, "POST", "/v1/presence", body).await;
                    if measuring.load(Ordering::Relaxed) {
                        lat.lock().unwrap().push(u32::try_from(t.elapsed().as_micros()).unwrap_or(u32::MAX));
                        if st == 200 { ok.fetch_add(1, Ordering::Relaxed) } else { bad.fetch_add(1, Ordering::Relaxed) };
                    } else if st != 200 {
                        bad_setup.fetch_add(1, Ordering::Relaxed);
                    }
                }
                poller.abort();
            })
        })
        .collect();
    // Every session up (one heartbeat period), then measure two periods.
    rt.block_on(async { tokio::time::sleep(Duration::from_secs(16)).await });
    let (c0, p0, rss0, t0) = (cpu_ns(&server.tid), process_cpu_ns(), rss_kib(), Instant::now());
    let waiters = server.state.hub().waiters();
    let online = server.state.presence_table().len();
    measuring.store(true, Ordering::Relaxed);
    rt.block_on(async { tokio::time::sleep(Duration::from_secs(30)).await });
    measuring.store(false, Ordering::Relaxed);
    let wall = t0.elapsed().as_secs_f64();
    let (c1, p1, rss1) = (cpu_ns(&server.tid), process_cpu_ns(), rss_kib());
    stop.store(true, Ordering::Relaxed);
    for t in tasks {
        t.abort();
    }
    let (okn, badn) = (ok.load(Ordering::Relaxed), bad.load(Ordering::Relaxed));
    let mut l = std::mem::take(&mut *lat.lock().unwrap());
    let (p50, p99, max) = (pct(&mut l, 0.5), pct(&mut l, 0.99), l.last().copied().unwrap_or(0));
    let server_cpu = (c1 - c0) as f64 / 1e9;
    println!(
        "LOAD | presence {N} sessions (heartbeat 15 s + long-poll) | {:.0} heartbeats/s, ok {okn}, failed {badn} (before the window: {}) | latency p50 {p50} us, p99 {p99} us, max {max} us | online {online}, polls held {waiters} | server thread CPU {:.1} % of one core ({:.0} us per heartbeat), whole process {:.1} cores | RSS {} -> {} MiB, {:.1} KiB per session with its held poll (client and server side together) |",
        (okn + badn) as f64 / wall,
        bad_setup.load(Ordering::Relaxed),
        100.0 * server_cpu / wall,
        server_cpu * 1e6 / (okn + badn).max(1) as f64,
        (p1 - p0) as f64 / 1e9 / wall,
        rss0 / 1024,
        rss1 / 1024,
        (rss0 - rss_base) as f64 / f64::from(N),
    );
    drop(rt);
    server.stop();
    assert!(okn > 0);
}

/// Review I2: the end-to-end server CPU of a forged-signature flood at 3000 requests a second
/// (each a new TCP connection: accept, HTTP parse, the source gate, the key lookup, the global
/// bucket, a 200-byte body read, SHA-256 and one failing `verify_strict`), from 3000 client
/// addresses at 1/s each (within their failure allowance, so every request reaches the verify).
#[test]
#[ignore = "load: ./dev server load"]
fn forged_flood_cpu_3000_per_s() {
    const RATE: u64 = 3000;
    let server = Server::start(load_config());
    let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(4).enable_all().build().unwrap();
    let victim = key(7);
    let clock = server.clock.clone();
    let store = server.state.store().clone();
    rt.block_on(async { store.assign_tag_async(victim.verifying_key().to_bytes(), "Ash", clock.now_ms() - harness::DAY).await.unwrap() });
    let auth = server.state.auth();
    let api = server.api;
    let statuses = Arc::new(Mutex::new(std::collections::BTreeMap::<u16, u64>::new()));
    let run = |secs: u64, statuses: Arc<Mutex<std::collections::BTreeMap<u16, u64>>>| {
        let clock = clock.clone();
        let victim = victim.clone();
        rt.block_on(async move {
            let mut tick = tokio::time::interval(Duration::from_millis(10));
            let mut handles = Vec::new();
            let mut i = 0u64;
            for _ in 0..secs * 100 {
                tick.tick().await;
                for _ in 0..RATE / 100 {
                    i += 1;
                    let src = i % RATE;
                    let ip = format!("11.{}.{}.1", src / 250, src % 250);
                    let mut n = [0u8; 16];
                    n[..8].copy_from_slice(&i.to_be_bytes());
                    let body = [b'x'; 200];
                    let mut h = testclient::sign_headers(&victim, harness::AUD, "POST", "/v1/friends/request", &body, clock.now_ms(), &n);
                    for (k, v) in &mut h {
                        if k.eq_ignore_ascii_case("x-skypc-sig") {
                            *v = "07".repeat(64);
                        }
                    }
                    h.push(("X-Test-Client", ip));
                    let statuses = statuses.clone();
                    handles.push(tokio::spawn(async move {
                        let st = http_status(api, "POST", "/v1/friends/request", &h, &body).await.unwrap_or(0);
                        *statuses.lock().unwrap().entry(st).or_default() += 1;
                    }));
                }
            }
            for h in handles {
                let _ = h.await;
            }
        });
    };
    run(3, statuses.clone());
    statuses.lock().unwrap().clear();
    let (c0, v0, t0) = (cpu_ns(&server.tid), auth.verifies(), Instant::now());
    run(10, statuses.clone());
    let wall = t0.elapsed().as_secs_f64();
    let (c1, v1) = (cpu_ns(&server.tid), auth.verifies());
    let st = statuses.lock().unwrap().clone();
    let n: u64 = st.values().sum();
    let cpu = (c1 - c0) as f64 / 1e9;
    let us = cpu * 1e6 / n.max(1) as f64;
    println!(
        "LOAD | forged-signature flood, new connection per request | {:.0} req/s for {wall:.1} s, statuses {st:?}, verifies {} | server thread CPU {:.1} % of one core, {us:.0} us per forged request end to end | at 6000/s (auth_global_per_s): about {:.0} % of one core |",
        n as f64 / wall,
        v1 - v0,
        100.0 * cpu / wall,
        us * 6000.0 / 1e4,
    );
    drop(rt);
    server.stop();
    assert!(st.get(&401).copied().unwrap_or(0) * 10 >= n * 9, "forged requests reach the verify and get 401: {st:?}");
}
