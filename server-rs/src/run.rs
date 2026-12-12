//! Starting and supervising the whole server: store, API state, periodic sweep, HTTP API and
//! (if enabled) relay. Every long-running part is a task in one [`JoinSet`]; [`supervise`]
//! returns an error as soon as one ends or panics outside a shutdown, and the binary exits
//! non-zero (the restart policy brings it back).
use std::net::SocketAddr;
use std::sync::Arc;
use std::time::Duration;

use socket2::{Domain, Protocol, Socket, Type};
use tokio::net::{TcpListener, UdpSocket};
use tokio::sync::watch;
use tokio::task::JoinSet;

use crate::clock::Clock;
use crate::config::Config;
use crate::http::{HttpOpts, serve_http};
use crate::relay::Relay;
use crate::relay::serve::{ServeOpts, Shed, serve};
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

/// Open the store, build the state and start the sweep, the API and the relay. The servers stop
/// accepting when `shutdown` changes (Task 9 adds the drain). Must run inside a Tokio runtime.
///
/// # Errors
/// A readable message (no client data) if the config is invalid or a bind or the store fails.
pub async fn start(config: &Config, clock: Arc<dyn Clock>, shutdown: watch::Receiver<bool>) -> Result<Running, String> {
    config.validate().map_err(|e| e.to_string())?;
    let store = Store::open_configured(&config.store_path, clock.clone(), config).map_err(|e| format!("store: {e}"))?;
    let state = AppState::new(config, clock.clone(), store).map_err(|e| e.to_string())?;
    let mut tasks = JoinSet::new();
    let st = state.clone();
    tasks.spawn(async move {
        crate::sweep::run(st).await;
        ("sweep", Err("the sweep stopped".to_string()))
    });
    let listener = TcpListener::bind(&config.http_bind).await.map_err(|e| format!("http bind: {e}"))?;
    let http_addr = listener.local_addr().map_err(|e| format!("http bind: {e}"))?;
    let app = router(state.clone());
    let opts = HttpOpts::from_config(config);
    let rx = shutdown.clone();
    tasks.spawn(async move { ("http", serve_http(listener, app, opts, rx).await.map_err(|e| e.to_string())) });
    let relay_shed = Arc::new(Shed::default());
    let mut relay_addr = None;
    if config.relay_enabled {
        let bind: SocketAddr = config.relay_bind.parse().map_err(|_| "relay bind: not an address".to_string())?;
        let sock = relay_socket(bind, config.relay_socket_buffer_bytes).map_err(|e| format!("relay bind: {e}"))?;
        relay_addr = Some(sock.local_addr().map_err(|e| format!("relay bind: {e}"))?);
        let relay = Relay::new(config, &state.finder(), clock.now_ms());
        let opts = ServeOpts { queue: config.relay_queue_len, log_every: Duration::from_secs(config.relay_log_every_s) };
        let shed = relay_shed.clone();
        tasks.spawn(async move {
            ("relay", serve(sock, relay, clock, opts, shed, shutdown).await.map_err(|e| e.to_string()))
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
