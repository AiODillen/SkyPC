//! The relay's socket runner. A reader task sorts datagrams into two bounded queues: the fast
//! one for member messages from a (connection, address) pair that proved itself ([`super::Known`]),
//! the slow one for everything else (handshakes, junk). Full queues shed (counted). One worker
//! owns the [`Relay`], serves the fast queue first, ticks once a second, logs its counters every
//! `log_every` (counters only) and sends without waiting (a full socket buffer drops the
//! datagram). If the worker ends or panics the reader is aborted; if the reader ends the worker
//! returns an error. Time comes from the injected [`Clock`].
use std::net::SocketAddr;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, PoisonError};
use std::time::Duration;

use tokio::net::UdpSocket;
use tokio::sync::{mpsc, watch};
use tokio::task::JoinHandle;

use super::wire::{MAX_DATAGRAM, ty};
use super::{Known, Out, Relay};
use crate::clock::Clock;

/// Datagrams shed (a counter only): queue full or oversized.
#[derive(Debug, Default)]
pub struct Shed {
    fast: AtomicU64,
    slow: AtomicU64,
}

impl Shed {
    /// Both queues together.
    #[must_use]
    pub fn get(&self) -> u64 {
        self.fast() + self.slow()
    }

    /// Shed from the members' queue.
    #[must_use]
    pub fn fast(&self) -> u64 {
        self.fast.load(Ordering::Relaxed)
    }

    /// Shed from the handshake/unknown queue.
    #[must_use]
    pub fn slow(&self) -> u64 {
        self.slow.load(Ordering::Relaxed)
    }
}

/// Runner settings.
#[derive(Debug, Clone, Copy)]
pub struct ServeOpts {
    /// Datagrams each queue holds.
    pub queue: usize,
    /// Counter log interval.
    pub log_every: Duration,
}

struct AbortOnDrop(JoinHandle<()>);

impl Drop for AbortOnDrop {
    fn drop(&mut self) {
        self.0.abort();
    }
}

fn is_known(known: &Known, d: &[u8], src: SocketAddr) -> bool {
    let (Some(&t), Some(conn)) = (d.get(1), d.get(2..18)) else { return false };
    if !ty::member(t) || t == ty::REBIND {
        return false;
    }
    let Ok(conn) = <[u8; 16]>::try_from(conn) else { return false };
    known.read().unwrap_or_else(PoisonError::into_inner).contains(&(conn, src))
}

/// Serve `relay` on `sock` until `shutdown` changes (or its sender is dropped).
///
/// # Errors
/// An error if the reader task ended (the worker cannot go on without it).
pub async fn serve(
    sock: UdpSocket,
    mut relay: Relay,
    clock: Arc<dyn Clock>,
    opts: ServeOpts,
    shed: Arc<Shed>,
    mut shutdown: watch::Receiver<bool>,
) -> std::io::Result<()> {
    let sock = Arc::new(sock);
    let q = opts.queue.max(1);
    let (ftx, mut frx) = mpsc::channel::<(SocketAddr, Vec<u8>)>(q);
    let (stx, mut srx) = mpsc::channel::<(SocketAddr, Vec<u8>)>(q);
    let (rs, rshed, known) = (sock.clone(), shed.clone(), relay.known());
    let _reader = AbortOnDrop(tokio::spawn(async move {
        // One byte more than the largest datagram, so an oversized one is seen and dropped.
        let mut buf = vec![0u8; MAX_DATAGRAM + 1];
        loop {
            match rs.recv_from(&mut buf).await {
                Ok((n, src)) => {
                    let Some(d) = buf.get(..n).filter(|_| n <= MAX_DATAGRAM) else {
                        rshed.slow.fetch_add(1, Ordering::Relaxed);
                        continue;
                    };
                    let (tx, ctr) =
                        if is_known(&known, d, src) { (&ftx, &rshed.fast) } else { (&stx, &rshed.slow) };
                    if tx.try_send((src, d.to_vec())).is_err() {
                        ctr.fetch_add(1, Ordering::Relaxed);
                    }
                }
                // ICMP errors and the like: keep reading, without spinning.
                Err(_) => tokio::time::sleep(Duration::from_millis(1)).await,
            }
        }
    }));
    let mut tick = tokio::time::interval(Duration::from_millis(super::POLL_EVERY_MS));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    let every = opts.log_every.max(Duration::from_millis(10));
    let mut log = tokio::time::interval_at(tokio::time::Instant::now() + every, every);
    log.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    let mut out: Vec<Out> = Vec::new();
    loop {
        tokio::select! {
            biased;
            _ = shutdown.changed() => break,
            _ = tick.tick() => relay.tick(clock.now_ms(), &mut out),
            _ = log.tick() => tracing::info!(
                target: "skypc::relay",
                "{} conns={} rooms={} shed_fast={} shed_slow={}",
                relay.stats(), relay.conn_count(), relay.room_count(), shed.fast(), shed.slow()
            ),
            m = frx.recv() => match m {
                Some((src, d)) => relay.handle(clock.now_ms(), src, &d, &mut out),
                None => return Err(std::io::Error::other("relay reader ended")),
            },
            m = srx.recv() => match m {
                Some((src, d)) => relay.handle(clock.now_ms(), src, &d, &mut out),
                None => return Err(std::io::Error::other("relay reader ended")),
            },
        }
        for o in out.drain(..) {
            // Never wait on a full send buffer: the datagram is dropped (UDP semantics).
            let _ = sock.try_send_to(&o.bytes, o.dst);
        }
    }
    Ok(())
}
