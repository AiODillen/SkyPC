//! Reports and automatic moderation.
//!
//! | Route | Answer |
//! | --- | --- |
//! | `POST /v1/reports {tag \| listing_id, reason}` | `200 {"ok": true}` (signed) |
//!
//! Exactly one of `tag` (`Name#1234`) and `listing_id` (the 32 hex digits of a listing id, for
//! an anonymous host or a listing the reporter saw; the server resolves it to the host key and
//! the listing's preset id, which is stored in the report's `title` column). `reason` is a
//! preset code ([`reason_name`]). There is no free text, no address and no chat content in a
//! report: only the reported key, the reporter's key, the codes and the time (kept
//! `report_retention_days`, 30, also after `DELETE /v1/me` of the reported key; reports a key
//! made go with it). A room member is reported by the tag the relay's PEER message gave; there is
//! no `session_with`.
//!
//! # Generic answers
//!
//! Every well-formed report that is within the caller's limits answers `200 {"ok": true}` and
//! makes exactly one store call that costs the reporter one of its `report_daily_cap` (20) per
//! UTC day, whatever happens to it: stored, an unknown tag or listing, an expired listing, your
//! own tag or listing, a banned target, a repeat, a key too young, a full table. So nothing in
//! the answer (status, body, headers) or in the daily `429` says whether a target exists.
//! `400 invalid` is a malformed body, tag, listing id, reason or both/neither of `tag` and
//! `listing_id`; `429 rate_limited` is the caller's own bucket (`report_per_min`,
//! `report_burst`) or daily cap.
//!
//! # Automatic mute, never a ban
//!
//! Reports never ban. Each stored report has a weight from its reporter's key age when it
//! reported: 0 below `new_key_wait_s` (30 minutes; such a report is **not stored**, it only
//! costs the daily cap), 1 up to 3 days, 2 beyond. A reporter counts once per target per 30
//! days. After each stored report the server sums the weights of that key's reports inside the
//! last `report_window_hours` (72) and after its last moderator action (a ban, an unban or an
//! earlier automatic mute; older reports no longer count), ignoring reporters that are banned
//! now. At `report_mute_threshold` (4 weighted units) the key is **muted**: hidden from public
//! listings for `report_mute_hours` (24); friends-only listings, rooms and everything else are
//! unaffected, and a mute never overrides or shortens a ban. The key is also marked "needs
//! review" for the moderators (`admin list-reports --pending`). At most
//! `report_auto_mute_max_per_day` mutes happen per 24 hours server-wide; past that the key is
//! only marked, one warning line with a counter (no identity) is logged, and
//! `needs_review_count` shows it in `admin show` and `admin list-reports`. Bans are moderator
//! work only. Every decision reads the database (not the 30 s cache), so a ban made by the CLI
//! just now is respected.
use axum::Json;
use axum::body::Bytes;
use axum::extract::State;
use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use rusqlite::{OptionalExtension, params};
use serde::Deserialize;

use crate::auth::{AuthError, AuthedKey, error_response, error_with, hex_array};
use crate::config::Config;
use crate::friends::parse_tag;
use crate::server::AppState;
use crate::store::{Db, MS_PER_DAY, StoreError, blob32, ms_from_sql, ms_to_sql};

/// The preset reasons of a report: `(code, name)`. Code 0 is "none" (rows of old files).
pub const REASONS: [(u8, &str); 5] =
    [(1, "harassment"), (2, "cheating"), (3, "inappropriate_name"), (4, "spam"), (5, "other")];

/// The name of reason `code`, or `None` if it is not a preset.
#[must_use]
pub fn reason_name(code: u8) -> Option<&'static str> {
    REASONS.iter().find(|(c, _)| *c == code).map(|(_, n)| *n)
}

/// The code of a reason given by name or number (admin CLI).
#[must_use]
pub fn reason_code(text: &str) -> Option<u8> {
    REASONS
        .iter()
        .find(|(c, n)| *n == text || c.to_string() == text)
        .map(|(c, _)| *c)
}

/// Reporter keys at least this old weigh 2 (younger ones, past the new-key wait, weigh 1).
const STRONG_AGE_MS: u64 = 3 * MS_PER_DAY;
/// A reporter counts once per target within this time.
const REPEAT_MS: u64 = 30 * MS_PER_DAY;

