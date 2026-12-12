//! The relay's socket runner. A reader task sorts datagrams into three bounded lanes
//! ([`Classifier`]):
//!
//! - **fast**: member messages from a (connection, address) pair that proved itself
//!   ([`super::Known`]) while that connection is within its reader rate (a token bucket per
//!   connection, charged for every such datagram whatever its MAC: a counter, no crypto);
//! - **slow**: everything else (HELLO, JOIN, REBIND, unknown or spoofed traffic);
//! - **demoted**: a known connection over its reader rate.
//!
//! A full lane sheds its new datagram (counted). One worker owns the [`Relay`] and takes work in
//! a fixed weighted order ([`Schedule`]): in every cycle of `SLOW_EVERY + 2` items, `SLOW_EVERY`
//! go to the fast lane, one to the slow lane (handshakes always progress) and one to the demoted
//! lane; an empty lane passes its turn on. So one member flooding from its own address is demoted
//! after its burst, sheds in its own lane, and can neither starve handshakes nor push the other
//! members out of the fast lane.
//!
//! The worker ticks once a second, logs its counters every `log_every` (counters only) and sends
//! without waiting (a full socket buffer drops the datagram), except a burst to many members (the
//! drain's CREDENTIAL and DRAIN, the stop's GONE): those wait for the socket, [`BURST`] at a time
//! with a yield in between, so a full send buffer cannot swallow them. If the worker ends or panics
//! the reader is aborted; if the reader ends the worker returns an error. Time comes from the injected
//! [`Clock`] for everything the relay decides; tokio's timer only paces the tick and the log.
use std::collections::{HashMap, HashSet};
use std::net::SocketAddr;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, PoisonError};
use std::time::Duration;

use tokio::net::UdpSocket;
use tokio::sync::mpsc::error::TryRecvError;
use tokio::sync::{Notify, mpsc, watch};
use tokio::task::JoinHandle;

use super::wire::{ConnId, MAX_DATAGRAM, ty};
use super::{Known, Out, Relay};
use crate::clock::Clock;
use crate::config::Config;
use crate::limits::TokenBucket;

/// Fast items per slow (and per demoted) item in the worker's cycle.
pub const SLOW_EVERY: u32 = 8;
/// Datagrams one worker turn sends without waiting; a larger batch is a burst (paced).
pub const BURST: usize = 64;

/// Send `out`: a small batch without waiting (UDP: a full buffer drops), a burst waiting for the
/// socket, [`BURST`] datagrams per yield.
async fn flush(sock: &UdpSocket, out: &mut Vec<Out>) {
    if out.len() <= BURST {
        for o in out.drain(..) {
            let _ = sock.try_send_to(&o.bytes, o.dst);
        }
        return;
    }
    for (i, o) in out.drain(..).enumerate() {
        let _ = sock.send_to(&o.bytes, o.dst).await;
        if (i + 1) % BURST == 0 {
            tokio::task::yield_now().await;
        }
    }
}

/// A queue lane.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Lane {
    /// Proven member traffic within its rate.
    Fast,
    /// Handshakes and everything unproven.
    Slow,
    /// Proven member traffic over its rate.
    Demoted,
}

/// Datagrams shed (counters only): lane full, or oversized (counted as slow).
#[derive(Debug, Default)]
pub struct Shed {
    fast: AtomicU64,
    slow: AtomicU64,
    demoted: AtomicU64,
}

impl Shed {
    /// All lanes together.
    #[must_use]
    pub fn get(&self) -> u64 {
        self.fast() + self.slow() + self.demoted()
    }

    /// Shed from the fast lane.
    #[must_use]
    pub fn fast(&self) -> u64 {
        self.fast.load(Ordering::Relaxed)
    }

    /// Shed from the slow lane.
    #[must_use]
    pub fn slow(&self) -> u64 {
        self.slow.load(Ordering::Relaxed)
    }

    /// Shed from the demoted lane.
    #[must_use]
    pub fn demoted(&self) -> u64 {
        self.demoted.load(Ordering::Relaxed)
    }

