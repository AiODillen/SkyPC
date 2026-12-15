//! Starting and supervising the whole server: store, API state, periodic sweep, HTTP API and
//! (if enabled) relay. Every long-running part is a task in one [`JoinSet`]; [`supervise`]
//! returns an error as soon as one ends or panics outside a shutdown, and the binary exits
//! non-zero (the restart policy brings it back).
//!
//! # Drain (SIGTERM, SIGINT)
//!
//! [`Shutdown`] turns signals into actions: the first sets the shutdown [`watch`] (the drain),
//! a second one exits at once. The drain, in order:
//!
//! 1. The API stops accepting connections; open ones finish their current request and close
//!    (at most `drain_s`, 20 s); waiting long-polls answer at once
//!    ([`crate::events::Hub::close`]). The relay refuses new JOIN and RESUME and sends every
//!    member a fresh CREDENTIAL and a sealed DRAIN announcing `drain_s`; rooms keep relaying for
//!    exactly that long (with no member left the relay stops at once).
//! 2. Then the relay sends every member a sealed GONE(restart) and stops
//!    ([`crate::relay::wire::gone::RESTART`]).
//! 3. [`finish`] stops the sweep and flushes the store's writer; the binary exits 0.
use std::net::SocketAddr;
use std::sync::Arc;

use socket2::{Domain, Protocol, Socket, Type};
use tokio::net::{TcpListener, UdpSocket};
use tokio::sync::watch;
use tokio::task::JoinSet;

use crate::clock::Clock;
use crate::config::Config;
use crate::http::{HttpOpts, serve_http};
use crate::relay::Relay;
use crate::relay::credential::{StoreResume, load_or_create_secret};
use crate::relay::serve::{Control, ServeOpts, Shed, serve_with};
use crate::relay::session::random32;
use crate::server::{AppState, router};
use crate::store::Store;