/// The moderation limits the store enforces (from [`Config`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ModLimits {
    pub(crate) new_key_wait_ms: u64,
    pub(crate) daily_cap: u32,
    pub(crate) rows_max: u32,
    pub(crate) window_ms: u64,
    pub(crate) mute_threshold: u32,
    pub(crate) mute_ms: u64,
    pub(crate) auto_mute_max: u32,
    pub(crate) audit_max: u32,
    pub(crate) audit_retention_ms: u64,
}

impl ModLimits {
    pub(crate) fn from_config(c: &Config) -> Self {
        let hours = |h: u32| u64::from(h).saturating_mul(3_600_000);
        Self {
            new_key_wait_ms: c.new_key_wait_s.saturating_mul(1000),
            daily_cap: c.report_daily_cap,
            rows_max: c.reports_max_rows,
            window_ms: hours(c.report_window_hours),
            mute_threshold: c.report_mute_threshold,
            mute_ms: hours(c.report_mute_hours),
            auto_mute_max: c.report_auto_mute_max_per_day,
            audit_max: c.admin_actions_max,
            audit_retention_ms: u64::from(c.admin_actions_retention_days).saturating_mul(MS_PER_DAY),
        }
    }

    /// The weight of a report by an account created at `created_ms`.
    fn weight(&self, created_ms: u64, now: u64) -> u8 {
        let age = now.saturating_sub(created_ms);
        if age < self.new_key_wait_ms {
            0
        } else if age < STRONG_AGE_MS {
            1
        } else {
            2
        }
    }
}

/// What an automatic action did.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AutoAction {
    /// Hidden from public listings for a while.
    Muted,
}

/// What a report came to.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ReportOutcome {
    /// Nothing was stored (unknown or own tag, a banned key, a repeat, a full table): answered
    /// exactly like a stored report.
    Ignored,
    /// Stored, and maybe it triggered an automatic action.
    Stored(Option<AutoAction>),
    /// The reporter used its `report_daily_cap` for this UTC day.
    Capped,
}

/// Whom a report is about.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ReportTarget {
    /// `name#number`.
    Tag(String, u16),
    /// The host of a listing, resolved by the caller, and the listing's preset id.
    Listing {
        /// The host's key.
        host: [u8; 32],
        /// The listing's preset id.
        preset: u8,
    },
    /// Nothing that exists (an unknown or expired listing): costs the daily cap like the rest.
    Nobody,
}

/// What a sweep removed (for `purge-expired`).
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct Swept {
    /// Reports past their retention.
    pub reports: usize,
    /// Temporary bans that ended.
    pub bans: usize,
    /// Mutes that ended.
    pub mutes: usize,
    /// Audit rows older than their retention.
    pub audit: usize,
}

impl Db {
    /// Reload the banned and muted sets into the cache (after dropping ended ones).
    pub(crate) fn refresh_moderation(&mut self, now: u64) -> Result<(), StoreError> {
        self.expire_moderation(now)?;
        self.reload_moderation()
    }

    fn reload_moderation(&mut self) -> Result<(), StoreError> {
        let dv: i64 = self.conn.pragma_query_value(None, "data_version", |r| r.get(0))?;
        let load = |sql: &str| -> Result<std::collections::HashSet<[u8; 32]>, StoreError> {
            let mut st = self.conn.prepare(sql)?;
            let rows = st.query_map([], |r| r.get::<_, Vec<u8>>(0))?;
            let mut out = std::collections::HashSet::new();
            for k in rows {
                if let Some(k) = blob32(&k?) {
                    out.insert(k);
                }
            }
            Ok(out)
        };
        let banned = load("SELECT key FROM bans")?;
        let muted = load("SELECT key FROM mutes")?;
        self.cache.replace_moderation(banned, muted);
        self.data_version = dv;
        Ok(())
    }

    fn expire_moderation(&self, now: u64) -> Result<(usize, usize), StoreError> {
        let bans = self.conn.execute(
            "DELETE FROM bans WHERE until_ms IS NOT NULL AND until_ms <= ?1",
            [ms_to_sql(now)],
        )?;
        let mutes = self.conn.execute("DELETE FROM mutes WHERE until_ms <= ?1", [ms_to_sql(now)])?;
        Ok((bans, mutes))
    }