    /// Count one shed datagram of `lane`.
    pub fn add(&self, lane: Lane) {
        let c = match lane {
            Lane::Fast => &self.fast,
            Lane::Slow => &self.slow,
            Lane::Demoted => &self.demoted,
        };
        c.fetch_add(1, Ordering::Relaxed);
    }
}

/// The reader's sorting: proven pairs and their per-connection rate.
pub struct Classifier {
    known: Known,
    buckets: HashMap<ConnId, TokenBucket>,
    per_s: f64,
    burst: f64,
}

impl Classifier {
    /// Over `known`, with `per_s` datagrams per second (burst `burst`) per connection.
    #[must_use]
    pub fn new(known: Known, per_s: u32, burst: u32) -> Self {
        Self { known, buckets: HashMap::new(), per_s: f64::from(per_s), burst: f64::from(burst) }
    }

    /// The lane of datagram `d` from `src` at `now_ms`.
    pub fn classify(&mut self, now_ms: u64, src: SocketAddr, d: &[u8]) -> Lane {
        let (Some(&t), Some(conn)) = (d.get(1), d.get(2..18)) else { return Lane::Slow };
        if !ty::member(t) || t == ty::REBIND {
            return Lane::Slow;
        }
        let Ok(conn) = <ConnId>::try_from(conn) else { return Lane::Slow };
        let (proven, n_known) = {
            let k = self.known.read().unwrap_or_else(PoisonError::into_inner);
            (k.contains(&(conn, src)), k.len())
        };
        if !proven {
            return Lane::Slow;
        }
        // Bounded by the proven pairs: forget connections that are gone now and then.
        if self.buckets.len() > n_known.saturating_mul(2).saturating_add(64) {
            let live: HashSet<ConnId> =
                self.known.read().unwrap_or_else(PoisonError::into_inner).iter().map(|(c, _)| *c).collect();
            self.buckets.retain(|c, _| live.contains(c));
        }
        let (per_s, burst) = (self.per_s, self.burst);
        let b = self.buckets.entry(conn).or_insert_with(|| TokenBucket::new(per_s, burst));
        if b.take(now_ms, 1.0) { Lane::Fast } else { Lane::Demoted }
    }
}

/// The worker's weighted order over the lanes.
#[derive(Debug, Default)]
pub struct Schedule {
    served: u32,
}

impl Schedule {
    /// The lane order for the next item.
    #[must_use]
    pub fn order(&self) -> [Lane; 3] {
        match self.served % (SLOW_EVERY + 2) {
            p if p < SLOW_EVERY => [Lane::Fast, Lane::Slow, Lane::Demoted],
            p if p == SLOW_EVERY => [Lane::Slow, Lane::Fast, Lane::Demoted],
            _ => [Lane::Demoted, Lane::Slow, Lane::Fast],
        }
    }

    /// The next item: `take` is asked for each lane in [`Schedule::order`] until one has one.
    pub fn pick<T>(&mut self, mut take: impl FnMut(Lane) -> Option<T>) -> Option<T> {
        for lane in self.order() {
            if let Some(x) = take(lane) {
                self.served = self.served.wrapping_add(1);
                return Some(x);
            }
        }
        None
    }
}

/// Runner settings.
#[derive(Debug, Clone, Copy)]
pub struct ServeOpts {
    /// Datagrams each lane holds.
    pub queue: usize,
    /// Counter log interval.
    pub log_every: Duration,
    /// Reader rate per proven connection, datagrams per second.
    pub conn_pkts_per_s: u32,
    /// Reader burst per proven connection.
    pub conn_pkts_burst: u32,
}

impl ServeOpts {
    /// From the config.
    #[must_use]
    pub fn from_config(c: &Config) -> Self {
        Self {
            queue: c.relay_queue_len,
            log_every: Duration::from_secs(c.relay_log_every_s),
            conn_pkts_per_s: c.relay_conn_pkts_per_s,
            conn_pkts_burst: c.relay_conn_pkts_burst,
        }
    }
}

struct AbortOnDrop(JoinHandle<()>);

impl Drop for AbortOnDrop {
    fn drop(&mut self) {
        self.0.abort();
    }
}

