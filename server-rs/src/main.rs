//! `skypc-server` entry point: `skypc-server [--config <file.toml>]`, or `--version`.
#![forbid(unsafe_code)]

use std::process::ExitCode;
use std::sync::Arc;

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
        // Task 9 connects SIGTERM here: send `true`, announce the drain, wait, then exit.
        let (_shutdown_tx, shutdown_rx) = tokio::sync::watch::channel(false);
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
        match skypc_server::run::supervise(&mut r.tasks, shutdown_rx).await {
            Ok(()) => ExitCode::SUCCESS,
            Err(e) => {
                tracing::error!("stopping: {e}");
                ExitCode::FAILURE
            }
        }
    })
}