    /// Refuse to go on if a newer build upgraded the file under this one.
    pub(crate) fn check_schema(&self) -> Result<(), StoreError> {
        let v: i64 = self.conn.pragma_query_value(None, "user_version", |r| r.get(0))?;
        if v > crate::store::SCHEMA_VERSION { Err(StoreError::Schema(v)) } else { Ok(()) }
    }

    /// The moderation part of the sweep: ended bans and mutes, old audit rows, and a reload of
    /// the cache when something ended or another process (the admin CLI) committed since the
    /// last look (`PRAGMA data_version`, a cheap counter).
    pub(crate) fn sweep_moderation(&mut self, now: u64, swept: &mut Swept) -> Result<(), StoreError> {
        let (bans, mutes) = self.expire_moderation(now)?;
        swept.bans = bans;
        swept.mutes = mutes;
        let cutoff = now.saturating_sub(self.limits.mod_limits.audit_retention_ms);
        swept.audit = self
            .conn
            .execute("DELETE FROM admin_actions WHERE at_ms < ?1", [ms_to_sql(cutoff)])?;
        let dv: i64 = self.conn.pragma_query_value(None, "data_version", |r| r.get(0))?;
        if dv != self.data_version || bans + mutes > 0 {
            self.reload_moderation()?;
        }
        Ok(())
    }

    /// Write one audit row (and trim the table to `admin_actions_max` rows, oldest first).
    /// `detail` holds codes only, never free text from a client.
    pub(crate) fn audit(
        &self,
        action: &str,
        target: &[u8; 32],
        now: u64,
        operator: &str,
        detail: &str,
    ) -> Result<(), StoreError> {
        self.conn.execute(
            "INSERT INTO admin_actions (action, target, at_ms, operator, detail) VALUES (?1, ?2, ?3, ?4, ?5)",
            params![action, target.as_slice(), ms_to_sql(now), operator, detail],
        )?;
        self.conn.execute(
            "DELETE FROM admin_actions WHERE id NOT IN (SELECT id FROM admin_actions ORDER BY id DESC LIMIT ?1)",
            [self.limits.mod_limits.audit_max],
        )?;
        Ok(())
    }

    fn autos_since(&self, since: u64) -> Result<u32, StoreError> {
        Ok(self.count(
            "SELECT COUNT(*) FROM admin_actions WHERE action = 'auto_mute' AND at_ms > ?1",
            [ms_to_sql(since)],
        )?)
    }

    /// A moderator acted on `key` at `now`: earlier reports stop counting, the review mark goes.
    pub(crate) fn touch_state(&self, key: &[u8; 32], now: u64) -> Result<(), StoreError> {
        self.conn.execute(
            "INSERT INTO mod_state (key, last_action_ms, review_ms) VALUES (?1, ?2, NULL) \
             ON CONFLICT (key) DO UPDATE SET last_action_ms = excluded.last_action_ms, review_ms = NULL",
            params![key.as_slice(), ms_to_sql(now)],
        )?;
        Ok(())
    }

    /// Clear the review mark of `key` without anything else (`admin dismiss`).
    pub(crate) fn clear_review(&self, key: &[u8; 32]) -> Result<(), StoreError> {
        self.conn
            .execute("UPDATE mod_state SET review_ms = NULL WHERE key = ?1", [key.as_slice()])?;
        Ok(())
    }

    fn last_action(&self, key: &[u8; 32]) -> Result<u64, StoreError> {
        let v: Option<i64> = self
            .conn
            .query_row("SELECT last_action_ms FROM mod_state WHERE key = ?1", [key.as_slice()], |r| r.get(0))
            .optional()?;
        Ok(v.map_or(0, ms_from_sql))
    }

    /// Keys marked "needs review".
    pub(crate) fn needs_review_count(&self) -> Result<u32, StoreError> {
        Ok(self.count("SELECT COUNT(*) FROM mod_state WHERE review_ms IS NOT NULL", [])?)
    }

    /// When the review mark of `key` was set.
    pub(crate) fn review_since(&self, key: &[u8; 32]) -> Result<Option<u64>, StoreError> {
        let v: Option<Option<i64>> = self
            .conn
            .query_row("SELECT review_ms FROM mod_state WHERE key = ?1", [key.as_slice()], |r| r.get(0))
            .optional()?;
        Ok(v.flatten().map(ms_from_sql))
    }