type Item = (SocketAddr, Vec<u8>);

/// Serve `relay` on `sock` until `shutdown` changes (or its sender is dropped). No drain: see
/// [`serve_with`].
///
/// # Errors
/// An error if the reader task ended (the worker cannot go on without it).
pub async fn serve(
    sock: UdpSocket,
    relay: Relay,
    clock: Arc<dyn Clock>,
    opts: ServeOpts,
    shed: Arc<Shed>,
    shutdown: watch::Receiver<bool>,
) -> std::io::Result<()> {
    let (_keep, drain) = watch::channel(false);
    let ctl = Control { drain, stop: shutdown, drain_s: 0 };
    serve_with(sock, relay, clock, opts, shed, ctl).await
}

/// The runner's shutdown signals.
pub struct Control {
    /// Set: start the drain ([`Relay::begin_drain`]): refuse new members, announce DRAIN with
    /// `drain_s`, keep relaying for exactly that long (or until no member is left), then stop
    /// (GONE restart).
    pub drain: watch::Receiver<bool>,
    /// Set (or its sender dropped): send every member GONE(restart) and return at once.
    pub stop: watch::Receiver<bool>,
    /// The drain time announced in DRAIN and kept, seconds.
    pub drain_s: u64,
}

type Done = (super::ResumeJob, Option<std::collections::HashSet<[u8; 32]>>);

