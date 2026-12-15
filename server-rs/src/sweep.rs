//! The periodic sweep: one task that keeps every in-memory map and the store tidy.
use std::time::Duration;

use tokio::task::JoinHandle;

use crate::server::AppState;
use crate::store::StoreError;

/// Seconds between sweeps.
pub const INTERVAL_S: u64 = 30;

/// Times a failed store sweep is tried within one tick.
const STORE_TRIES: u32 = 3;

/// Sweep the presence table, the event hub, the finder and the store once, now. A store failure
/// is logged (no identities) and tried again at the next tick; see [`run_once_checked`].
pub async fn run_once(state: &AppState) {
    if let Err(e) = run_once_checked(state).await {
        tracing::warn!("sweep: {e}");
    }
}

/// As [`run_once`], returning the store's error. The in-memory parts always run, then the
/// held-back "came online" notices that are due.
///
/// # Errors
/// The store sweep still failed after [`STORE_TRIES`] tries; [`StoreError::Schema`] means a newer
/// build changed the file under this one and the server must stop.
pub async fn run_once_checked(state: &AppState) -> Result<(), StoreError> {
    let r = sweep_tables(state).await;
    send_due_announces(state, state.auth().now_ms()).await;
    r
}

/// The store sweep (through the writer's priority lane: CLI bans and unbans, expiry) and the
/// in-memory tables. The due announces are not part of it ([`send_due_announces`]), so they can
/// never delay the next moderation refresh.
///
/// # Errors
/// As [`run_once_checked`].
pub async fn sweep_tables(state: &AppState) -> Result<(), StoreError> {
    let now = state.auth().now_ms();
    // First: bans made by the admin CLI (another process) and ended ones reach the cache before
    // the finder looks at it.
    let mut result = Ok(());
    for attempt in 1..=STORE_TRIES {
        result = state.store().sweep_async().await;
        match &result {
            Ok(()) | Err(StoreError::Schema(_)) => break,
            Err(e) => {
                tracing::warn!("store sweep failed (try {attempt} of {STORE_TRIES}): {e}");
                tokio::time::sleep(Duration::from_millis(200)).await;
            }
        }
    }
    state.presence_table().sweep(now);
    state.hub().sweep(now);
    state.finder().sweep(now);
    result
}

/// Send the "came online" notices the announce cooldown held back that are due at `now` (if the
/// player is still online). Each needs a store read; the sweep loop runs this in its own task.
pub async fn send_due_announces(state: &AppState, now: u64) {
    for key in state.presence_table().take_due_announces(now) {
        crate::presence::announce(state, key, now, true).await;
    }
}

/// The status line the sweep logs every [`STATUS_EVERY_TICKS`] ticks (about 60 s; target
/// `skypc::status`): gauges and counters only, never an address, key or tag.
/// `sweep_failures` is the number of store sweeps that failed in a row.
#[must_use]
pub fn status_line(state: &AppState, sweep_failures: u32) -> String {
    let cache = state.store().cache();
    let presence = state.presence_table();
    let hub = state.hub();
    format!(
        "keys {} of {} (never used {}, expired {}), sweep_failures {}, proxy_no_header {}, presence {}, deferred_dropped {}, events_queued {}, waiters {}, dropped_notices {}, listings {}, rooms {}",
        cache.key_count(),
        state.store().limits().keys_max(),
        cache.unused_count(),
        cache.expired_unused(),
        sweep_failures,
        state.auth().proxy_without_header(),
        presence.len(),
        presence.deferred_dropped(),
        hub.total_queued(),
        hub.waiters(),
        hub.dropped_notices(),
        state.finder().listing_count(),
        state.finder().rooms().len(),
    )
}

/// The status line is logged every this many sweep ticks (2 x 30 s).
pub const STATUS_EVERY_TICKS: u32 = 2;

/// Start the sweep task (every [`INTERVAL_S`] seconds). The server binary starts it; tests do
/// not. Must be called inside a Tokio runtime.
pub fn spawn(state: AppState) -> JoinHandle<()> {
    tokio::spawn(run(state))
}

/// The sweep loop (every [`INTERVAL_S`] seconds). It returns only when the store file got a
/// newer schema than this build knows: the supervisor then ends the process (non-zero).
pub async fn run(state: AppState) {
    let mut tick = tokio::time::interval(Duration::from_secs(INTERVAL_S));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    let mut failures = 0u32;
    let mut ticks = 0u32;
    let mut announces: Option<JoinHandle<()>> = None;
    loop {
        tick.tick().await;
        match sweep_tables(&state).await {
            Ok(()) => failures = 0,
            Err(e @ StoreError::Schema(_)) => {
                tracing::error!("sweep: {e}; stopping");
                return;
            }
            Err(_) => {
                failures = failures.saturating_add(1);
                tracing::warn!("sweep: the store sweep failed {failures} ticks in a row");
            }
        }
        // Due announces in their own task, one batch at a time: slow store reads there never
        // hold up the next tick (and with it the moderation refresh).
        if announces.as_ref().is_none_or(JoinHandle::is_finished) {
            let st = state.clone();
            let now = state.auth().now_ms();
            announces = Some(tokio::spawn(
                async move { send_due_announces(&st, now).await },
            ));
        }
        ticks = ticks.wrapping_add(1);
        if ticks.is_multiple_of(STATUS_EVERY_TICKS) {
            tracing::info!(target: "skypc::status", "{}", status_line(&state, failures));
        }
    }
}
