//! Reports and automatic moderation.
//!
//! | Route | Answer |
//! | --- | --- |
//! | `POST /v1/reports {tag, reason}` | `200 {"ok": true}` (signed) |
//!
//! `reason` is a preset code ([`reason_name`]); there is no free text, no address and no chat
//! content in a report: only the reported key, the reporter's key, the code and the time (kept
//! `report_retention_days`, 30, also after `DELETE /v1/me` of the reported key; reports a key
//! made go with it).
//!
//! # Generic answers
//!
//! Every well-formed report answers `200 {"ok": true}`: one that was stored, a repeat of the
//! same reporter about the same key within 24 hours, one about an unknown tag, about your own
//! tag, about a banned key, and one that arrives when the report table is full. Nothing in the
//! answer says whether a tag exists. `400 invalid` is a malformed body, tag or reason;
//! `429 rate_limited` is the caller's own bucket (`report_per_min`, `report_burst`) or daily
//! cap (`report_daily_cap`), checked before the tag is looked at.
//!
//! # Automatic actions
//!
//! After each stored report the server counts the **distinct aged reporters** of that key in
//! the last `report_window_hours` (72): a reporter counts only if its account was at least
//! `new_key_wait_s` (30 minutes) old when it reported (reports from fresh keys are stored, for
//! the moderator, and count 0). At `report_mute_threshold` (3) the key is hidden from public
//! listings for `report_mute_hours`; at `report_ban_threshold` (8) it is banned for
//! `report_ban_hours`. The ceiling: at most `report_auto_ban_max_per_day` (3) automatic bans and
//! `report_auto_mute_max_per_day` (20) automatic mutes per 24 hours for the whole server
//! (counted from the audit table), so a crowd of aged keys cannot empty the server; past the
//! ban ceiling the key is muted instead. Reports counted for an automatic ban or mute are not
//! counted again for the next one. No address is looked at.
use axum::Json;
use axum::body::Bytes;
use axum::extract::State;
use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use rusqlite::{OptionalExtension, params};
use serde::Deserialize;

use crate::auth::{AuthError, AuthedKey, BanCheck, error_response, error_with};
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

/// The moderation limits the store enforces (from [`Config`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ModLimits {
    pub(crate) new_key_wait_ms: u64,
    pub(crate) daily_cap: u32,
    pub(crate) rows_max: u32,
    pub(crate) window_ms: u64,
    pub(crate) mute_threshold: u32,
    pub(crate) ban_threshold: u32,
    pub(crate) mute_ms: u64,
    pub(crate) ban_ms: u64,
    pub(crate) auto_ban_max: u32,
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
            ban_threshold: c.report_ban_threshold,
            mute_ms: hours(c.report_mute_hours),
            ban_ms: hours(c.report_ban_hours),
            auto_ban_max: c.report_auto_ban_max_per_day,
            auto_mute_max: c.report_auto_mute_max_per_day,
            audit_max: c.admin_actions_max,
            audit_retention_ms: u64::from(c.admin_actions_retention_days).saturating_mul(MS_PER_DAY),
        }
    }
}

/// What an automatic action did.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AutoAction {
    /// Hidden from public listings.
    Muted,
    /// Banned for a while.
    Banned,
}

