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

/// As [`run_once`], returning the store's error. The in-memory parts always run.
///
/// # Errors
/// The store sweep still failed after [`STORE_TRIES`] tries; [`StoreError::Schema`] means a newer
/// build changed the file under this one and the server must stop.
pub async fn run_once_checked(state: &AppState) -> Result<(), StoreError> {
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
    // Notices the announce cooldown held back are due now (if the player is still online).
    for key in state.presence_table().take_due_announces(now) {
        crate::presence::announce(state, key, now, true).await;
    }
    result
}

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
    loop {
        tick.tick().await;
        match run_once_checked(&state).await {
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
    }
}
