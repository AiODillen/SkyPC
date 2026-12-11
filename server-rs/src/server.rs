//! Application state and the HTTP router.
//!
//! | Route | Auth | Handler |
//! | --- | --- | --- |
//! | `GET /v1/register/challenge` | address buckets | [`crate::register::challenge`] |
//! | `POST /v1/register` | [`Auth::gate_register`] + [`Auth::verify_register`] | [`crate::register::register`] |
//! | `POST /v1/me/rename` | [`require_signed`] | [`crate::register::rename`] |
//! | `DELETE /v1/me` | [`require_signed`] | [`crate::register::delete_me`] |
//!
//! Serve with `into_make_service_with_connect_info::<SocketAddr>()`: every route needs the peer
//! address and fails closed (`429`) without it.
use std::sync::Arc;

use axum::Router;
use axum::extract::FromRef;
use axum::middleware::from_fn_with_state;
use axum::routing::{delete, get, post};

use crate::auth::{Auth, BanCheck, KeyLookup, require_signed};
use crate::clock::Clock;
use crate::config::{Config, ConfigError};
use crate::register::{self, Registrar};
use crate::store::Store;

/// Shared state of every handler; cheap to clone.
#[derive(Clone)]
pub struct AppState {
    auth: Arc<Auth>,
    store: Store,
    registrar: Arc<Registrar>,
}

impl AppState {
    /// Build the signed-request check (backed by the store's key and ban cache) and the
    /// registrar. Open `store` with the same config ([`Store::open_with`]). The process start
    /// time for the signed-request warm-up is taken from `clock` now.
    ///
    /// # Errors
    /// [`ConfigError`] for an invalid config.
    pub fn new(config: &Config, clock: Arc<dyn Clock>, store: Store) -> Result<Self, ConfigError> {
        let cache = store.cache();
        let auth = Auth::new(
            config,
            clock,
            cache.clone() as Arc<dyn KeyLookup>,
            cache as Arc<dyn BanCheck>,
        )?;
        Ok(Self {
            auth: Arc::new(auth),
            store,
            registrar: Arc::new(Registrar::new(config)?),
        })
    }

    /// The signed-request check.
    #[must_use]
    pub fn auth(&self) -> Arc<Auth> {
        self.auth.clone()
    }

    /// The store.
    #[must_use]
    pub fn store(&self) -> &Store {
        &self.store
    }

    /// The registration challenge and difficulty state.
    #[must_use]
    pub fn registrar(&self) -> Arc<Registrar> {
        self.registrar.clone()
    }
}

impl FromRef<AppState> for Arc<Auth> {
    fn from_ref(s: &AppState) -> Self {
        s.auth.clone()
    }
}

/// The API router.
pub fn router(state: AppState) -> Router {
    let signed = Router::new()
        .route("/v1/me/rename", post(register::rename))
        .route("/v1/me", delete(register::delete_me))
        .route_layer(from_fn_with_state(state.auth(), require_signed));
    Router::new()
        .route("/v1/register/challenge", get(register::challenge))
        .route("/v1/register", post(register::register))
        .merge(signed)
        .with_state(state)
}