    /// File a report by `reporter`. See the module docs: one store call, one daily-cap unit,
    /// whatever the target is.
    ///
    /// # Errors
    /// [`StoreError`] (SQLite).
    pub fn report(
        &mut self,
        reporter: [u8; 32],
        target: ReportTarget,
        reason: u8,
        now: u64,
    ) -> Result<ReportOutcome, StoreError> {
        let lim = self.limits.mod_limits;
        let Some(acc) = self.account(&reporter)? else { return Ok(ReportOutcome::Ignored) };
        // The caller's own cap first, and every call costs one unit.
        let day = ms_to_sql(now / MS_PER_DAY);
        let used = self.count(
            "SELECT COALESCE(SUM(n), 0) FROM report_daily WHERE reporter = ?1 AND day = ?2",
            params![reporter.as_slice(), day],
        )?;
        if used >= lim.daily_cap {
            return Ok(ReportOutcome::Capped);
        }
        self.conn.execute(
            "INSERT INTO report_daily (reporter, day, n) VALUES (?1, ?2, 1) \
             ON CONFLICT (reporter, day) DO UPDATE SET n = n + 1",
            params![reporter.as_slice(), day],
        )?;
        let (key, title) = match target {
            ReportTarget::Tag(name, number) => (self.key_of_tag(&name, number)?, String::new()),
            ReportTarget::Listing { host, preset } => (Some(host), preset.to_string()),
            ReportTarget::Nobody => (None, String::new()),
        };
        let Some(t) = key else { return Ok(ReportOutcome::Ignored) };
        // The database's ban state, not the cache (which may be 30 s behind the CLI).
        if t == reporter || self.ban_state(&t, now)?.is_some() {
            return Ok(ReportOutcome::Ignored);
        }
        let weight = lim.weight(acc.created_ms, now);
        let repeat = self.count(
            "SELECT COUNT(*) FROM reports WHERE reporter = ?1 AND reported = ?2 AND created_ms > ?3",
            params![reporter.as_slice(), t.as_slice(), ms_to_sql(now.saturating_sub(REPEAT_MS))],
        )?;
        if weight == 0 || repeat > 0 {
            return Ok(ReportOutcome::Ignored);
        }
        // Full: the oldest go first (only aged reporters ever store, so they can always report).
        let total = self.count("SELECT COUNT(*) FROM reports", [])?;
        if total >= lim.rows_max {
            self.conn.execute(
                "DELETE FROM reports WHERE id IN (SELECT id FROM reports ORDER BY id LIMIT ?1)",
                [total - lim.rows_max + 1],
            )?;
        }
        self.conn.execute(
            "INSERT INTO reports (reported, reporter, title, created_ms, reason, weight) VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
            params![t.as_slice(), reporter.as_slice(), title, ms_to_sql(now), reason, weight],
        )?;
        Ok(ReportOutcome::Stored(self.auto_action(&t, reason, now)?))
    }

    /// The weighted reports about `target` since `since` by reporters that are not banned now.
    pub(crate) fn report_score(&self, target: &[u8; 32], since: u64, now: u64) -> Result<u32, StoreError> {
        Ok(self.count(
            "SELECT COALESCE(SUM(r.weight), 0) FROM reports r WHERE r.reported = ?1 AND r.created_ms > ?2 \
             AND NOT EXISTS (SELECT 1 FROM bans b WHERE b.key = r.reporter AND (b.until_ms IS NULL OR b.until_ms > ?3))",
            params![target.as_slice(), ms_to_sql(since), ms_to_sql(now)],
        )?)
    }

    /// The score that counts now: since the window start or the last moderator action.
    pub(crate) fn live_score(&self, target: &[u8; 32], now: u64) -> Result<u32, StoreError> {
        let since = now.saturating_sub(self.limits.mod_limits.window_ms).max(self.last_action(target)?);
        self.report_score(target, since, now)
    }

    fn mute_active(&self, key: &[u8; 32], now: u64) -> Result<bool, StoreError> {
        Ok(self.count(
            "SELECT COUNT(*) FROM mutes WHERE key = ?1 AND until_ms > ?2",
            params![key.as_slice(), ms_to_sql(now)],
        )? > 0)
    }

