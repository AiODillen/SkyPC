//! Application state and the HTTP router.
//!
//! | Route | Auth | Handler |
//! | --- | --- | --- |
//! | `GET /v1/register/challenge` | address buckets | [`crate::register::challenge`] |
//! | `POST /v1/register` | [`Auth::gate_register`] + [`Auth::verify_register`] | [`crate::register::register`] |
//! | `POST /v1/me/rename` | [`require_signed`] | [`crate::register::rename`] |
//! | `DELETE /v1/me` | [`require_signed`] | [`crate::register::delete_me`] |
//! | `POST /v1/reports` | [`require_signed`] | [`crate::moderation::report`] |
//! | `GET /v1/friends`, `GET /v1/friends/requests`, `POST /v1/friends/{request,accept,remove,block,unblock}` | [`require_signed`] | [`crate::friends`] |
//! | `POST /v1/friends/hide` | [`require_signed`] | [`crate::friends::hide`] |
//! | `POST /v1/presence` | [`require_signed`] | [`crate::presence::update`] |
//! | `GET /v1/events` | [`require_signed`] | [`crate::events::poll`] |
//! | `POST/GET /v1/listings`, `DELETE /v1/listings/{id}`, `POST /v1/listings/{id}/{heartbeat,join}`, `POST /v1/joins/{id}/answer`, `POST /v1/rooms`, `POST /v1/rooms/{id}/invite[/accept]` | [`require_signed`] + `X-Skypc-Build` | [`crate::finder`] |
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
use crate::events::{self, Hub};
use crate::finder::{self, Finder, FinderLimits};
use crate::friends::{self, FriendLimits, PresenceView};
use crate::limits::KeyedLimiter;
use crate::presence::{self, Presence};
use crate::register::{self, Registrar};
use crate::store::{Store, StoreLimits};
use crate::tags::NameFilter;

/// Shared state of every handler; cheap to clone.
#[derive(Clone)]
pub struct AppState {
    auth: Arc<Auth>,
    store: Store,
    registrar: Arc<Registrar>,
    names: Arc<NameFilter>,
    presence: Arc<dyn PresenceView>,
    presence_table: Arc<Presence>,
    hub: Arc<Hub>,
    events_wait_max_s: u64,
    new_key_wait_ms: u64,
    friend_limits: Arc<FriendLimits>,
    finder: Finder,
    finder_limits: Arc<FinderLimits>,
    report_limiter: Arc<KeyedLimiter<[u8; 32]>>,
}

impl AppState {
    /// Build the signed-request check (backed by the store's key and ban cache), the registrar
    /// and the name deny list (loaded from `config.name_denylist`). `store` must have been
    /// opened with the same config ([`Store::open_configured`]): its tag limits are compared.
    /// The process start time for the signed-request warm-up is taken from `clock` now.
    ///
    /// # Errors
    /// [`ConfigError`] for an invalid config, a store opened with other tag limits, or an
    /// unreadable deny list.
    pub fn new(config: &Config, clock: Arc<dyn Clock>, store: Store) -> Result<Self, ConfigError> {
        if StoreLimits::from_config(config)? != store.limits() {
            return Err(ConfigError(
                "the store was opened with other tag limits than this config".into(),
            ));
        }
        let names = match &config.name_denylist {
            Some(p) => NameFilter::load(p)?,
            None => NameFilter::default(),
        };
        let cache = store.cache();
        let auth = Auth::new(
            config,
            clock.clone(),
            cache.clone() as Arc<dyn KeyLookup>,
            cache.clone() as Arc<dyn BanCheck>,
        )?;
        let presence_table = Arc::new(Presence::new(config, clock.clone()));
        let hub = Arc::new(Hub::new(
            config,
            clock,
            cache.clone() as Arc<dyn KeyLookup>,
            cache.clone() as Arc<dyn BanCheck>,
        ));
        let finder = Finder::with_registry(
            config,
            hub.clone(),
            cache.clone() as Arc<dyn BanCheck>,
            cache as Arc<dyn KeyLookup>,
        );
        Ok(Self {
            auth: Arc::new(auth),
            store,
            registrar: Arc::new(Registrar::new(config)?),
            names: Arc::new(names),
            presence: presence_table.clone(),
            presence_table,
            hub,
            events_wait_max_s: config.events_wait_max_s,
            new_key_wait_ms: config.new_key_wait_s.saturating_mul(1000),
            friend_limits: Arc::new(FriendLimits::new(config)),
            finder,
            finder_limits: Arc::new(FinderLimits::new(config)),
            report_limiter: Arc::new(KeyedLimiter::new(
                f64::from(config.report_per_min) / 60.0,
                f64::from(config.report_burst),
                1 << 16,
            )),
        })
    }

