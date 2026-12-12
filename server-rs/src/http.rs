//! Serving the API over plain HTTP/1.1 (TLS ends at the reverse proxy in front).
//!
//! - Every connection gets the peer address as `ConnectInfo<SocketAddr>` (through
//!   `into_make_service_with_connect_info::<SocketAddr>()`); every route fails closed without it.
//! - Slow requests: the headers must arrive within `http_header_timeout_s`, and a request must be
//!   answered within `http_request_timeout_s` (`408 {"error":"timeout"}`). `GET /v1/events` (a
//!   long-poll holding up to `events_wait_max_s`) is exempt from the latter and gets
//!   `events_wait_max_s + 10` s instead.
//! - At most `http_max_connections` connections; more are closed at accept.
//! - Drain (SIGTERM): when the [`watch`] value changes, accepting stops, open connections finish
//!   their current request and close (idle keep-alive connections at once), and [`serve_http`]
//!   returns when all are done or after `drain_s` (20 s), whichever is first; what is still open
//!   then is cut. The event hub answers waiting long-polls with `[]` at the same moment
//!   ([`crate::events::Hub::close`]), so they do not hold the drain.
use std::net::SocketAddr;
use std::sync::Arc;
use std::time::Duration;

use axum::Router;
use axum::extract::{Request, State};
use axum::http::StatusCode;
use axum::middleware::{Next, from_fn_with_state};
use axum::response::{IntoResponse, Response};
use hyper_util::rt::{TokioExecutor, TokioIo, TokioTimer};
use hyper_util::server::conn::auto::Builder;
use hyper_util::service::TowerToHyperService;
use tokio::net::TcpListener;
use tokio::sync::{Semaphore, watch};
use tower_service::Service;

use crate::config::Config;

/// The long-poll route exempt from the request timeout.
pub const EVENTS_PATH: &str = "/v1/events";

/// Timeouts and the connection cap.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct HttpOpts {
    /// Time to receive a request's headers.
    pub header_timeout: Duration,
    /// Time to answer a request.
    pub request_timeout: Duration,
    /// Time to answer `GET /v1/events`.
    pub events_timeout: Duration,
    /// Connections held at once.
    pub max_connections: usize,
    /// Longest drain after shutdown.
    pub drain: Duration,
}

impl HttpOpts {
    /// The values of `c`.
    #[must_use]
    pub fn from_config(c: &Config) -> Self {
        Self {
            header_timeout: Duration::from_secs(c.http_header_timeout_s),
            request_timeout: Duration::from_secs(c.http_request_timeout_s),
            events_timeout: Duration::from_secs(c.events_wait_max_s.saturating_add(10)),
            max_connections: c.http_max_connections.max(1),
            drain: Duration::from_secs(c.drain_s),
        }
    }
}

async fn time_limit(State(o): State<HttpOpts>, req: Request, next: Next) -> Response {
    let limit = if req.uri().path() == EVENTS_PATH { o.events_timeout } else { o.request_timeout };
    match tokio::time::timeout(limit, next.run(req)).await {
        Ok(r) => r,
        Err(_) => (StatusCode::REQUEST_TIMEOUT, axum::Json(serde_json::json!({ "error": "timeout" }))).into_response(),
    }
}

/// `app` with the request time limits of `opts`.
pub fn with_timeouts(app: Router, opts: HttpOpts) -> Router {
    app.layer(from_fn_with_state(opts, time_limit))
}

/// Serve `app` on `listener` until `shutdown` changes (or its sender is dropped), then drain:
/// in-flight requests finish within `opts.drain`.
///
/// # Errors
/// None today: accept errors (for example out of file descriptors) are waited out.
pub async fn serve_http(
    listener: TcpListener,
    app: Router,
    opts: HttpOpts,
    mut shutdown: watch::Receiver<bool>,
) -> std::io::Result<()> {
    let mut make = with_timeouts(app, opts).into_make_service_with_connect_info::<SocketAddr>();
    let permits = Arc::new(Semaphore::new(opts.max_connections));
    let mut conns = tokio::task::JoinSet::new();
    loop {
        // Reap finished connections so the set stays as small as the open ones.
        while conns.try_join_next().is_some() {}
        let (stream, addr) = tokio::select! {
            r = listener.accept() => match r {
                Ok(x) => x,
                Err(_) => {
                    tokio::time::sleep(Duration::from_millis(50)).await;
                    continue;
                }
            },
            _ = shutdown.changed() => break,
        };
        let Ok(permit) = permits.clone().try_acquire_owned() else {
            drop(stream);
            continue;
        };
        let Ok(svc) = make.call(addr).await;
        let svc = TowerToHyperService::new(svc);
        let mut stop = shutdown.clone();
        conns.spawn(async move {
            let _permit = permit;
            // HTTP/1.1 only: no h2c upgrade or prior-knowledge HTTP/2.
            let mut b = Builder::new(TokioExecutor::new()).http1_only();
            b.http1().timer(TokioTimer::new()).header_read_timeout(opts.header_timeout);
            let conn = b.serve_connection(TokioIo::new(stream), svc);
            let mut conn = std::pin::pin!(conn);
            tokio::select! {
                _ = conn.as_mut() => {}
                _ = stop.changed() => {
                    conn.as_mut().graceful_shutdown();
                    let _ = conn.await;
                }
            }
        });
    }
    // The drain: every connection got the signal; wait for them up to the deadline.
    let all = async { while conns.join_next().await.is_some() {} };
    if tokio::time::timeout(opts.drain, all).await.is_err() {
        conns.abort_all();
    }
    Ok(())
}