/// Serve `relay` on `sock` with a drain: when `ctl.drain` is set the relay refuses new members,
/// tells the members (CREDENTIAL, DRAIN `drain_s`) and keeps relaying for `drain_s`; then (or as
/// soon as `ctl.stop` is set) it sends GONE(restart) and returns. Host RESUMEs get their block
/// lookup here (spawned, off the worker, cut off after the relay's lookup timeout).
///
/// # Errors
/// An error if the reader task ended (the worker cannot go on without it).
pub async fn serve_with(
    sock: UdpSocket,
    mut relay: Relay,
    clock: Arc<dyn Clock>,
    opts: ServeOpts,
    shed: Arc<Shed>,
    ctl: Control,
) -> std::io::Result<()> {
    let Control { drain: mut drain_rx, stop: mut shutdown, drain_s } = ctl;
    let (done_tx, mut done_rx) = mpsc::channel::<Done>(relay.resume_jobs_max().max(1));
    let check = relay.resume_check();
    let lookup_timeout = relay.resume_lookup_timeout();
    let mut stop_at: Option<tokio::time::Instant> = None;
    let sock = Arc::new(sock);
    let q = opts.queue.max(1);
    let (ftx, mut frx) = mpsc::channel::<Item>(q);
    let (stx, mut srx) = mpsc::channel::<Item>(q);
    let (dtx, mut drx) = mpsc::channel::<Item>(q);
    let wake = Arc::new(Notify::new());
    let mut classifier = Classifier::new(relay.known(), opts.conn_pkts_per_s, opts.conn_pkts_burst);
    let (rs, rshed, rclock, rwake) = (sock.clone(), shed.clone(), clock.clone(), wake.clone());
    let _reader = AbortOnDrop(tokio::spawn(async move {
        // One byte more than the largest datagram, so an oversized one is seen and dropped.
        let mut buf = vec![0u8; MAX_DATAGRAM + 1];
        loop {
            match rs.recv_from(&mut buf).await {
                Ok((n, src)) => {
                    let Some(d) = buf.get(..n).filter(|_| n <= MAX_DATAGRAM) else {
                        rshed.add(Lane::Slow);
                        continue;
                    };
                    let lane = classifier.classify(rclock.now_ms(), src, d);
                    let tx = match lane {
                        Lane::Fast => &ftx,
                        Lane::Slow => &stx,
                        Lane::Demoted => &dtx,
                    };
                    if tx.try_send((src, d.to_vec())).is_err() {
                        rshed.add(lane);
                    } else {
                        rwake.notify_one();
                    }
                }
                // ICMP errors and the like: keep reading, without spinning.
                Err(_) => tokio::time::sleep(Duration::from_millis(1)).await,
            }
        }
    }));
    let tick_every = Duration::from_millis(super::POLL_EVERY_MS);
    let log_every = opts.log_every.max(Duration::from_millis(10));
    let start = tokio::time::Instant::now();
    let (mut next_tick, mut next_log) = (start + tick_every, start + log_every);
    let mut sched = Schedule::default();
    let mut out: Vec<Out> = Vec::new();
    let mut busy = 0u32;
    let mut drain_open = true;
    let mut stop_now = false;
    loop {
        // The drain first: a stop that comes right after it still finds the members told.
        if !relay.draining() && *drain_rx.borrow_and_update() {
            // DRAIN tells the truth: the relay keeps serving for exactly the announced time.
            let secs = u16::try_from(drain_s).unwrap_or(u16::MAX);
            stop_at = Some(tokio::time::Instant::now() + Duration::from_secs(u64::from(secs)));
            relay.begin_drain(clock.now_ms(), secs, &mut out);
            flush(&sock, &mut out).await;
        }
        // Nobody left on the relay: nothing to keep relaying for.
        let deadline = stop_at.is_some_and(|t| tokio::time::Instant::now() >= t || relay.conn_count() == 0);
        if stop_now || deadline || shutdown.has_changed().unwrap_or(true) {
            relay.stop(&mut out);
            flush(&sock, &mut out).await;
            break;
        }
        while let Ok((job, blocks)) = done_rx.try_recv() {
            relay.finish_resume(clock.now_ms(), job, blocks, &mut out);
        }
        let now = tokio::time::Instant::now();
        if now >= next_tick {
            relay.tick(clock.now_ms(), &mut out);
            next_tick = now + tick_every;
        }
        if now >= next_log {
            tracing::info!(
                target: "skypc::relay",
                "{} conns={} rooms={} shed_fast={} shed_slow={} shed_demoted={}",
                relay.stats(), relay.conn_count(), relay.room_count(), shed.fast(), shed.slow(), shed.demoted()
            );
            next_log = now + log_every;
        }
        let mut gone = 0;
        let item = sched.pick(|lane| {
            let rx = match lane {
                Lane::Fast => &mut frx,
                Lane::Slow => &mut srx,
                Lane::Demoted => &mut drx,
            };
            match rx.try_recv() {
                Ok(x) => Some(x),
                Err(TryRecvError::Disconnected) => {
                    gone += 1;
                    None
                }
                Err(TryRecvError::Empty) => None,
            }
        });
        match item {
            Some((src, d)) => {
                relay.handle(clock.now_ms(), src, &d, &mut out);
                // Let the reader (and the rest of the runtime) in while the lanes stay full.
                busy = busy.wrapping_add(1);
                if busy.is_multiple_of(64) {
                    tokio::task::yield_now().await;
                }
            }
            None if gone == 3 => return Err(std::io::Error::other("relay reader ended")),
            None => {
                tokio::select! {
                    _ = shutdown.changed() => stop_now = true,
                    r = drain_rx.changed(), if drain_open && !relay.draining() => {
                        // A dropped drain sender only means no drain will come.
                        drain_open = r.is_ok();
                    }
                    d = done_rx.recv() => {
                        if let Some((job, blocks)) = d {
                            relay.finish_resume(clock.now_ms(), job, blocks, &mut out);
                        }
                    }
                    () = tokio::time::sleep_until(next_tick.min(next_log).min(stop_at.unwrap_or(next_tick))) => {}
                    () = wake.notified() => {}
                }
            }
        }
        for job in relay.take_resume_jobs() {
            match &check {
                Some(chk) => {
                    let (fut, tx) = (chk.blocks(job.host), done_tx.clone());
                    tokio::spawn(async move {
                        // A hung store must not hold a job place: refused after the timeout.
                        let blocks = tokio::time::timeout(lookup_timeout, fut).await.ok().flatten();
                        let _ = tx.send((job, blocks)).await;
                    });
                }
                None => relay.finish_resume(clock.now_ms(), job, None, &mut out),
            }
        }
        flush(&sock, &mut out).await;
    }
    Ok(())
}