    /// Use `presence` for friend status (default: the presence table, [`AppState::presence_table`]).
    #[must_use]
    pub fn with_presence(mut self, presence: Arc<dyn PresenceView>) -> Self {
        self.presence = presence;
        self
    }

    /// The presence table, read-only.
    #[must_use]
    pub fn presence(&self) -> &dyn PresenceView {
        &*self.presence
    }

    /// The in-memory presence table (heartbeats and TTL).
    #[must_use]
    pub fn presence_table(&self) -> Arc<Presence> {
        self.presence_table.clone()
    }

    /// The event queues and long-polls.
    #[must_use]
    pub fn hub(&self) -> Arc<Hub> {
        self.hub.clone()
    }

    /// Longest `wait` of `GET /v1/events`, seconds.
    #[must_use]
    pub fn events_wait_max_s(&self) -> u64 {
        self.events_wait_max_s
    }

    /// Age a key needs before its polls may use the reserved share, milliseconds.
    #[must_use]
    pub fn new_key_wait_ms(&self) -> u64 {
        self.new_key_wait_ms
    }

    /// The friend-request buckets.
    #[must_use]
    pub fn friend_limits(&self) -> &FriendLimits {
        &self.friend_limits
    }

    /// The party finder's tables (listings, joins, rooms, tickets).
    #[must_use]
    pub fn finder(&self) -> Finder {
        self.finder.clone()
    }

    /// The finder buckets and build gate.
    #[must_use]
    pub fn finder_limits(&self) -> &FinderLimits {
        &self.finder_limits
    }

    /// The per-key bucket of `POST /v1/reports`.
    #[must_use]
    pub fn report_limiter(&self) -> &KeyedLimiter<[u8; 32]> {
        &self.report_limiter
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

    /// The name deny list.
    #[must_use]
    pub fn name_filter(&self) -> &NameFilter {
        &self.names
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
        .route("/v1/friends", get(friends::list))
        .route("/v1/friends/requests", get(friends::requests))
        .route("/v1/friends/requests/clear", post(friends::clear_requests))
        .route("/v1/friends/request", post(friends::request))
        .route("/v1/friends/accept", post(friends::accept))
        .route("/v1/friends/remove", post(friends::remove))
        .route("/v1/friends/block", post(friends::block))
        .route("/v1/friends/unblock", post(friends::unblock))
        .route("/v1/friends/hide", post(friends::hide))
        .route("/v1/reports", post(crate::moderation::report))
        .route("/v1/presence", post(presence::update))
        .route("/v1/events", get(events::poll))
        .route("/v1/listings", post(finder::publish).get(finder::list))
        .route("/v1/listings/{id}", delete(finder::delete))
        .route("/v1/listings/{id}/heartbeat", post(finder::heartbeat))
        .route("/v1/listings/{id}/join", post(finder::join))
        .route("/v1/joins/{id}/answer", post(finder::answer))
        .route("/v1/rooms", post(finder::create_room))
        .route("/v1/rooms/{id}/invite", post(finder::invite))
        .route("/v1/rooms/{id}/invite/accept", post(finder::accept_invite))
        // Inner layer: runs after the signature check, with the key known.
        .route_layer(from_fn_with_state(state.clone(), mark_used))
        .route_layer(from_fn_with_state(state.auth(), require_signed));
    Router::new()
        .route("/healthz", get(healthz))
        .route("/v1/register/challenge", get(register::challenge))
        .route("/v1/register", post(register::register))
        .merge(signed)
        .with_state(state)
}

/// The first signed request of a key marks its account used (written once, in the background):
/// a never-used account expires after `unused_account_ttl_days` ([`Store::sweep_async`]).
async fn mark_used(
    axum::extract::State(st): axum::extract::State<AppState>,
    req: axum::extract::Request,
    next: axum::middleware::Next,
) -> axum::response::Response {
    if let Some(crate::auth::AuthedKey(key)) =
        req.extensions().get::<crate::auth::AuthedKey>().cloned()
        && st.store.cache().take_unused(&key)
    {
        let store = st.store.clone();
        tokio::spawn(async move { store.mark_used_async(key).await });
    }
    next.run(req).await
}

/// Liveness probe for the supervisor or the reverse proxy: `200 ok`, no state read, no auth, no
/// store access (it says the HTTP side accepts and answers, nothing more).
async fn healthz() -> &'static str {
    "ok\n"
}
