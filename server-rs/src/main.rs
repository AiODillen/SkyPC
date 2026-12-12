//! `skypc-server` entry point: `skypc-server [--config <file.toml>]`, `--version`, or the local
//! moderation tool `skypc-server [--config <file.toml>] admin <command>` (see `skypc_server::admin`).
#![forbid(unsafe_code)]

use std::process::ExitCode;
use std::sync::Arc;

use skypc_server::run::SignalAction;
use skypc_server::{Config, SystemClock};

/// `[--config <file>] admin <command...>`: the config (default if none) and the admin arguments.
type Loaded = Result<Config, (String, u8)>;

fn admin_args(args: &[String]) -> Option<(Loaded, &[String])> {
    match args {
        [a, rest @ ..] if a == "admin" => Some((Ok(Config::default()), rest)),
        [c, path, a, rest @ ..] if c == "--config" && a == "admin" => {
            let cfg = std::fs::read_to_string(path)
                .map_err(|e| (format!("cannot read {path}: {e}"), 1))
                .and_then(|t| Config::from_toml(&t).map_err(|e| (e.to_string(), 1)));
            Some((cfg, rest))
        }
        _ => None,
    }
}

/// The store file must exist and belong to the user running the tool (a root-owned `-wal` file
/// next to a service user's database would break the server).
fn check_store_file(path: &std::path::Path) -> Result<(), String> {
    let meta = std::fs::metadata(path).map_err(|_| "there is no store file at store_path (run the server once, or fix the config)".to_string())?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt;
        // The effective user is the owner of our own /proc entry.
        if let Ok(me) = std::fs::metadata("/proc/self")
            && me.uid() != meta.uid()
        {
            return Err("the store file belongs to another user: run the admin tool as the user that runs the server".to_string());
        }
    }
    let _ = meta;
    Ok(())
}

/// Run an admin command against the store file of `config`; exit code.
fn admin(config: &Config, args: &[String]) -> ExitCode {
    if config.store_path.as_os_str() == ":memory:" {
        eprintln!("skypc-server: the store is in memory (no store_path configured): nothing to administer");
        return ExitCode::from(1);
    }
    if let Err(msg) = check_store_file(&config.store_path) {
        eprintln!("skypc-server: {msg}");
        return ExitCode::from(1);
    }
    let clock = Arc::new(SystemClock);
    let store = match skypc_server::Store::open_configured(&config.store_path, clock.clone(), config) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("skypc-server: {e}");
            return ExitCode::from(1);
        }
    };
    use skypc_server::Clock as _;
    match skypc_server::admin::run(args, &store, &config.admin_label, clock.now_ms()) {
        Ok(out) => {
            print!("{out}");
            ExitCode::SUCCESS
        }
        Err(msg) => {
            eprintln!("skypc-server: {msg}");
            ExitCode::from(2)
        }
    }
}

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
    if let Some((config, rest)) = admin_args(&args) {
        return match config {
            Ok(c) => admin(&c, rest),
            Err((msg, code)) => {
                eprintln!("skypc-server: {msg}");
                ExitCode::from(code)
            }
        };
    }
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