    fn auto_action(&mut self, target: &[u8; 32], reason: u8, now: u64) -> Result<Option<AutoAction>, StoreError> {
        let lim = self.limits.mod_limits;
        // A mute never overrides a ban.
        if self.ban_state(target, now)?.is_some() {
            return Ok(None);
        }
        let score = self.live_score(target, now)?;
        if score < lim.mute_threshold {
            return Ok(None);
        }
        let newly = self.review_since(target)?.is_none();
        self.conn.execute(
            "INSERT INTO mod_state (key, last_action_ms, review_ms) VALUES (?1, 0, ?2) \
             ON CONFLICT (key) DO UPDATE SET review_ms = COALESCE(review_ms, excluded.review_ms)",
            params![target.as_slice(), ms_to_sql(now)],
        )?;
        if self.mute_active(target, now)? {
            return Ok(None);
        }
        if self.autos_since(now.saturating_sub(MS_PER_DAY))? >= lim.auto_mute_max {
            if newly {
                tracing::warn!(
                    "moderation: the daily auto-mute ceiling is reached; {} keys need review",
                    self.needs_review_count().unwrap_or(0)
                );
            }
            return Ok(None);
        }
        let tx = self.conn.unchecked_transaction()?;
        tx.execute(
            "INSERT INTO mutes (key, until_ms) VALUES (?1, ?2) \
             ON CONFLICT (key) DO UPDATE SET until_ms = MAX(until_ms, excluded.until_ms)",
            params![target.as_slice(), ms_to_sql(now.saturating_add(lim.mute_ms))],
        )?;
        tx.execute(
            "UPDATE mod_state SET last_action_ms = ?2 WHERE key = ?1",
            params![target.as_slice(), ms_to_sql(now)],
        )?;
        self.audit("auto_mute", target, now, "auto", &format!("reason={reason} score={score}"))?;
        tx.commit()?;
        self.cache.set_muted(*target, true);
        Ok(Some(AutoAction::Muted))
    }

    /// When the ban on `key` ends: `Some(None)` permanent, `Some(Some(ms))` temporary, `None`
    /// not banned (an ended ban counts as none). Reads the database.
    pub(crate) fn ban_state(&self, key: &[u8; 32], now: u64) -> Result<Option<Option<u64>>, StoreError> {
        let row: Option<Option<i64>> = self
            .conn
            .query_row("SELECT until_ms FROM bans WHERE key = ?1", [key.as_slice()], |r| r.get(0))
            .optional()?;
        Ok(match row {
            None => None,
            Some(None) => Some(None),
            Some(Some(u)) => {
                let u = ms_from_sql(u);
                (u > now).then_some(Some(u))
            }
        })
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct ReportBody {
    tag: Option<String>,
    listing_id: Option<String>,
    reason: u8,
}

/// `POST /v1/reports {tag | listing_id, reason}` (signed): see the module docs.
pub async fn report(State(st): State<AppState>, AuthedKey(me): AuthedKey, body: Bytes) -> Response {
    let now = st.auth().now_ms();
    let invalid = || error_with(StatusCode::BAD_REQUEST, "invalid", now);
    let Ok(b) = serde_json::from_slice::<ReportBody>(&body) else { return invalid() };
    if reason_name(b.reason).is_none() {
        return invalid();
    }
    let target = match (b.tag, b.listing_id) {
        (Some(tag), None) => match parse_tag(&tag) {
            Some((name, number)) => ReportTarget::Tag(name.to_string(), number),
            None => return invalid(),
        },
        (None, Some(id)) => match hex_array::<16>(&id) {
            Some(id) => match st.finder().report_target(&id, now) {
                Some((host, preset)) => ReportTarget::Listing { host, preset },
                None => ReportTarget::Nobody,
            },
            None => return invalid(),
        },
        _ => return invalid(),
    };
    if !st.report_limiter().allow(&me, now, 1.0) {
        return error_response(AuthError::Limited, now);
    }
    let reason = b.reason;
    match st.store().call_async(move |db| db.report(me, target, reason, now)).await {
        Ok(Ok(ReportOutcome::Capped)) => error_response(AuthError::Limited, now),
        Ok(Ok(_)) => Json(serde_json::json!({ "ok": true })).into_response(),
        Ok(Err(_)) | Err(_) => error_with(StatusCode::SERVICE_UNAVAILABLE, "unavailable", now),
    }
}
