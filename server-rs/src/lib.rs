//! SkyPC online server library.
#![forbid(unsafe_code)]

pub mod admin;
pub mod auth;
pub mod clock;
pub mod config;
pub mod events;
pub mod finder;
pub mod friends;
pub mod http;
pub mod limits;
pub mod logging;
pub mod moderation;
pub mod presence;
pub mod register;
pub mod relay;
pub mod run;
pub mod server;
pub mod store;
pub mod sweep;
pub mod tags;

pub use auth::{
    AddrGate, Auth, AuthError, AuthedKey, BanCheck, KeyLookup, KeyProven, MemoryKeys, NoBans, NonceWindow,
    RegisterGate, canonical, key_id, require_signed, verify_with_key,
};
pub use clock::{Clock, SystemClock, TestClock};
pub use config::{Config, ConfigError};
pub use limits::{KeyedLimiter, TokenBucket};
pub use server::{AppState, router};
pub use store::{Store, StoreError};
pub use tags::{NameError, NameFilter, Region, Tag, TagError, normalise_name};

/// Program name as printed by `--version`.
pub const NAME: &str = "skypc-server";

/// Crate version from `Cargo.toml`.
pub const VERSION: &str = env!("CARGO_PKG_VERSION");

/// The `--version` line: `skypc-server 0.1.0`.
#[must_use]
pub fn version_line() -> String {
    format!("{NAME} {VERSION}")
}
