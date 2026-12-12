//! The periodic sweep: one task that keeps every in-memory map and the store tidy.
use std::time::Duration;

use tokio::task::JoinHandle;

use crate::server::AppState;

/// Seconds between sweeps.
pub const INTERVAL_S: u64 = 30;

/// Sweep the presence table, the event hub, the finder and the store once, now.
pub async fn run_once(state: &AppState) {
    let now = state.auth().now_ms();
    // First: bans made by the admin CLI (another process) and ended ones reach the cache before
    // the finder looks at it.
    // A store failure is retried at the next tick; nothing to tell the client.
    let _ = state.store().sweep_async().await;
    state.presence_table().sweep(now);
    state.hub().sweep(now);
    state.finder().sweep(now);
    // Notices the announce cooldown held back are due now (if the player is still online).
    for key in state.presence_table().take_due_announces(now) {
        crate::presence::announce(state, key, now, true).await;
    }
}

/// Start the sweep task (every [`INTERVAL_S`] seconds). The server binary starts it; tests do
/// not. Must be called inside a Tokio runtime.
pub fn spawn(state: AppState) -> JoinHandle<()> {
    tokio::spawn(run(state))
}

/// The sweep loop (every [`INTERVAL_S`] seconds); never returns.
pub async fn run(state: AppState) {
    let mut tick = tokio::time::interval(Duration::from_secs(INTERVAL_S));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    loop {
        tick.tick().await;
        run_once(&state).await;
    }
}
