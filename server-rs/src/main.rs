//! `skypc-server` entry point.
#![forbid(unsafe_code)]

use std::process::ExitCode;

fn main() -> ExitCode {
    let mut args = std::env::args().skip(1);
    match args.next().as_deref() {
        Some("--version" | "-V") => {
            println!("{}", skypc_server::version_line());
            ExitCode::SUCCESS
        }
        Some(other) => {
            eprintln!("skypc-server: unknown argument '{other}'");
            ExitCode::from(2)
        }
        None => {
            eprintln!("usage: skypc-server --version");
            ExitCode::from(2)
        }
    }
}
