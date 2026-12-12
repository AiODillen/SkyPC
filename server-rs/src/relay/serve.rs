//! The relay's socket runner: a reader task feeds a bounded queue (full: the datagram is shed),
//! one worker owns the [`Relay`] and sends its answers without waiting (a full socket buffer
//! drops them). Time comes from the injected [`Clock`]; nothing is logged.
use std::net::SocketAddr;
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Duration;

use tokio::net::UdpSocket;
use tokio::sync::{mpsc, watch};

use super::wire::MAX_DATAGRAM;
use super::{Out, Relay};
use crate::clock::Clock;

/// Datagrams shed because the queue was full or they were oversized (a counter only).
#[derive(Debug, Default)]
pub struct Shed(AtomicU64);

impl Shed {
    /// The count.
    #[must_use]
    pub fn get(&self) -> u64 {
        self.0.load(Ordering::Relaxed)
    }

    fn bump(&self) {
        self.0.fetch_add(1, Ordering::Relaxed);
    }
}

/// Serve `relay` on `sock` until `shutdown` changes (or its sender is dropped). `queue` bounds the
/// datagrams waiting for the worker; [`Relay::tick`] runs once a second.
///
/// # Errors
/// None today; the signature leaves room for bind-time checks.
pub async fn serve(
    sock: UdpSocket,
    mut relay: Relay,
    clock: Arc<dyn Clock>,
    queue: usize,
    shed: Arc<Shed>,
    mut shutdown: watch::Receiver<bool>,
) -> std::io::Result<()> {
    let sock = Arc::new(sock);
    let (tx, mut rx) = mpsc::channel::<(SocketAddr, Vec<u8>)>(queue.max(1));
    let reader_sock = sock.clone();
    let reader_shed = shed.clone();
    let reader = tokio::spawn(async move {
        // One byte more than the largest datagram, so an oversized one is seen and dropped.
        let mut buf = vec![0u8; MAX_DATAGRAM + 1];
        loop {
            match reader_sock.recv_from(&mut buf).await {
                Ok((n, src)) => {
                    let Some(d) = buf.get(..n).filter(|_| n <= MAX_DATAGRAM) else {
                        reader_shed.bump();
                        continue;
                    };
                    if tx.try_send((src, d.to_vec())).is_err() {
                        reader_shed.bump();
                    }
                }
                // ICMP errors and the like: keep reading, without spinning.
                Err(_) => tokio::time::sleep(Duration::from_millis(1)).await,
            }
        }
    });
    let mut tick = tokio::time::interval(Duration::from_millis(super::POLL_EVERY_MS));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    let mut out: Vec<Out> = Vec::new();
    loop {
        tokio::select! {
            m = rx.recv() => match m {
                Some((src, d)) => relay.handle(clock.now_ms(), src, &d, &mut out),
                None => break,
            },
            _ = tick.tick() => relay.tick(clock.now_ms(), &mut out),
            _ = shutdown.changed() => break,
        }
        for o in out.drain(..) {
            // Never wait on a full send buffer: the datagram is dropped (UDP semantics).
            let _ = sock.try_send_to(&o.bytes, o.dst);
        }
    }
    reader.abort();
    Ok(())
}