/// What a report came to.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ReportOutcome {
    /// Nothing was stored (unknown or own tag, a banned key, a repeat, a full table): answered
    /// exactly like a stored report.
    Ignored,
    /// Stored, and maybe it triggered an automatic action.
    Stored(Option<AutoAction>),
    /// The reporter filed `report_daily_cap` reports in the last 24 hours.
    Capped,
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
    /// Drop bans and mutes that ended and reload both sets into the cache.
    pub(crate) fn refresh_moderation(&mut self, now: u64) -> Result<(), StoreError> {
        self.expire_moderation(now)?;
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

    /// The moderation part of the sweep: ended bans and mutes, old audit rows, then the reload.
    pub(crate) fn sweep_moderation(&mut self, now: u64, swept: &mut Swept) -> Result<(), StoreError> {
        let (bans, mutes) = self.expire_moderation(now)?;
        swept.bans = bans;
        swept.mutes = mutes;
        let cutoff = now.saturating_sub(self.limits.mod_limits.audit_retention_ms);
        swept.audit = self
            .conn
            .execute("DELETE FROM admin_actions WHERE at_ms < ?1", [ms_to_sql(cutoff)])?;
        self.refresh_moderation(now)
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

    fn autos_since(&self, action: &str, since: u64) -> Result<u32, StoreError> {
        Ok(self.count(
            "SELECT COUNT(*) FROM admin_actions WHERE action = ?1 AND at_ms > ?2",
            params![action, ms_to_sql(since)],
        )?)
    }

    /// File a report by `reporter` about the tag `name#number`. See the module docs.
    ///
    /// # Errors
    /// [`StoreError`] (SQLite).
    pub fn report(
        &mut self,
        reporter: [u8; 32],
        name: &str,
        number: u16,
        reason: u8,
        now: u64,
    ) -> Result<ReportOutcome, StoreError> {
        let lim = self.limits.mod_limits;
        if self.account(&reporter)?.is_none() {
            return Ok(ReportOutcome::Ignored);
        }
        let day_ago = ms_to_sql(now.saturating_sub(MS_PER_DAY));
        // The caller's own cap first: it must not depend on the target.
        let filed = self.count(
            "SELECT COUNT(*) FROM reports WHERE reporter = ?1 AND created_ms > ?2",
            params![reporter.as_slice(), day_ago],
        )?;
        if filed >= lim.daily_cap {
            return Ok(ReportOutcome::Capped);
        }
        let Some(target) = self.key_of_tag(name, number)? else { return Ok(ReportOutcome::Ignored) };
        if target == reporter || self.cache.banned(&target) {
            return Ok(ReportOutcome::Ignored);
        }
        let repeat = self.count(
            "SELECT COUNT(*) FROM reports WHERE reporter = ?1 AND reported = ?2 AND created_ms > ?3",
            params![reporter.as_slice(), target.as_slice(), day_ago],
        )?;
        let total = self.count("SELECT COUNT(*) FROM reports", [])?;
        if repeat > 0 || total >= lim.rows_max {
            return Ok(ReportOutcome::Ignored);
        }
        self.conn.execute(
            "INSERT INTO reports (reported, reporter, title, created_ms, reason) VALUES (?1, ?2, '', ?3, ?4)",
            params![target.as_slice(), reporter.as_slice(), ms_to_sql(now), reason],
        )?;
        Ok(ReportOutcome::Stored(self.auto_action(&target, reason, now)?))
    }

    /// Distinct reporters of `target` since `since` whose key was aged when it reported.
    pub(crate) fn aged_reporters(&self, target: &[u8; 32], since: u64) -> Result<u32, StoreError> {
        Ok(self.count(
            "SELECT COUNT(DISTINCT r.reporter) FROM reports r JOIN accounts a ON a.key = r.reporter \
             WHERE r.reported = ?1 AND r.created_ms > ?2 AND a.created_ms + ?3 <= r.created_ms",
            params![
                target.as_slice(),
                ms_to_sql(since),
                ms_to_sql(self.limits.mod_limits.new_key_wait_ms)
            ],
        )?)
    }

    fn last_action(&self, target: &[u8; 32], actions: &str) -> Result<u64, StoreError> {
        let v: i64 = self.conn.query_row(
            &format!("SELECT COALESCE(MAX(at_ms), 0) FROM admin_actions WHERE target = ?1 AND action IN ({actions})"),
            [target.as_slice()],
            |r| r.get(0),
        )?;
        Ok(ms_from_sql(v))
    }

    fn auto_action(&mut self, target: &[u8; 32], reason: u8, now: u64) -> Result<Option<AutoAction>, StoreError> {
        let lim = self.limits.mod_limits;
        let window_start = now.saturating_sub(lim.window_ms);
        let day_ago = now.saturating_sub(MS_PER_DAY);
        let for_ban = window_start.max(self.last_action(target, "'auto_ban'")?);
        if self.aged_reporters(target, for_ban)? >= lim.ban_threshold
            && self.autos_since("auto_ban", day_ago)? < lim.auto_ban_max
        {
            self.set_ban_until(*target, true, now, Some(now.saturating_add(lim.ban_ms)), reason)?;
            self.audit("auto_ban", target, now, "auto", &format!("reason={reason}"))?;
            return Ok(Some(AutoAction::Banned));
        }
        let for_mute = window_start.max(self.last_action(target, "'auto_ban','auto_mute'")?);
        if !self.cache.muted(target)
            && self.aged_reporters(target, for_mute)? >= lim.mute_threshold
            && self.autos_since("auto_mute", day_ago)? < lim.auto_mute_max
        {
            self.conn.execute(
                "INSERT OR REPLACE INTO mutes (key, until_ms) VALUES (?1, ?2)",
                params![target.as_slice(), ms_to_sql(now.saturating_add(lim.mute_ms))],
            )?;
            self.cache.set_muted(*target, true);
            self.audit("auto_mute", target, now, "auto", &format!("reason={reason}"))?;
            return Ok(Some(AutoAction::Muted));
        }
        Ok(None)
    }

    /// When the ban on `key` ends: `Some(None)` permanent, `Some(Some(ms))` temporary, `None`
    /// not banned (an ended ban counts as none).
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
    tag: String,
    reason: u8,
}

/// `POST /v1/reports {tag, reason}` (signed): see the module docs.
pub async fn report(State(st): State<AppState>, AuthedKey(me): AuthedKey, body: Bytes) -> Response {
    let now = st.auth().now_ms();
    let invalid = || error_with(StatusCode::BAD_REQUEST, "invalid", now);
    let Ok(b) = serde_json::from_slice::<ReportBody>(&body) else { return invalid() };
    let Some((name, number)) = parse_tag(&b.tag) else { return invalid() };
    if reason_name(b.reason).is_none() {
        return invalid();
    }
    let (name, reason) = (name.to_string(), b.reason);
    if !st.report_limiter().allow(&me, now, 1.0) {
        return error_response(AuthError::Limited, now);
    }
    match st.store().call_async(move |db| db.report(me, &name, number, reason, now)).await {
        Ok(Ok(ReportOutcome::Capped)) => error_response(AuthError::Limited, now),
        Ok(Ok(_)) => Json(serde_json::json!({ "ok": true })).into_response(),
        Ok(Err(_)) | Err(_) => error_with(StatusCode::SERVICE_UNAVAILABLE, "unavailable", now),
    }
}
