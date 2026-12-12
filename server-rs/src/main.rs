//! `skypc-server` entry point: `skypc-server [--config <file.toml>]`, or `--version`.
#![forbid(unsafe_code)]

use std::process::ExitCode;
use std::sync::Arc;

use skypc_server::run::SignalAction;
use skypc_server::{Config, SystemClock};

fn load(args: &[String]) -> Result<Option<Config>, (String, u8)> {
    match args {
        [] => Ok(Some(Config::default())),
        [v] if v == "--version" || v == "-V" => Ok(None),
        [c, path] if c == "--config" => {
            let text = std::fs::read_to_string(path).map_err(|e| (format!("cannot read {path}: {e}"), 1))?;
            Config::from_toml(&text).map(Some).map_err(|e| (e.to_string(), 1))
        }
        [other, ..] => Err((format!("unknown argument '{other}' (usage: skypc-server [--config <file>])"), 2)),
    }
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let config = match load(&args) {
        Ok(Some(c)) => c,
        Ok(None) => {
            println!("{}", skypc_server::version_line());
            return ExitCode::SUCCESS;
        }
        Err((msg, code)) => {
            eprintln!("skypc-server: {msg}");
            return ExitCode::from(code);
        }
    };
    skypc_server::logging::init_stderr();
    let rt = match tokio::runtime::Builder::new_multi_thread().enable_all().build() {
        Ok(rt) => rt,
        Err(e) => {
            tracing::error!("runtime: {e}");
            return ExitCode::FAILURE;
        }
    };
    rt.block_on(async move {
        let (mut ctl, shutdown_rx) = skypc_server::run::Shutdown::new();
        // SIGTERM or SIGINT: drain; a second one exits at once. Installed before the start, so a
        // signal during the start is not the default (an abrupt exit).
        let mut sigs = match Signals::new() {
            Ok(s) => s,
            Err(e) => {
                tracing::error!("signal handlers: {e}");
                return ExitCode::FAILURE;
            }
        };
        let mut r = match skypc_server::run::start(&config, Arc::new(SystemClock), shutdown_rx.clone()).await {
            Ok(r) => r,
            Err(e) => {
                tracing::error!("start: {e}");
                return ExitCode::FAILURE;
            }
        };
        // Only the server's own addresses are logged, never a client's.
        match r.relay_addr {
            Some(u) => tracing::info!("API on http://{}, relay on udp {u}", r.http_addr),
            None => tracing::info!("API on http://{} (relay off)", r.http_addr),
        }
        let signals = tokio::spawn(async move {
            while sigs.next().await {
                match ctl.on_signal() {
                    SignalAction::Drain => tracing::info!("draining (a second signal exits at once)"),
                    SignalAction::ExitNow => {
                        tracing::warn!("second signal: exiting without the drain");
                        std::process::exit(1);
                    }
                }
            }
        });
        let code = match skypc_server::run::supervise(&mut r.tasks, shutdown_rx).await {
            Ok(()) => match skypc_server::run::finish(&mut r, config.drain_s).await {
                Ok(()) => ExitCode::SUCCESS,
                Err(e) => {
                    tracing::error!("drain: {e}");
                    ExitCode::FAILURE
                }
            },
            Err(e) => {
                tracing::error!("stopping: {e}");
                ExitCode::FAILURE
            }
        };
        signals.abort();
        code
    })
}

/// SIGTERM and SIGINT (Ctrl-C elsewhere), installed once.
struct Signals {
    #[cfg(unix)]
    term: tokio::signal::unix::Signal,
    #[cfg(unix)]
    int: tokio::signal::unix::Signal,
}

impl Signals {
    #[cfg(unix)]
    fn new() -> std::io::Result<Self> {
        use tokio::signal::unix::{SignalKind, signal};
        Ok(Self { term: signal(SignalKind::terminate())?, int: signal(SignalKind::interrupt())? })
    }

    #[cfg(not(unix))]
    fn new() -> std::io::Result<Self> {
        Ok(Self {})
    }

    /// The next signal; false when no more can come.
    #[cfg(unix)]
    async fn next(&mut self) -> bool {
        tokio::select! {
            r = self.term.recv() => r.is_some(),
            r = self.int.recv() => r.is_some(),
        }
    }

    #[cfg(not(unix))]
    async fn next(&mut self) -> bool {
        tokio::signal::ctrl_c().await.is_ok()
    }
}