/// How a supervised task ended: its name and result.
pub type TaskEnd = (&'static str, Result<(), String>);

/// A started server.
pub struct Running {
    /// The API's bound address.
    pub http_addr: SocketAddr,
    /// The relay's bound address, if enabled.
    pub relay_addr: Option<SocketAddr>,
    /// Datagrams the relay shed.
    pub relay_shed: Arc<Shed>,
    /// The API state.
    pub state: AppState,
    /// The serving tasks (sweep, API, relay).
    pub tasks: JoinSet<TaskEnd>,
}

/// The relay's UDP socket with `buffer` bytes of receive and send buffer (the kernel caps them
/// at `net.core.rmem_max` / `wmem_max`).
///
/// # Errors
/// The socket, bind or conversion error.
pub fn relay_socket(bind: SocketAddr, buffer: usize) -> std::io::Result<UdpSocket> {
    let s = Socket::new(Domain::for_address(bind), Type::DGRAM, Some(Protocol::UDP))?;
    // Best effort: a smaller kernel limit is not fatal (the RUNBOOK says how to raise it).
    let _ = s.set_recv_buffer_size(buffer);
    let _ = s.set_send_buffer_size(buffer);
    s.set_nonblocking(true)?;
    s.bind(&bind.into())?;
    UdpSocket::from_std(s.into())
}

/// The API's listening socket with a listen backlog of `backlog` (the kernel caps it at
/// `net.core.somaxconn`; Tokio's own bind uses 1024).
///
/// # Errors
/// The socket, bind, listen or conversion error.
pub fn http_listener(bind: SocketAddr, backlog: u32) -> std::io::Result<TcpListener> {
    let s = Socket::new(Domain::for_address(bind), Type::STREAM, Some(Protocol::TCP))?;
    s.set_reuse_address(true)?;
    s.set_nonblocking(true)?;
    s.bind(&bind.into())?;
    s.listen(i32::try_from(backlog).unwrap_or(i32::MAX))?;
    TcpListener::from_std(s.into())
}

/// True if a bind address (`ip:port` or `[v6]:port`; [`Config::validate`] refuses anything else,
/// so there is no host name to judge) is a loopback or private address. Not an address: false.
#[must_use]
pub fn bind_is_local(bind: &str) -> bool {
    bind.parse::<SocketAddr>()
        .is_ok_and(|a| crate::auth::shared_peer(a.ip(), false))
}

/// The start refusal: without `trusted_client_header` every client behind a reverse proxy shares
/// the proxy's address, so the server starts only if the operator chose that explicitly
/// (`allow_shared_client_address = true`), whatever the bind address.
///
/// # Errors
/// The readable reason (no client data).
pub fn check_client_address(config: &Config) -> Result<(), String> {
    if config.trusted_client_header.is_none() && !config.allow_shared_client_address {
        return Err("trusted_client_header is not set: behind a reverse proxy every client would share one address \
(8 long-polls, 4 rooms, 50 signed requests per second and 1 registration per second for the whole service). \
Set trusted_client_header and trusted_proxy_source (RUNBOOK section 5), or allow_shared_client_address = true \
if clients reach the server directly"
            .to_string());
    }
    Ok(())
}

/// Descriptors the server needs besides its HTTP connections (store, relay socket, listener,
/// standard streams, log files): the margin of the open-file check.
const FD_MARGIN: u64 = 256;

/// Lines to log loudly at start: no `trusted_client_header` (only with
/// `allow_shared_client_address`; louder for a loopback or private `http_bind`, a reverse proxy or
/// NAT in front, where every client then shares the proxy's address), and an open-file limit (`nofile_soft`, from `/proc/self/limits`) below `http_max_connections`
/// plus a margin.
#[must_use]
pub fn startup_warnings(config: &Config, nofile_soft: Option<u64>) -> Vec<String> {
    let mut w = Vec::new();
    if config.trusted_client_header.is_none() {
        if bind_is_local(&config.http_bind) {
            w.push(format!(
                "WARNING: http_bind {} is loopback/private (a reverse proxy in front?) but trusted_client_header is not set: all clients share one address; per-address limits apply to everyone",
                config.http_bind
            ));
        } else {
            w.push("WARNING: allow_shared_client_address is set and trusted_client_header is not: behind a proxy or NAT all clients share one address; per-address limits apply to everyone".to_string());
        }
    }
    let need = (config.http_max_connections as u64).saturating_add(FD_MARGIN);
    if let Some(n) = nofile_soft
        && n < need
    {
        w.push(format!(
            "WARNING: open-file limit {n} is below http_max_connections ({}) + {FD_MARGIN}: raise LimitNOFILE (systemd) or ulimit -n to at least {need}",
            config.http_max_connections
        ));
    }
    w
}

/// The soft "Max open files" of this process from `/proc/self/limits` (Linux); `None` if
/// unknown or unlimited.
#[must_use]
pub fn nofile_soft_limit() -> Option<u64> {
    let text = std::fs::read_to_string("/proc/self/limits").ok()?;
    let line = text.lines().find(|l| l.starts_with("Max open files"))?;
    line.trim_start_matches("Max open files").split_whitespace().next()?.parse().ok()
}

/// Open the store, build the state and start the sweep, the API and the relay. The servers stop
/// accepting when `shutdown` changes (Task 9 adds the drain). Must run inside a Tokio runtime.
///
/// # Errors
/// A readable message (no client data) if the config is invalid or a bind or the store fails.
pub async fn start(config: &Config, clock: Arc<dyn Clock>, shutdown: watch::Receiver<bool>) -> Result<Running, String> {
    config.validate().map_err(|e| e.to_string())?;
    check_client_address(config)?;
    for w in startup_warnings(config, nofile_soft_limit()) {
        tracing::warn!("{w}");
    }
    let store = Store::open_configured(&config.store_path, clock.clone(), config).map_err(|e| format!("store: {e}"))?;
    let state = AppState::new(config, clock.clone(), store).map_err(|e| e.to_string())?;
    let mut tasks = JoinSet::new();
    let (st, mut stop_sweep) = (state.clone(), shutdown.clone());
    tasks.spawn(async move {
        tokio::select! {
            () = crate::sweep::run(st) => ("sweep", Err("the sweep stopped".to_string())),
            // The drain: no more sweeping (a dropped sender is not a drain).
            r = stop_sweep.changed() => match r {
                Ok(()) => ("sweep", Ok(())),
                Err(_) => std::future::pending().await,
            },
        }
    });
    let bind: SocketAddr = config.http_bind.parse().map_err(|_| "http bind: not an address".to_string())?;
    let listener = http_listener(bind, config.http_listen_backlog).map_err(|e| format!("http bind: {e}"))?;
    let http_addr = listener.local_addr().map_err(|e| format!("http bind: {e}"))?;
    let app = router(state.clone());
    let opts = HttpOpts::from_config(config);
    let rx = shutdown.clone();
    let (hub, mut closing) = (state.hub(), shutdown.clone());
    tasks.spawn(async move {
        let close = tokio::spawn(async move {
            if closing.changed().await.is_ok() {
                hub.close();
            }
        });
        let r = serve_http(listener, app, opts, rx).await.map_err(|e| e.to_string());
        close.abort();
        ("http", r)
    });
    let relay_shed = Arc::new(Shed::default());
    let mut relay_addr = None;
    if config.relay_enabled {
        let bind: SocketAddr = config.relay_bind.parse().map_err(|_| "relay bind: not an address".to_string())?;
        let sock = relay_socket(bind, config.relay_socket_buffer_bytes).map_err(|e| format!("relay bind: {e}"))?;
        relay_addr = Some(sock.local_addr().map_err(|e| format!("relay bind: {e}"))?);
        let secret = match config.resume_secret_file().map(|p| load_or_create_secret(&p)) {
            Some(Ok(s)) => s,
            // Never fatal, never the secret itself: rooms just do not survive a restart.
            Some(Err(e)) => {
                tracing::warn!("resume secret file unusable ({e}): rooms will not survive a restart");
                random32()
            }
            None => {
                tracing::warn!("no resume secret file: rooms will not survive a restart");
                random32()
            }
        };
        let mut relay = Relay::new(config, &state.finder(), clock.now_ms());
        let check = StoreResume::new(state.store().clone(), config.new_key_wait_s.saturating_mul(1000));
        relay.enable_resume(secret, config.resume_credential_ttl_s.saturating_mul(1000), Arc::new(check));
        let opts = ServeOpts::from_config(config);
        let shed = relay_shed.clone();
        // The relay stops by itself once the announced drain time is over (no early stop).
        let (keep_open, never) = watch::channel(false);
        let ctl = Control { drain: shutdown, stop: never, drain_s: config.drain_s };
        tasks.spawn(async move {
            let r = serve_with(sock, relay, clock, opts, shed, ctl).await.map_err(|e| e.to_string());
            drop(keep_open);
            ("relay", r)
        });
    }
    Ok(Running { http_addr, relay_addr, relay_shed, state, tasks })
}

/// Wait on `tasks`: `Ok` once `shutdown` is set (or every task ended cleanly after it), an error
/// as soon as one task ends, fails or panics before that.
///
/// # Errors
/// Which task ended and why (no client data).
pub async fn supervise(tasks: &mut JoinSet<TaskEnd>, mut shutdown: watch::Receiver<bool>) -> Result<(), String> {
    loop {
        tokio::select! {
            r = tasks.join_next() => match r {
                None => return Ok(()),
                Some(Ok((_, Ok(())))) if *shutdown.borrow() => {}
                Some(Ok((name, Ok(())))) => return Err(format!("{name} stopped")),
                Some(Ok((name, Err(e)))) => return Err(format!("{name}: {e}")),
                Some(Err(e)) if e.is_panic() => return Err("a server task panicked".to_string()),
                Some(Err(_)) => return Err("a server task was cancelled".to_string()),
            },
            c = shutdown.changed() => {
                // Task 9 drains here; for now shutdown simply ends supervision.
                if c.is_err() || *shutdown.borrow() {
                    return Ok(());
                }
            }
        }
    }
}

/// After [`supervise`] returned for a shutdown: wait for every task (the sweep stops at once,
/// the API and the relay drain; at most `drain_s` plus 5 s), then flush the store.
///
/// # Errors
/// The store flush failed, or the drain ran over (no client data).
pub async fn finish(r: &mut Running, drain_s: u64) -> Result<(), String> {
    let limit = std::time::Duration::from_secs(drain_s.saturating_add(5));
    let wait = async { while r.tasks.join_next().await.is_some() {} };
    let drained = tokio::time::timeout(limit, wait).await.is_ok();
    r.tasks.abort_all();
    while r.tasks.join_next().await.is_some() {}
    r.state.store().flush_async().await.map_err(|e| format!("store flush: {e}"))?;
    if drained { Ok(()) } else { Err("the drain ran over its deadline".to_string()) }
}

/// What to do about a SIGTERM or SIGINT.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SignalAction {
    /// The first signal: drain (the shutdown value is now set).
    Drain,
    /// A later signal: exit now, without waiting for the drain.
    ExitNow,
}

/// Turns termination signals into the drain, then an immediate exit.
pub struct Shutdown {
    tx: watch::Sender<bool>,
    seen: u32,
}

impl Shutdown {
    /// A controller and the shutdown value for [`start`] and [`supervise`].
    #[must_use]
    pub fn new() -> (Self, watch::Receiver<bool>) {
        let (tx, rx) = watch::channel(false);
        (Self { tx, seen: 0 }, rx)
    }

    /// A signal came in.
    pub fn on_signal(&mut self) -> SignalAction {
        self.seen = self.seen.saturating_add(1);
        if self.seen == 1 {
            let _ = self.tx.send(true);
            SignalAction::Drain
        } else {
            SignalAction::ExitNow
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn second_signal_exits_immediately() {
        let (mut s, rx) = Shutdown::new();
        assert!(!*rx.borrow());
        assert_eq!(s.on_signal(), SignalAction::Drain);
        assert!(*rx.borrow(), "the first signal starts the drain");
        assert_eq!(s.on_signal(), SignalAction::ExitNow);
        assert_eq!(s.on_signal(), SignalAction::ExitNow);
    }
}
