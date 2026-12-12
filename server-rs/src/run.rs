//! Starting the whole server: store, API state, periodic sweep, HTTP API and (if enabled) relay.
use std::net::SocketAddr;
use std::sync::Arc;

use tokio::net::{TcpListener, UdpSocket};
use tokio::sync::watch;
use tokio::task::JoinHandle;

use crate::clock::Clock;
use crate::config::Config;
use crate::http::{HttpOpts, serve_http};
use crate::relay::Relay;
use crate::relay::serve::{Shed, serve};
use crate::server::{AppState, router};
use crate::store::Store;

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
    /// The serving tasks (API, sweep, relay).
    pub tasks: Vec<JoinHandle<()>>,
}

/// Open the store, build the state, start the sweep, bind and serve the API and the relay. The
/// servers stop accepting when `shutdown` changes (Task 9 adds the drain). Must run inside a
/// multi-thread Tokio runtime.
///
/// # Errors
/// A readable message (no client data) if the config is invalid or a bind or the store fails.
pub async fn start(config: &Config, clock: Arc<dyn Clock>, shutdown: watch::Receiver<bool>) -> Result<Running, String> {
    config.validate().map_err(|e| e.to_string())?;
    let store = Store::open_configured(&config.store_path, clock.clone(), config).map_err(|e| format!("store: {e}"))?;
    let state = AppState::new(config, clock.clone(), store).map_err(|e| e.to_string())?;
    let mut tasks = vec![crate::sweep::spawn(state.clone())];
    let listener = TcpListener::bind(&config.http_bind).await.map_err(|e| format!("http bind: {e}"))?;
    let http_addr = listener.local_addr().map_err(|e| format!("http bind: {e}"))?;
    let app = router(state.clone());
    let opts = HttpOpts::from_config(config);
    let rx = shutdown.clone();
    tasks.push(tokio::spawn(async move {
        let _ = serve_http(listener, app, opts, rx).await;
    }));
    let relay_shed = Arc::new(Shed::default());
    let mut relay_addr = None;
    if config.relay_enabled {
        let sock = UdpSocket::bind(&config.relay_bind).await.map_err(|e| format!("relay bind: {e}"))?;
        relay_addr = Some(sock.local_addr().map_err(|e| format!("relay bind: {e}"))?);
        let relay = Relay::new(config, &state.finder(), clock.now_ms());
        let (queue, shed) = (config.relay_queue_len, relay_shed.clone());
        tasks.push(tokio::spawn(async move {
            let _ = serve(sock, relay, clock, queue, shed, shutdown).await;
        }));
    }
    Ok(Running { http_addr, relay_addr, relay_shed, state, tasks })
}
