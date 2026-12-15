//! The on-disk store (SQLite, `rusqlite` with bundled SQLite) behind one writer thread.
//!
//! Every database access runs on the writer thread, one job at a time, so there are no write
//! races and no `SQLITE_BUSY` inside the process. The queue to it is bounded
//! ([`QUEUE_LEN`]); when it is full, async callers get [`StoreError::Busy`] (answer `503`)
//! instead of piling up work. The periodic sweep (which applies CLI bans) and the moderation
//! reload use a second, small lane ([`PRIORITY_QUEUE_LEN`]) that the writer empties before each
//! request job, so request traffic can neither refuse nor delay them by more than one job (and
//! at most [`PRIORITY_POLL`] when the writer is idle).
//!
//! [`StoreCache`] mirrors the registered keys (key id to public key) and the banned keys in
//! memory. The writer updates it after each commit; [`KeyLookup`] and [`BanCheck`] read only the
//! cache, so the signed-request check never waits for SQLite.
//!
//! # Schema (version 5, `PRAGMA user_version`)
//!
//! | Table | Columns | Notes |
//! | --- | --- | --- |
//! | `accounts` | `key` (32 bytes, PK), `key_id` (8 bytes, unique), `name`, `display`, `display_skel`, `number`, `created_ms`, `renamed_ms`, `used` | one tag per key; `(display_skel, number)` unique; `used` = 1 once the key made a signed request (a never-used account expires after `unused_account_ttl_days`) |
//! | `quarantine` | `skel`, `number` (PK together), `until_ms`, `holder` | freed numbers; `holder` is the renaming key (it may take its number back), NULL after a delete |
//! | `friends` | `a`, `b`, `created_ms` | one row per friendship, `a < b` (byte order); see [`crate::friends`] |
//! | `requests` | `from_key`, `to_key`, `created_ms` | open friend requests; older than `friend_request_ttl_days` they are dead and swept |
//! | `blocks` | `blocker`, `blocked`, `created_ms` | one row per block; hides both ways |
//! | `request_cooldowns` | `from_key`, `to_key`, `until_ms` | `from_key` may not ask `to_key` again before `until_ms` (after a decline, removal or block); swept |
//! | `request_daily` | `to_key`, `day` (UTC day number), `n` | requests received per UTC day, for the daily cap; swept |
//!
//! | `presence_hidden` | `owner`, `friend` (PK together) | `owner` appears offline to `friend`; only between friends, removed with the friendship, a block or a delete |
//!
//! Version 2 added `request_cooldowns` and `request_daily`, version 3 `presence_hidden`
//! (`CREATE TABLE IF NOT EXISTS`, so an older file is upgraded on open).
//! | `reports` | `id`, `reported`, `reporter`, `title`, `created_ms`, `reason` | reports about a key are kept `report_retention_days`, also after `DELETE /v1/me`; reports made by a deleted key are removed; `title` is the listing's preset id as text for a report made by `listing_id`, empty for a tag report, `reason` a code of [`crate::moderation::reason_name`], `weight` the reporter's age weight when it reported (1 or 2; weight 0 reports are not stored) |
//! | `bans` | `key` (PK), `created_ms`, `until_ms` (NULL = permanent), `reason` | by key only; never addresses; kept after `DELETE /v1/me`; expired rows are swept |
//! | `mutes` | `key` (PK), `until_ms` | hidden from public listings until then; swept |
//! | `mod_state` | `key` (PK), `last_action_ms`, `review_ms` | reports older than `last_action_ms` (a ban, unban or automatic mute) do not count; `review_ms` set = a moderator should look (`needs review`) |
//! | `mute_feeds` | `reporter`, `target`, `at_ms` | which established reporters fed an automatic mute, so one key cannot feed more than `report_mutes_per_reporter_per_day` a day; swept after a day |
//! | `report_daily` | `reporter`, `day` (PK together), `n` | reports (stored or not) a key filed on a UTC day, for its daily cap; swept |
//! | `admin_actions` | `id`, `action`, `target` (key), `at_ms`, `operator` (a config label), `detail` (codes only) | audit of bans, unbans and automatic actions; at most `admin_actions_max` rows, swept after 180 days |
//!
//! Version 6 added `accounts.used` (every account of an older file is marked used).
//! Version 4 added `mutes`, `admin_actions` and the columns `reports.reason`, `bans.until_ms`
//! and `bans.reason`; version 5 `mod_state`, `report_daily` and `reports.weight`
//! (`ALTER TABLE ... ADD COLUMN`, only if missing, inside one `BEGIN IMMEDIATE` transaction that
//! ends with `user_version = 5`: an interrupted upgrade is redone on the next open). A server that
//! finds `user_version` newer than it knows (a newer build upgraded the file under it) stops at
//! its next sweep.
//!
//! Another process (the `skypc-server admin` CLI, see [`crate::admin`]) may open the same file
//! while the server runs: SQLite's WAL mode lets it read at any time and write after waiting
//! (`busy_timeout`, 5 s) for the writer lock. Its bans reach the running server's cache at
//! the next [`Store::sweep_async`] (every 30 s), which reloads `bans` and `mutes`.
//!
//! No IP addresses are stored.
use std::collections::{HashMap, HashSet};
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::Path;
use std::sync::mpsc::{SyncSender, TrySendError, sync_channel};
use std::sync::{Arc, PoisonError, RwLock};

use rand::Rng;
use rusqlite::{Connection, OptionalExtension, params};

use crate::auth::{BanCheck, KeyLookup, key_id};
use crate::clock::Clock;
use crate::config::{Config, ConfigError};
use crate::tags::{RenameError, Tag, TagError, is_normal, skeleton};

/// Jobs that may wait for the writer.
pub const QUEUE_LEN: usize = 1024;
/// Jobs that may wait in the writer's priority lane (the sweep and the moderation reload).
pub const PRIORITY_QUEUE_LEN: usize = 16;
/// How long the idle writer waits on the request queue before it looks at the priority lane.
const PRIORITY_POLL: std::time::Duration = std::time::Duration::from_millis(20);
/// Random probes for a free number before the full scan.
const PROBES: usize = 16;
pub(crate) const MS_PER_DAY: u64 = 86_400_000;
/// Schema version written by this build (`PRAGMA user_version`); newer files are refused.
pub const SCHEMA_VERSION: i64 = 6;

const SCHEMA: &str = "
CREATE TABLE IF NOT EXISTS accounts (
    key BLOB PRIMARY KEY NOT NULL CHECK (length(key) = 32),
    key_id BLOB NOT NULL UNIQUE CHECK (length(key_id) = 8),
    name TEXT NOT NULL,
    display TEXT NOT NULL,
    display_skel TEXT NOT NULL,
    number INTEGER NOT NULL,
    created_ms INTEGER NOT NULL,
    renamed_ms INTEGER,
    UNIQUE (display_skel, number)
);
CREATE TABLE IF NOT EXISTS quarantine (
    skel TEXT NOT NULL,
    number INTEGER NOT NULL,
    until_ms INTEGER NOT NULL,
    holder BLOB,
    PRIMARY KEY (skel, number)
);
CREATE INDEX IF NOT EXISTS quarantine_until ON quarantine (until_ms);
CREATE TABLE IF NOT EXISTS friends (
    a BLOB NOT NULL,
    b BLOB NOT NULL,
    created_ms INTEGER NOT NULL,
    PRIMARY KEY (a, b)
);
CREATE INDEX IF NOT EXISTS friends_b ON friends (b);
CREATE TABLE IF NOT EXISTS requests (
    from_key BLOB NOT NULL,
    to_key BLOB NOT NULL,
    created_ms INTEGER NOT NULL,
    PRIMARY KEY (from_key, to_key)
);
CREATE INDEX IF NOT EXISTS requests_to ON requests (to_key);
CREATE TABLE IF NOT EXISTS blocks (
    blocker BLOB NOT NULL,
    blocked BLOB NOT NULL,
    created_ms INTEGER NOT NULL,
    PRIMARY KEY (blocker, blocked)
);
CREATE INDEX IF NOT EXISTS blocks_blocked ON blocks (blocked);
CREATE TABLE IF NOT EXISTS request_cooldowns (
    from_key BLOB NOT NULL,
    to_key BLOB NOT NULL,
    until_ms INTEGER NOT NULL,
    PRIMARY KEY (from_key, to_key)
);
CREATE INDEX IF NOT EXISTS request_cooldowns_until ON request_cooldowns (until_ms);
CREATE INDEX IF NOT EXISTS request_cooldowns_to ON request_cooldowns (to_key);
CREATE TABLE IF NOT EXISTS request_daily (
    to_key BLOB NOT NULL,
    day INTEGER NOT NULL,
    n INTEGER NOT NULL,
    PRIMARY KEY (to_key, day)
);
CREATE TABLE IF NOT EXISTS presence_hidden (
    owner BLOB NOT NULL,
    friend BLOB NOT NULL,
    PRIMARY KEY (owner, friend)
);
CREATE INDEX IF NOT EXISTS presence_hidden_friend ON presence_hidden (friend);
CREATE TABLE IF NOT EXISTS reports (
    id INTEGER PRIMARY KEY,
    reported BLOB NOT NULL,
    reporter BLOB NOT NULL,
    title TEXT NOT NULL,
    created_ms INTEGER NOT NULL,
    reason INTEGER NOT NULL DEFAULT 0,
    weight INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX IF NOT EXISTS reports_created ON reports (created_ms);
CREATE INDEX IF NOT EXISTS reports_reported ON reports (reported, created_ms);
CREATE INDEX IF NOT EXISTS reports_reporter ON reports (reporter, created_ms);
CREATE TABLE IF NOT EXISTS bans (
    key BLOB PRIMARY KEY NOT NULL,
    created_ms INTEGER NOT NULL,
    until_ms INTEGER,
    reason INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS mutes (
    key BLOB PRIMARY KEY NOT NULL,
    until_ms INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS admin_actions (
    id INTEGER PRIMARY KEY,
    action TEXT NOT NULL,
    target BLOB NOT NULL,
    at_ms INTEGER NOT NULL,
    operator TEXT NOT NULL,
    detail TEXT NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS admin_actions_at ON admin_actions (at_ms);
CREATE TABLE IF NOT EXISTS mod_state (
    key BLOB PRIMARY KEY NOT NULL,
    last_action_ms INTEGER NOT NULL DEFAULT 0,
    review_ms INTEGER
);
CREATE TABLE IF NOT EXISTS mute_feeds (
    reporter BLOB NOT NULL,
    target BLOB NOT NULL,
    at_ms INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS mute_feeds_reporter ON mute_feeds (reporter, at_ms);
CREATE TABLE IF NOT EXISTS report_daily (
    reporter BLOB NOT NULL,
    day INTEGER NOT NULL,
    n INTEGER NOT NULL,
    PRIMARY KEY (reporter, day)
);
";

/// Columns added after version 3 to tables that exist in old files: `(table, column, definition)`.
const ADDED_COLUMNS: [(&str, &str, &str); 5] = [
    ("accounts", "used", "INTEGER NOT NULL DEFAULT 0"),
    ("reports", "reason", "INTEGER NOT NULL DEFAULT 0"),
    ("reports", "weight", "INTEGER NOT NULL DEFAULT 1"),
    ("bans", "until_ms", "INTEGER"),
    ("bans", "reason", "INTEGER NOT NULL DEFAULT 0"),
];

/// Create or bring an older file to [`SCHEMA_VERSION`] inside one `BEGIN IMMEDIATE` transaction
/// (the version read, the tables, the added columns, the data fixes and the new version are
/// atomic against another process doing the same): add the missing columns (each only if
/// absent, so the upgrade can be repeated), then write the version.
///
/// From a version 4 file (development builds only) the automatic bans and all mutes are
/// removed (reports no longer ban), and each report's weight is recomputed from its reporter's
/// key age at the time of the report.
fn prepare_schema(conn: &mut Connection) -> Result<(), StoreError> {
    let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
    let version: i64 = tx.pragma_query_value(None, "user_version", |r| r.get(0))?;
    if version > SCHEMA_VERSION {
        return Err(StoreError::Schema(version));
    }
    tx.execute_batch(SCHEMA)?;
    for (table, column, def) in ADDED_COLUMNS {
        let have: i64 = tx.query_row(
            "SELECT COUNT(*) FROM pragma_table_info(?1) WHERE name = ?2",
            [table, column],
            |r| r.get(0),
        )?;
        if have == 0 {
            tx.execute_batch(&format!("ALTER TABLE {table} ADD COLUMN {column} {def}"))?;
        }
    }
    if version != 0 && version < 5 {
        tx.execute(
            "UPDATE reports SET weight = COALESCE((SELECT CASE WHEN reports.created_ms - a.created_ms < ?1 THEN 1 ELSE 2 END \
             FROM accounts a WHERE a.key = reports.reporter), 1)",
            [ms_to_sql(3 * MS_PER_DAY)],
        )?;
        tx.execute(
            "DELETE FROM bans WHERE until_ms IS NOT NULL AND key IN \
             (SELECT target FROM admin_actions WHERE action = 'auto_ban') \
             AND NOT EXISTS (SELECT 1 FROM admin_actions m WHERE m.action = 'ban' AND m.target = bans.key AND m.at_ms >= bans.created_ms)",
            [],
        )?;
        tx.execute("DELETE FROM mutes", [])?;
    }
    // Never-used accounts by age, for their expiry (after the column exists).
    tx.execute_batch(
        "CREATE INDEX IF NOT EXISTS accounts_unused ON accounts (created_ms) WHERE used = 0",
    )?;
    if version != 0 && version < 6 {
        // Accounts made before the mark existed could not get it: none of them expires.
        tx.execute("UPDATE accounts SET used = 1", [])?;
    }
    if version != SCHEMA_VERSION {
        tx.pragma_update(None, "user_version", SCHEMA_VERSION)?;
    }
    tx.commit()?;
    Ok(())
}

/// Store failure. Never shown to clients (they get a generic `503`).
#[derive(Debug)]
pub enum StoreError {
    /// SQLite error.
    Sql(rusqlite::Error),
    /// The writer queue is full.
    Busy,
    /// The writer thread is gone.
    Closed,
    /// The job failed (it panicked) and produced no result; the writer carries on.
    Failed,
    /// The file has a newer schema version than this build knows.
    Schema(i64),
    /// Bad limits in the config.
    Config(ConfigError),
    /// The writer thread could not be started.
    Thread(std::io::Error),
}

impl std::fmt::Display for StoreError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Sql(e) => write!(f, "store: {e}"),
            Self::Busy => f.write_str("store: busy"),
            Self::Closed => f.write_str("store: closed"),
            Self::Failed => f.write_str("store: job failed"),
            Self::Schema(v) => write!(f, "store: schema version {v} is newer than {SCHEMA_VERSION}"),
            Self::Config(e) => write!(f, "store: {e}"),
            Self::Thread(e) => write!(f, "store: writer thread: {e}"),
        }
    }
}

impl std::error::Error for StoreError {}

impl From<rusqlite::Error> for StoreError {
    fn from(e: rusqlite::Error) -> Self {
        Self::Sql(e)
    }
}

/// The tag limits the store enforces (from [`Config`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct StoreLimits {
    tag_min: u16,
    tag_max: u16,
    max_owners: u32,
    quarantine_ms: u64,
    rename_interval_ms: u64,
    report_retention_ms: u64,
    max_friends: u32,
    max_sent: u32,
    max_received: u32,
    max_blocks: u32,
    new_key_wait_ms: u64,
    request_ttl_ms: u64,
    cooldown_ms: u64,
    per_target_day: u32,
    name_per_hour: u32,
    unused_ttl_ms: u64,
    keys_max: usize,
    pub(crate) mod_limits: crate::moderation::ModLimits,
}

impl StoreLimits {
    /// Registered keys at most (`keys_max`).
    #[must_use]
    pub fn keys_max(&self) -> usize {
        self.keys_max
    }

    /// Take the tag limits from a config.
    ///
    /// # Errors
    /// [`ConfigError`] if the config is invalid.
    pub fn from_config(c: &Config) -> Result<Self, ConfigError> {
        c.validate()?;
        let n = |v: u32| u16::try_from(v).map_err(|_| ConfigError("tag number out of range".into()));
        Ok(Self {
            tag_min: n(c.tag_min)?,
            tag_max: n(c.tag_max)?,
            max_owners: c.max_owners_per_name,
            quarantine_ms: u64::from(c.tag_quarantine_days).saturating_mul(MS_PER_DAY),
            rename_interval_ms: u64::from(c.rename_interval_days).saturating_mul(MS_PER_DAY),
            report_retention_ms: u64::from(c.report_retention_days).saturating_mul(MS_PER_DAY),
            max_friends: c.max_friends,
            max_sent: c.max_requests_sent,
            max_received: c.max_requests_received,
            max_blocks: c.max_blocks,
            new_key_wait_ms: c.new_key_wait_s.saturating_mul(1000),
            request_ttl_ms: u64::from(c.friend_request_ttl_days).saturating_mul(MS_PER_DAY),
            cooldown_ms: u64::from(c.friend_cooldown_days).saturating_mul(MS_PER_DAY),
            per_target_day: c.friend_requests_per_target_per_day,
            name_per_hour: c.name_new_owners_per_hour,
            unused_ttl_ms: u64::from(c.unused_account_ttl_days).saturating_mul(MS_PER_DAY),
            keys_max: c.keys_max,
            mod_limits: crate::moderation::ModLimits::from_config(c),
        })
    }
}

/// In-memory mirror of registered and banned keys, updated by the writer after each commit.
#[derive(Debug, Default)]
pub struct StoreCache {
    keys: RwLock<HashMap<[u8; 8], [u8; 32]>>,
    created: RwLock<HashMap<[u8; 32], u64>>,
    banned: RwLock<HashSet<[u8; 32]>>,
    /// Muted keys and when the mute ends (ms).
    muted: RwLock<HashMap<[u8; 32], u64>>,
    /// Registered keys that have not made a signed request yet (`accounts.used = 0`).
    unused: RwLock<HashSet<[u8; 32]>>,
    /// Never-used accounts expired since start (for the status line).
    expired_unused: std::sync::atomic::AtomicU64,
}

impl StoreCache {
    fn put_key(&self, key: [u8; 32], created_ms: u64, used: bool) {
        if !used {
            self.unused
                .write()
                .unwrap_or_else(PoisonError::into_inner)
                .insert(key);
        }
        self.created
            .write()
            .unwrap_or_else(PoisonError::into_inner)
            .insert(key, created_ms);
        self.keys
            .write()
            .unwrap_or_else(PoisonError::into_inner)
            .insert(key_id(&key), key);
    }

    fn drop_key(&self, key: &[u8; 32]) {
        self.unused
            .write()
            .unwrap_or_else(PoisonError::into_inner)
            .remove(key);
        self.created
            .write()
            .unwrap_or_else(PoisonError::into_inner)
            .remove(key);
        let mut m = self.keys.write().unwrap_or_else(PoisonError::into_inner);
        let id = key_id(key);
        if m.get(&id) == Some(key) {
            m.remove(&id);
        }
    }

    fn set_banned(&self, key: [u8; 32], banned: bool) {
        let mut s = self.banned.write().unwrap_or_else(PoisonError::into_inner);
        if banned {
            s.insert(key);
        } else {
            s.remove(&key);
        }
    }

    /// Replace the banned and muted sets (a reload from the tables).
    pub(crate) fn replace_moderation(&self, banned: HashSet<[u8; 32]>, muted: HashMap<[u8; 32], u64>) {
        *self.banned.write().unwrap_or_else(PoisonError::into_inner) = banned;
        *self.muted.write().unwrap_or_else(PoisonError::into_inner) = muted;
    }

    /// Mute `key` until `until` (ms), or lift its mute.
    pub(crate) fn set_muted(&self, key: [u8; 32], until: Option<u64>) {
        let mut s = self.muted.write().unwrap_or_else(PoisonError::into_inner);
        match until {
            Some(u) => {
                s.insert(key, u);
            }
            None => {
                s.remove(&key);
            }
        }
    }

    /// When the mute of `key` ends (ms), if it is muted. No store access.
    #[must_use]
    pub fn muted_until(&self, key: &[u8; 32]) -> Option<u64> {
        self.muted.read().unwrap_or_else(PoisonError::into_inner).get(key).copied()
    }

    /// When `key` registered (ms), if it is registered. No store access.
    #[must_use]
    pub fn created_ms(&self, key: &[u8; 32]) -> Option<u64> {
        self.created
            .read()
            .unwrap_or_else(PoisonError::into_inner)
            .get(key)
            .copied()
    }

    /// Number of registered keys.
    #[must_use]
    pub fn key_count(&self) -> usize {
        self.keys.read().unwrap_or_else(PoisonError::into_inner).len()
    }

    /// True (once) if `key` is registered and had not made a signed request yet: the caller
    /// then records the mark in the store ([`Store::mark_used_async`]).
    #[must_use]
    pub fn take_unused(&self, key: &[u8; 32]) -> bool {
        let read = self
            .unused
            .read()
            .unwrap_or_else(PoisonError::into_inner)
            .contains(key);
        read && self
            .unused
            .write()
            .unwrap_or_else(PoisonError::into_inner)
            .remove(key)
    }

    /// Registered keys that never made a signed request.
    #[must_use]
    pub fn unused_count(&self) -> usize {
        self.unused
            .read()
            .unwrap_or_else(PoisonError::into_inner)
            .len()
    }

    /// Never-used accounts expired since start.
    #[must_use]
    pub fn expired_unused(&self) -> u64 {
        self.expired_unused
            .load(std::sync::atomic::Ordering::Relaxed)
    }
}

impl KeyLookup for StoreCache {
    fn known(&self, key_id: &[u8; 8]) -> Option<[u8; 32]> {
        self.keys
            .read()
            .unwrap_or_else(PoisonError::into_inner)
            .get(key_id)
            .copied()
    }
}

impl BanCheck for StoreCache {
    fn banned(&self, key: &[u8; 32]) -> bool {
        self.banned
            .read()
            .unwrap_or_else(PoisonError::into_inner)
            .contains(key)
    }

    fn muted(&self, key: &[u8; 32]) -> bool {
        self.muted
            .read()
            .unwrap_or_else(PoisonError::into_inner)
            .contains_key(key)
    }
}

/// A registered key and its tag.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Account {
    /// The public key.
    pub key: [u8; 32],
    /// The name registered with (the hero's name).
    pub name: String,
    /// The display name (part of the tag).
    pub display: String,
    /// The tag number.
    pub number: u16,
    /// Registration time; new keys wait `new_key_wait_s` before friend requests and listings.
    pub created_ms: u64,
    /// Last rename, if any.
    pub renamed_ms: Option<u64>,
}

impl Account {
    /// The tag shown to others: `display#number`.
    #[must_use]
    pub fn tag(&self) -> Tag {
        Tag { name: self.display.clone(), number: self.number }
    }
}

/// The writer's side: the connection, the number RNG and the cache. Jobs get `&mut Db`.
pub struct Db {
    pub(crate) conn: Connection,
    rng: Box<dyn Rng + Send>,
    pub(crate) cache: Arc<StoreCache>,
    pub(crate) limits: StoreLimits,
    /// `PRAGMA data_version` at the last reload of the ban cache (changes when another process commits).
    pub(crate) data_version: i64,
}

type Job = Box<dyn FnOnce(&mut Db) + Send>;

/// Handle to the store; cheap to clone. All work runs on the single writer thread.
#[derive(Clone)]
pub struct Store {
    tx: SyncSender<Job>,
    prio: SyncSender<Job>,
    cache: Arc<StoreCache>,
    clock: Arc<dyn Clock>,
    limits: StoreLimits,
}

pub(crate) fn ms_to_sql(ms: u64) -> i64 {
    i64::try_from(ms).unwrap_or(i64::MAX)
}

pub(crate) fn ms_from_sql(v: i64) -> u64 {
    u64::try_from(v).unwrap_or(0)
}

/// Delete every row about `key` in `tx` (see [`Store::delete_key`]); a `quarantined` account's
/// number is quarantined for `quarantine_ms`.
fn delete_account_rows(
    tx: &rusqlite::Transaction<'_>,
    key: &[u8; 32],
    quarantined: Option<&Account>,
    now: u64,
    quarantine_ms: u64,
) -> Result<(), rusqlite::Error> {
    let k = key.as_slice();
    if let Some(acc) = quarantined {
        tx.execute(
            "INSERT OR REPLACE INTO quarantine (skel, number, until_ms, holder) VALUES (?1, ?2, ?3, NULL)",
            params![
                skeleton(&acc.display),
                acc.number,
                ms_to_sql(now.saturating_add(quarantine_ms))
            ],
        )?;
    }
    tx.execute("DELETE FROM accounts WHERE key = ?1", [k])?;
    tx.execute("DELETE FROM friends WHERE a = ?1 OR b = ?1", [k])?;
    tx.execute("DELETE FROM presence_hidden WHERE owner = ?1 OR friend = ?1", [k])?;
    tx.execute("DELETE FROM requests WHERE from_key = ?1 OR to_key = ?1", [k])?;
    tx.execute("DELETE FROM blocks WHERE blocker = ?1 OR blocked = ?1", [k])?;
    tx.execute("DELETE FROM request_cooldowns WHERE from_key = ?1 OR to_key = ?1", [k])?;
    tx.execute("DELETE FROM request_daily WHERE to_key = ?1", [k])?;
    // Moderation state goes too, except bans and reports about the key; the audit rows keep
    // their action and time but name the key by its 8-byte id only.
    tx.execute("DELETE FROM mutes WHERE key = ?1", [k])?;
    tx.execute("DELETE FROM mod_state WHERE key = ?1", [k])?;
    tx.execute("DELETE FROM mute_feeds WHERE reporter = ?1 OR target = ?1", [k])?;
    tx.execute("DELETE FROM report_daily WHERE reporter = ?1", [k])?;
    tx.execute(
        "UPDATE admin_actions SET target = ?2 WHERE target = ?1",
        params![k, key_id(key).as_slice()],
    )?;
    // Reports BY the key go; reports ABOUT it stay for their retention (abuse handling).
    tx.execute("DELETE FROM reports WHERE reporter = ?1", [k])?;
    // A rename quarantine names this key as holder: forget it (the entry stays, anonymous).
    tx.execute("UPDATE quarantine SET holder = NULL WHERE holder = ?1", [k])?;
    Ok(())
}

pub(crate) fn blob32(v: &[u8]) -> Option<[u8; 32]> {
    <[u8; 32]>::try_from(v).ok()
}

impl Store {
    /// Open (or create) the store at `path` (`:memory:` for tests) with the **default** tag
    /// limits ([`Config::default`]) and tag numbers drawn from a generator seeded by the OS.
    /// The server uses [`Store::open_configured`]; [`crate::server::AppState::new`] refuses a
    /// store whose limits differ from its config.
    ///
    /// # Errors
    /// [`StoreError`] if the file cannot be opened, has a newer schema
    /// ([`StoreError::Schema`]) or the schema cannot be created.
    pub fn open(path: &Path, clock: Arc<dyn Clock>) -> Result<Self, StoreError> {
        Self::open_configured(path, clock, &Config::default())
    }

    /// As [`Store::open`] with the limits of `config`.
    ///
    /// # Errors
    /// As [`Store::open`], or [`StoreError::Config`] for invalid limits.
    pub fn open_configured(path: &Path, clock: Arc<dyn Clock>, config: &Config) -> Result<Self, StoreError> {
        let rng: rand::rngs::StdRng = rand::make_rng();
        Self::open_with(path, clock, config, Box::new(rng))
    }

    /// As [`Store::open`] with the limits of `config` and an injected generator for tag numbers.
    ///
    /// # Errors
    /// As [`Store::open`], or [`StoreError::Config`] for invalid limits.
    pub fn open_with(
        path: &Path,
        clock: Arc<dyn Clock>,
        config: &Config,
        rng: Box<dyn Rng + Send>,
    ) -> Result<Self, StoreError> {
        let limits = StoreLimits::from_config(config).map_err(StoreError::Config)?;
        let mut conn = Connection::open(path)?;
        // Another process (the admin CLI) may hold the writer lock for a moment.
        conn.busy_timeout(std::time::Duration::from_secs(5))?;
        // Temporary spills (sorts, VACUUM INTO) stay in memory: the image's root is read-only and has
        // no /tmp. The store is small (tens of MiB), so the peak is of that order.
        conn.pragma_update(None, "temp_store", "MEMORY")?;
        prepare_schema(&mut conn)?;
        if path != Path::new(":memory:") {
            conn.pragma_update(None, "journal_mode", "WAL")?;
        }
        let cache = Arc::new(StoreCache::default());
        {
            let mut st = conn.prepare("SELECT key, created_ms, used FROM accounts")?;
            let rows = st.query_map([], |r| {
                Ok((
                    r.get::<_, Vec<u8>>(0)?,
                    r.get::<_, i64>(1)?,
                    r.get::<_, i64>(2)?,
                ))
            })?;
            for row in rows {
                let (k, created, used) = row?;
                if let Some(k) = blob32(&k) {
                    cache.put_key(k, ms_from_sql(created), used != 0);
                }
            }
        }
        let mut db = Db { conn, rng, cache: cache.clone(), limits, data_version: -1 };
        db.refresh_moderation(clock.now_ms())?;
        let (tx, rx) = sync_channel::<Job>(QUEUE_LEN);
        let (prio, prio_rx) = sync_channel::<Job>(PRIORITY_QUEUE_LEN);
        std::thread::Builder::new()
            .name("skypc-store".into())
            .spawn(move || {
                // A panicking job drops its reply sender (the caller gets `Failed`); an open
                // transaction is rolled back when it unwinds. The writer keeps going.
                let mut run = |job: Job| {
                    let _ = catch_unwind(AssertUnwindSafe(|| job(&mut db)));
                };
                loop {
                    // The priority lane first, every time.
                    while let Ok(job) = prio_rx.try_recv() {
                        run(job);
                    }
                    match rx.recv_timeout(PRIORITY_POLL) {
                        Ok(job) => run(job),
                        Err(std::sync::mpsc::RecvTimeoutError::Timeout) => {}
                        Err(std::sync::mpsc::RecvTimeoutError::Disconnected) => {
                            while let Ok(job) = prio_rx.try_recv() {
                                run(job);
                            }
                            break;
                        }
                    }
                }
            })
            .map_err(StoreError::Thread)?;
        Ok(Self {
            tx,
            prio,
            cache,
            clock,
            limits,
        })
    }

    /// The tag limits this store enforces.
    #[must_use]
    pub fn limits(&self) -> StoreLimits {
        self.limits
    }

    /// The in-memory key and ban cache ([`KeyLookup`] and [`BanCheck`] for `Auth`).
    #[must_use]
    pub fn cache(&self) -> Arc<StoreCache> {
        self.cache.clone()
    }

    /// Run `f` on the writer and wait for it, blocking the calling thread. For tools, tests and
    /// non-async code; async code uses [`Store::call_async`].
    ///
    /// # Errors
    /// [`StoreError::Closed`] if the writer is gone.
    pub fn call<R: Send + 'static>(
        &self,
        f: impl FnOnce(&mut Db) -> R + Send + 'static,
    ) -> Result<R, StoreError> {
        let (tx, rx) = std::sync::mpsc::channel();
        self.tx
            .send(Box::new(move |db| {
                let _ = tx.send(f(db));
            }))
            .map_err(|_| StoreError::Closed)?;
        rx.recv().map_err(|_| StoreError::Failed)
    }

    /// Run `f` on the writer and await the result; never blocks the async runtime.
    ///
    /// # Errors
    /// [`StoreError::Busy`] when the queue is full, [`StoreError::Closed`] if the writer is gone.
    pub async fn call_async<R: Send + 'static>(
        &self,
        f: impl FnOnce(&mut Db) -> R + Send + 'static,
    ) -> Result<R, StoreError> {
        let (tx, rx) = tokio::sync::oneshot::channel();
        self.tx
            .try_send(Box::new(move |db| {
                let _ = tx.send(f(db));
            }))
            .map_err(|e| match e {
                TrySendError::Full(_) => StoreError::Busy,
                TrySendError::Disconnected(_) => StoreError::Closed,
            })?;
        rx.await.map_err(|_| StoreError::Failed)
    }

    /// As [`Store::call_async`] through the writer's priority lane (the sweep and the moderation
    /// reload only): it runs before any waiting request job.
    ///
    /// # Errors
    /// [`StoreError::Busy`] when the priority lane is full, [`StoreError::Closed`] if the writer
    /// is gone.
    pub async fn call_priority_async<R: Send + 'static>(
        &self,
        f: impl FnOnce(&mut Db) -> R + Send + 'static,
    ) -> Result<R, StoreError> {
        let (tx, rx) = tokio::sync::oneshot::channel();
        self.prio
            .try_send(Box::new(move |db| {
                let _ = tx.send(f(db));
            }))
            .map_err(|e| match e {
                TrySendError::Full(_) => StoreError::Busy,
                TrySendError::Disconnected(_) => StoreError::Closed,
            })?;
        rx.await.map_err(|_| StoreError::Failed)
    }

    /// Wait until every job queued before this one is done, then checkpoint the WAL into the
    /// main file: the drain's last step before exit. A full queue is waited out.
    ///
    /// # Errors
    /// [`StoreError::Closed`] if the writer is gone, or a checkpoint error.
    pub async fn flush_async(&self) -> Result<(), StoreError> {
        loop {
            match self.call_async(|db| db.conn.execute_batch("PRAGMA wal_checkpoint(TRUNCATE)")).await {
                Err(StoreError::Busy) => tokio::time::sleep(std::time::Duration::from_millis(10)).await,
                Err(e) => return Err(e),
                Ok(r) => return r.map_err(StoreError::from),
            }
        }
    }

    /// Give `key` a tag for `name` (already normalised with [`crate::tags::normalise_name`]);
    /// records `now_ms` as the key's creation time. Blocking; see [`Store::assign_tag_async`].
    ///
    /// # Errors
    /// [`TagError`].
    pub fn assign_tag(&self, key: [u8; 32], name: &str, now_ms: u64) -> Result<Tag, TagError> {
        let name = name.to_string();
        self.call(move |db| db.assign_tag(key, &name, now_ms))
            .map_err(|_| TagError::Unavailable)?
    }

    /// Async [`Store::assign_tag`].
    ///
    /// # Errors
    /// [`TagError`].
    pub async fn assign_tag_async(&self, key: [u8; 32], name: &str, now_ms: u64) -> Result<Tag, TagError> {
        let name = name.to_string();
        self.call_async(move |db| db.assign_tag(key, &name, now_ms))
            .await
            .map_err(|_| TagError::Unavailable)?
    }

    /// Change the display name of `key` (normalised); at most once per rename interval. The
    /// number stays. Blocking; see [`Store::rename_async`].
    ///
    /// # Errors
    /// [`RenameError`].
    pub fn rename(&self, key: [u8; 32], display: &str, now_ms: u64) -> Result<Tag, RenameError> {
        let display = display.to_string();
        self.call(move |db| db.rename(key, &display, now_ms))
            .map_err(|_| RenameError::Unavailable)?
    }

    /// Async [`Store::rename`].
    ///
    /// # Errors
    /// [`RenameError`].
    pub async fn rename_async(&self, key: [u8; 32], display: &str, now_ms: u64) -> Result<Tag, RenameError> {
        let display = display.to_string();
        self.call_async(move |db| db.rename(key, &display, now_ms))
            .await
            .map_err(|_| RenameError::Unavailable)?
    }

    /// Remove everything about `key` except reports about it and its ban; reports it made are
    /// removed and its number is quarantined.
    /// Returns whether the key had an account. Blocking; see [`Store::delete_key_async`].
    ///
    /// # Errors
    /// [`StoreError`].
    pub fn delete_key(&self, key: [u8; 32], now_ms: u64) -> Result<bool, StoreError> {
        self.call(move |db| db.delete_key(key, now_ms))?
    }

    /// Async [`Store::delete_key`].
    ///
    /// # Errors
    /// [`StoreError`].
    pub async fn delete_key_async(&self, key: [u8; 32], now_ms: u64) -> Result<bool, StoreError> {
        self.call_async(move |db| db.delete_key(key, now_ms)).await?
    }

    /// Record that `key` made a signed request (`accounts.used = 1`; it no longer expires as
    /// never used). On a store error the in-memory mark is put back, so a later request retries.
    pub async fn mark_used_async(&self, key: [u8; 32]) {
        let done = self
            .call_async(move |db| {
                db.conn.execute(
                    "UPDATE accounts SET used = 1 WHERE key = ?1",
                    [key.as_slice()],
                )
            })
            .await;
        if !matches!(done, Ok(Ok(_))) && self.cache.created_ms(&key).is_some() {
            self.cache
                .unused
                .write()
                .unwrap_or_else(PoisonError::into_inner)
                .insert(key);
        }
    }

    /// The account of `key`, if registered. Blocking; see [`Store::account_async`].
    ///
    /// # Errors
    /// [`StoreError`].
    pub fn account(&self, key: [u8; 32]) -> Result<Option<Account>, StoreError> {
        self.call(move |db| db.account(&key))?
    }

    /// Async [`Store::account`].
    ///
    /// # Errors
    /// [`StoreError`].
    pub async fn account_async(&self, key: [u8; 32]) -> Result<Option<Account>, StoreError> {
        self.call_async(move |db| db.account(&key)).await?
    }

    /// Ban `key` (moderation). Blocking.
    ///
    /// # Errors
    /// [`StoreError`].
    pub fn ban(&self, key: [u8; 32]) -> Result<(), StoreError> {
        let now = self.clock.now_ms();
        self.call(move |db| db.set_ban(key, true, now))?
    }

    /// Async [`Store::ban`].
    ///
    /// # Errors
    /// [`StoreError`].
    pub async fn ban_async(&self, key: [u8; 32]) -> Result<(), StoreError> {
        let now = self.clock.now_ms();
        self.call_async(move |db| db.set_ban(key, true, now)).await?
    }

    /// Ban `key` until `until` (ms; `None` is permanent) with a preset `reason` code
    /// ([`crate::moderation::reason_name`]). Replaces an earlier ban of the key.
    ///
    /// # Errors
    /// [`StoreError`].
    pub async fn ban_until_async(&self, key: [u8; 32], until: Option<u64>, reason: u8) -> Result<(), StoreError> {
        let now = self.clock.now_ms();
        self.call_async(move |db| db.set_ban_until(key, true, now, until, reason)).await?
    }

    /// Lift a ban. Blocking.
    ///
    /// # Errors
    /// [`StoreError`].
    pub fn unban(&self, key: [u8; 32]) -> Result<(), StoreError> {
        let now = self.clock.now_ms();
        self.call(move |db| db.set_ban(key, false, now))?
    }

    /// Async [`Store::unban`].
    ///
    /// # Errors
    /// [`StoreError`].
    pub async fn unban_async(&self, key: [u8; 32]) -> Result<(), StoreError> {
        let now = self.clock.now_ms();
        self.call_async(move |db| db.set_ban(key, false, now)).await?
    }

    /// Drop expired quarantine entries, reports past their retention, friend requests past
    /// their lifetime, expired request cooldowns and old daily counters, and delete never-used
    /// accounts past `unused_account_ttl_days` (run periodically by the server; through the
    /// priority lane).
    ///
    /// # Errors
    /// [`StoreError`].
    pub async fn sweep_async(&self) -> Result<(), StoreError> {
        let now = self.clock.now_ms();
        // Never-used accounts expire here, in the server only: the admin CLI's purge-expired
        // must not delete keys the running server still holds in its cache.
        self.call_priority_async(move |db| {
            db.sweep(now)
                .and_then(|_| db.expire_unused(now))
                .map(|_| ())
        })
        .await?
    }

    /// Drop expired bans and mutes and reload both into the cache, so bans made by another
    /// process (the admin CLI) take effect. [`Store::sweep_async`] does this too.
    ///
    /// # Errors
    /// [`StoreError`].
    pub async fn refresh_moderation_async(&self) -> Result<(), StoreError> {
        let now = self.clock.now_ms();
        self.call_priority_async(move |db| db.refresh_moderation(now))
            .await?
    }
}

impl Db {
    /// The connection, for tests and tools. Writes made here bypass the cache.
    #[must_use]
    pub fn conn(&self) -> &Connection {
        &self.conn
    }

    pub(crate) fn account(&self, key: &[u8; 32]) -> Result<Option<Account>, StoreError> {
        let row = self
            .conn
            .query_row(
                "SELECT name, display, number, created_ms, renamed_ms FROM accounts WHERE key = ?1",
                [key.as_slice()],
                |r| {
                    Ok((
                        r.get::<_, String>(0)?,
                        r.get::<_, String>(1)?,
                        r.get::<_, i64>(2)?,
                        r.get::<_, i64>(3)?,
                        r.get::<_, Option<i64>>(4)?,
                    ))
                },
            )
            .optional()?;
        Ok(row.map(|(name, display, number, created, renamed)| Account {
            key: *key,
            name,
            display,
            number: u16::try_from(number).unwrap_or(0),
            created_ms: ms_from_sql(created),
            renamed_ms: renamed.map(ms_from_sql),
        }))
    }

    pub(crate) fn sweep(&mut self, now: u64) -> Result<crate::moderation::Swept, StoreError> {
        self.check_schema()?;
        let mut swept = crate::moderation::Swept::default();
        self.conn
            .execute("DELETE FROM quarantine WHERE until_ms <= ?1", [ms_to_sql(now)])?;
        let cutoff = now.saturating_sub(self.limits.report_retention_ms);
        swept.reports = self
            .conn
            .execute("DELETE FROM reports WHERE created_ms < ?1", [ms_to_sql(cutoff)])?;
        self.conn.execute(
            "DELETE FROM requests WHERE created_ms <= ?1",
            [ms_to_sql(self.request_cutoff(now))],
        )?;
        self.conn
            .execute("DELETE FROM request_cooldowns WHERE until_ms <= ?1", [ms_to_sql(now)])?;
        self.conn.execute(
            "DELETE FROM request_daily WHERE day < ?1",
            [ms_to_sql(now / MS_PER_DAY)],
        )?;
        self.conn
            .execute("DELETE FROM report_daily WHERE day < ?1", [ms_to_sql(now / MS_PER_DAY)])?;
        self.sweep_moderation(now, &mut swept)?;
        Ok(swept)
    }

    /// Is `(skel, n)` free for `me`: not held by another account and not quarantined (except
    /// for `me`'s own rename quarantine)?
    fn number_free(&self, skel: &str, n: u16, now: u64, me: &[u8; 32]) -> Result<bool, StoreError> {
        let held: Option<Vec<u8>> = self
            .conn
            .query_row(
                "SELECT key FROM accounts WHERE display_skel = ?1 AND number = ?2",
                params![skel, n],
                |r| r.get(0),
            )
            .optional()?;
        if held.is_some_and(|k| k != me.as_slice()) {
            return Ok(false);
        }
        let q: Option<Option<Vec<u8>>> = self
            .conn
            .query_row(
                "SELECT holder FROM quarantine WHERE skel = ?1 AND number = ?2 AND until_ms > ?3",
                params![skel, n, ms_to_sql(now)],
                |r| r.get(0),
            )
            .optional()?;
        Ok(match q {
            None => true,
            Some(holder) => holder.is_some_and(|h| h == me.as_slice()),
        })
    }

    /// Owners of a name plus its quarantined numbers.
    fn used_count(&self, skel: &str, now: u64) -> Result<u64, StoreError> {
        let n: i64 = self.conn.query_row(
            "SELECT (SELECT COUNT(*) FROM accounts WHERE display_skel = ?1) + \
             (SELECT COUNT(*) FROM quarantine WHERE skel = ?1 AND until_ms > ?2)",
            params![skel, ms_to_sql(now)],
            |r| r.get(0),
        )?;
        Ok(u64::try_from(n).unwrap_or(u64::MAX))
    }

    /// New owners `skel` got in the last hour: accounts created with it and accounts renamed
    /// into it (one count for `name_new_owners_per_hour`, in `assign_tag` and `rename_inner`).
    fn recent_owners(&self, skel: &str, now: u64) -> Result<u64, StoreError> {
        let since = ms_to_sql(now.saturating_sub(3_600_000));
        let n: i64 = self.conn.query_row(
            "SELECT COUNT(*) FROM accounts WHERE display_skel = ?1 AND (created_ms > ?2 OR renamed_ms > ?2)",
            params![skel, since],
            |r| r.get(0),
        )?;
        Ok(u64::try_from(n).unwrap_or(u64::MAX))
    }

    /// A random free number for `skel`, or `None` if the name is full. Tries a few random
    /// numbers first, then picks uniformly among the free ones.
    fn pick_number(&mut self, skel: &str, now: u64, me: &[u8; 32]) -> Result<Option<u16>, StoreError> {
        let (min, max) = (self.limits.tag_min, self.limits.tag_max);
        let span = u64::from(max - min) + 1;
        if self.used_count(skel, now)? >= u64::from(self.limits.max_owners) {
            return Ok(None);
        }
        for _ in 0..PROBES {
            // span <= 9000, so the modulo bias is below 2^-50.
            let n = min.saturating_add(u16::try_from(self.rng.next_u64() % span).unwrap_or(0));
            if self.number_free(skel, n, now, me)? {
                return Ok(Some(n));
            }
        }
        let mut taken = HashSet::new();
        {
            let mut st = self
                .conn
                .prepare("SELECT number FROM accounts WHERE display_skel = ?1")?;
            for n in st.query_map([skel], |r| r.get::<_, i64>(0))? {
                taken.insert(n?);
            }
            let mut st = self.conn.prepare(
                "SELECT number FROM quarantine WHERE skel = ?1 AND until_ms > ?2 \
                 AND (holder IS NULL OR holder != ?3)",
            )?;
            for n in st.query_map(params![skel, ms_to_sql(now), me.as_slice()], |r| r.get::<_, i64>(0))? {
                taken.insert(n?);
            }
        }
        let free: Vec<u16> = (min..=max).filter(|n| !taken.contains(&i64::from(*n))).collect();
        if free.is_empty() {
            return Ok(None);
        }
        let len = u64::try_from(free.len()).unwrap_or(1);
        let i = usize::try_from(self.rng.next_u64() % len).unwrap_or(0);
        Ok(free.get(i).copied())
    }

    fn assign_tag(&mut self, key: [u8; 32], name: &str, now: u64) -> Result<Tag, TagError> {
        self.assign_tag_inner(key, name, now).map_err(|e| match e {
            Assign::Tag(t) => t,
            Assign::Store => TagError::Unavailable,
        })
    }

    fn assign_tag_inner(&mut self, key: [u8; 32], name: &str, now: u64) -> Result<Tag, Assign> {
        if !is_normal(name) {
            return Err(Assign::Tag(TagError::Invalid));
        }
        let kid = key_id(&key);
        let holder: Option<Vec<u8>> = self
            .conn
            .query_row("SELECT key FROM accounts WHERE key_id = ?1", [kid.as_slice()], |r| r.get(0))
            .optional()
            .map_err(StoreError::from)?;
        match holder {
            Some(k) if k == key.as_slice() => return Err(Assign::Tag(TagError::KeyHasTag)),
            Some(_) => return Err(Assign::Tag(TagError::KeyIdTaken)),
            None => {}
        }
        let banned: bool = self
            .conn
            .query_row(
                "SELECT EXISTS (SELECT 1 FROM bans WHERE key = ?1 AND (until_ms IS NULL OR until_ms > ?2))",
                params![key.as_slice(), ms_to_sql(now)],
                |r| r.get(0),
            )
            .map_err(StoreError::from)?;
        if banned {
            return Err(Assign::Tag(TagError::Banned));
        }
        // The key cache's bound: a generic 503, nothing stored.
        if self.cache.key_count() >= self.limits.keys_max {
            return Err(Assign::Tag(TagError::Unavailable));
        }
        let skel = skeleton(name);
        if self.recent_owners(&skel, now)? >= u64::from(self.limits.name_per_hour) {
            return Err(Assign::Tag(TagError::NameBusy));
        }
        let Some(number) = self.pick_number(&skel, now, &key)? else {
            return Err(Assign::Tag(TagError::NameFull));
        };
        self.conn
            .execute(
                "INSERT INTO accounts (key, key_id, name, display, display_skel, number, created_ms) \
                 VALUES (?1, ?2, ?3, ?3, ?4, ?5, ?6)",
                params![key.as_slice(), kid.as_slice(), name, skel, number, ms_to_sql(now)],
            )
            .map_err(StoreError::from)?;
        self.cache.put_key(key, now, false);
        Ok(Tag {
            name: name.to_string(),
            number,
        })
    }

    fn rename(&mut self, key: [u8; 32], display: &str, now: u64) -> Result<Tag, RenameError> {
        self.rename_inner(key, display, now).map_err(|e| match e {
            Renamed::Rename(r) => r,
            Renamed::Store => RenameError::Unavailable,
        })
    }

    fn rename_inner(&mut self, key: [u8; 32], display: &str, now: u64) -> Result<Tag, Renamed> {
        if !is_normal(display) {
            return Err(Renamed::Rename(RenameError::Invalid));
        }
        let Some(acc) = self.account(&key)? else {
            return Err(Renamed::Rename(RenameError::NoTag));
        };
        if acc
            .renamed_ms
            .is_some_and(|r| now < r.saturating_add(self.limits.rename_interval_ms))
        {
            return Err(Renamed::Rename(RenameError::TooSoon));
        }
        let old_skel = skeleton(&acc.display);
        let new_skel = skeleton(display);
        if new_skel != old_skel
            && (!self.number_free(&new_skel, acc.number, now, &key)?
                || self.used_count(&new_skel, now)? >= u64::from(self.limits.max_owners))
        {
            return Err(Renamed::Rename(RenameError::Taken));
        }
        // The same hourly cap as for a registration: renaming into a name is a new owner too.
        if new_skel != old_skel && self.recent_owners(&new_skel, now)? >= u64::from(self.limits.name_per_hour) {
            return Err(Renamed::Rename(RenameError::NameBusy));
        }
        let tx = self.conn.transaction().map_err(StoreError::from)?;
        if new_skel != old_skel {
            // The old tag is quarantined; this key may take it back.
            tx.execute(
                "INSERT OR REPLACE INTO quarantine (skel, number, until_ms, holder) VALUES (?1, ?2, ?3, ?4)",
                params![
                    old_skel,
                    acc.number,
                    ms_to_sql(now.saturating_add(self.limits.quarantine_ms)),
                    key.as_slice()
                ],
            )
            .map_err(StoreError::from)?;
            tx.execute(
                "DELETE FROM quarantine WHERE skel = ?1 AND number = ?2",
                params![new_skel, acc.number],
            )
            .map_err(StoreError::from)?;
        }
        tx.execute(
            "UPDATE accounts SET display = ?1, display_skel = ?2, renamed_ms = ?3 WHERE key = ?4",
            params![display, new_skel, ms_to_sql(now), key.as_slice()],
        )
        .map_err(StoreError::from)?;
        tx.commit().map_err(StoreError::from)?;
        Ok(Tag { name: display.to_string(), number: acc.number })
    }

    fn delete_key(&mut self, key: [u8; 32], now: u64) -> Result<bool, StoreError> {
        self.remove_account(key, now, true)
    }

    /// Delete never-used accounts older than `unused_account_ttl_days` (at most 1000 per call).
    /// No quarantine: the tag never authenticated anything, nobody can know it as a friend.
    fn expire_unused(&mut self, now: u64) -> Result<usize, StoreError> {
        let cutoff = now.saturating_sub(self.limits.unused_ttl_ms);
        let mut keys: Vec<[u8; 32]> = {
            let mut st = self.conn.prepare(
                "SELECT key FROM accounts WHERE used = 0 AND created_ms < ?1 LIMIT 1000",
            )?;
            let rows = st.query_map([ms_to_sql(cutoff)], |r| r.get::<_, Vec<u8>>(0))?;
            let mut out = Vec::new();
            for r in rows {
                if let Some(k) = blob32(&r?) {
                    out.push(k);
                }
            }
            out
        };
        // A key that made its first request after the read above is no longer unused in memory
        // (the store mark follows): keep it.
        {
            let unused = self.cache.unused.read().unwrap_or_else(PoisonError::into_inner);
            keys.retain(|k| unused.contains(k));
        }
        // One transaction for the batch: the writer is held once, not once per account.
        let tx = self.conn.transaction()?;
        for k in &keys {
            delete_account_rows(&tx, k, None, now, 0)?;
        }
        tx.commit()?;
        for k in &keys {
            self.cache.drop_key(k);
            self.cache.set_muted(*k, None);
        }
        self.cache.expired_unused.fetch_add(
            u64::try_from(keys.len()).unwrap_or(u64::MAX),
            std::sync::atomic::Ordering::Relaxed,
        );
        Ok(keys.len())
    }

    /// Remove everything about `key` (see [`Store::delete_key`]); its number is quarantined only
    /// if `quarantine`.
    fn remove_account(
        &mut self,
        key: [u8; 32],
        now: u64,
        quarantine: bool,
    ) -> Result<bool, StoreError> {
        let acc = self.account(&key)?;
        let tx = self.conn.transaction()?;
        let q = if quarantine { acc.as_ref() } else { None };
        delete_account_rows(&tx, &key, q, now, self.limits.quarantine_ms)?;
        tx.commit()?;
        self.cache.drop_key(&key);
        self.cache.set_muted(key, None);
        Ok(acc.is_some())
    }

    /// Ban (`until` = when it ends, `None` = permanent) or lift the ban of `key`; a lifted ban
    /// also lifts a mute. The cache follows at once.
    pub(crate) fn set_ban(&mut self, key: [u8; 32], banned: bool, now: u64) -> Result<(), StoreError> {
        self.set_ban_until(key, banned, now, None, 0)
    }

    pub(crate) fn set_ban_until(
        &mut self,
        key: [u8; 32],
        banned: bool,
        now: u64,
        until: Option<u64>,
        reason: u8,
    ) -> Result<(), StoreError> {
        if banned {
            self.ban_key(key, now, until, reason, None)
        } else {
            self.unban_key(key, now, None)
        }
    }

    /// A moderator's ban, with its audit row, in one transaction. A ban never shortens an
    /// earlier one: permanent stays permanent, otherwise the later end wins (an ended ban that
    /// is still in the table is replaced). It marks `now` as the key's last action (earlier
    /// reports no longer count) and clears "needs review".
    pub(crate) fn ban_key(
        &mut self,
        key: [u8; 32],
        now: u64,
        until: Option<u64>,
        reason: u8,
        audit: Option<(&str, &str, &str)>,
    ) -> Result<(), StoreError> {
        let tx = self.conn.unchecked_transaction()?;
        tx.execute(
            "DELETE FROM bans WHERE key = ?1 AND until_ms IS NOT NULL AND until_ms <= ?2",
            params![key.as_slice(), ms_to_sql(now)],
        )?;
        tx.execute(
            "INSERT INTO bans (key, created_ms, until_ms, reason) VALUES (?1, ?2, ?3, ?4) \
             ON CONFLICT (key) DO UPDATE SET reason = CASE \
                 WHEN bans.until_ms IS NULL OR (excluded.until_ms IS NOT NULL AND excluded.until_ms <= bans.until_ms) \
                 THEN bans.reason ELSE excluded.reason END, until_ms = CASE \
                 WHEN bans.until_ms IS NULL OR excluded.until_ms IS NULL THEN NULL \
                 WHEN excluded.until_ms > bans.until_ms THEN excluded.until_ms \
                 ELSE bans.until_ms END",
            params![key.as_slice(), ms_to_sql(now), until.map(ms_to_sql), reason],
        )?;
        self.touch_state(&key, now)?;
        if let Some((action, operator, detail)) = audit {
            self.audit(action, &key, now, operator, detail)?;
        }
        tx.commit()?;
        self.cache.set_banned(key, true);
        Ok(())
    }

    /// Lift the ban and any mute of `key` (also the "needs review" mark), with an audit row,
    /// in one transaction; earlier reports stop counting.
    pub(crate) fn unban_key(
        &mut self,
        key: [u8; 32],
        now: u64,
        audit: Option<(&str, &str, &str)>,
    ) -> Result<(), StoreError> {
        let tx = self.conn.unchecked_transaction()?;
        tx.execute("DELETE FROM bans WHERE key = ?1", [key.as_slice()])?;
        tx.execute("DELETE FROM mutes WHERE key = ?1", [key.as_slice()])?;
        self.touch_state(&key, now)?;
        if let Some((action, operator, detail)) = audit {
            self.audit(action, &key, now, operator, detail)?;
        }
        tx.commit()?;
        self.cache.set_banned(key, false);
        self.cache.set_muted(key, None);
        Ok(())
    }
}

/// Internal error of `assign_tag`: a refusal, or a store failure (answered as unavailable).
enum Assign {
    Tag(TagError),
    Store,
}

impl From<StoreError> for Assign {
    fn from(_: StoreError) -> Self {
        Self::Store
    }
}

/// Internal error of `rename`.
enum Renamed {
    Rename(RenameError),
    Store,
}

impl From<StoreError> for Renamed {
    fn from(_: StoreError) -> Self {
        Self::Store
    }
}

/// Why a friends operation was refused. The HTTP answers are generic (see [`crate::friends`]):
/// `NotFound` covers an unknown tag, yourself, a block in either direction, a request that was
/// never sent and a full inbox on the other side, so none of those can be told apart.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FriendError {
    /// Generic "no such tag / nothing to accept".
    NotFound,
    /// The sending key is younger than the new-key wait.
    TooNew,
    /// A limit of the caller's own (friends, requests sent, blocks) is reached.
    Limit,
    /// The store failed.
    Unavailable,
}

impl From<rusqlite::Error> for FriendError {
    fn from(_: rusqlite::Error) -> Self {
        Self::Unavailable
    }
}

impl From<StoreError> for FriendError {
    fn from(_: StoreError) -> Self {
        Self::Unavailable
    }
}

/// A key's own tag and the friends to tell that it came online.
pub type OnlineTargets = (Tag, Vec<[u8; 32]>);

/// What a friend request did.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RequestOutcome {
    /// A new request was recorded.
    Created,
    /// The request was open already (nothing changed).
    AlreadyPending,
    /// The two were friends already (nothing changed).
    AlreadyFriends,
    /// The other side had asked first: they are friends now.
    BecameFriends,
}

/// Whether unlinking two keys starts a request cooldown for the other side.
#[derive(Clone, Copy)]
enum Cool {
    /// Only if `t` had an open request to `me` (a decline).
    IfRequested,
    /// Always (a block).
    Always,
}

/// The two keys of a friendship in storage order.
fn pair<'a>(a: &'a [u8; 32], b: &'a [u8; 32]) -> (&'a [u8; 32], &'a [u8; 32]) {
    if a <= b { (a, b) } else { (b, a) }
}

/// Friends and blocks. Every method is one job on the writer; the HTTP layer never reads
/// SQLite any other way.
impl Db {
    fn request_cutoff(&self, now: u64) -> u64 {
        now.saturating_sub(self.limits.request_ttl_ms)
    }

    pub(crate) fn count(&self, sql: &str, p: impl rusqlite::Params) -> Result<u32, rusqlite::Error> {
        let n: i64 = self.conn.query_row(sql, p, |r| r.get(0))?;
        Ok(u32::try_from(n).unwrap_or(u32::MAX))
    }

    /// The key holding the tag `name#number` (matched by name skeleton, like the tag itself).
    ///
    /// # Errors
    /// SQLite errors.
    pub fn key_of_tag(&self, name: &str, number: u16) -> Result<Option<[u8; 32]>, rusqlite::Error> {
        let k: Option<Vec<u8>> = self
            .conn
            .query_row(
                "SELECT key FROM accounts WHERE display_skel = ?1 AND number = ?2",
                params![skeleton(name), number],
                |r| r.get(0),
            )
            .optional()?;
        Ok(k.and_then(|k| blob32(&k)))
    }

    fn blocked_either(&self, a: &[u8; 32], b: &[u8; 32]) -> Result<bool, rusqlite::Error> {
        Ok(self.count(
            "SELECT COUNT(*) FROM blocks WHERE (blocker = ?1 AND blocked = ?2) OR (blocker = ?2 AND blocked = ?1)",
            params![a.as_slice(), b.as_slice()],
        )? > 0)
    }

    fn are_friends(&self, a: &[u8; 32], b: &[u8; 32]) -> Result<bool, rusqlite::Error> {
        let (lo, hi) = pair(a, b);
        Ok(self.count(
            "SELECT COUNT(*) FROM friends WHERE a = ?1 AND b = ?2",
            params![lo.as_slice(), hi.as_slice()],
        )? > 0)
    }

    fn friend_count(&self, k: &[u8; 32]) -> Result<u32, rusqlite::Error> {
        self.count("SELECT COUNT(*) FROM friends WHERE a = ?1 OR b = ?1", [k.as_slice()])
    }

    fn pending(&self, from: &[u8; 32], to: &[u8; 32], now: u64) -> Result<bool, rusqlite::Error> {
        Ok(self.count(
            "SELECT COUNT(*) FROM requests WHERE from_key = ?1 AND to_key = ?2 AND created_ms > ?3",
            params![from.as_slice(), to.as_slice(), ms_to_sql(self.request_cutoff(now))],
        )? > 0)
    }

    /// The other side of a request or accept: any tag that exists, is not `me` and is not
    /// blocked in either direction; everything else is the same `NotFound`.
    fn target(&self, me: &[u8; 32], name: &str, number: u16) -> Result<[u8; 32], FriendError> {
        match self.key_of_tag(name, number)? {
            Some(t) if t != *me && !self.cache.banned(&t) && !self.blocked_either(me, &t)? => Ok(t),
            _ => Err(FriendError::NotFound),
        }
    }

    /// Make `me` and `t` friends (each side within its cap) and drop the requests between them.
    fn befriend(&mut self, me: &[u8; 32], t: &[u8; 32], now: u64) -> Result<(), FriendError> {
        if self.friend_count(me)? >= self.limits.max_friends {
            return Err(FriendError::Limit);
        }
        if self.friend_count(t)? >= self.limits.max_friends {
            return Err(FriendError::NotFound);
        }
        let (lo, hi) = pair(me, t);
        let tx = self.conn.transaction()?;
        tx.execute(
            "DELETE FROM requests WHERE (from_key = ?1 AND to_key = ?2) OR (from_key = ?2 AND to_key = ?1)",
            params![lo.as_slice(), hi.as_slice()],
        )?;
        tx.execute(
            "INSERT OR IGNORE INTO friends (a, b, created_ms) VALUES (?1, ?2, ?3)",
            params![lo.as_slice(), hi.as_slice(), ms_to_sql(now)],
        )?;
        tx.commit()?;
        Ok(())
    }

    /// `me` asks `name#number` to be friends. A key younger than the new-key wait cannot ask;
    /// if the other side already asked, they become friends.
    ///
    /// # Errors
    /// [`FriendError`].
    pub fn friend_request(&mut self, me: [u8; 32], name: &str, number: u16, now: u64) -> Result<RequestOutcome, FriendError> {
        let acc = self.account(&me)?.ok_or(FriendError::NotFound)?;
        if now < acc.created_ms.saturating_add(self.limits.new_key_wait_ms) {
            return Err(FriendError::TooNew);
        }
        let t = self.target(&me, name, number)?;
        if self.are_friends(&me, &t)? {
            return Ok(RequestOutcome::AlreadyFriends);
        }
        if self.pending(&t, &me, now)? {
            self.befriend(&me, &t, now)?;
            return Ok(RequestOutcome::BecameFriends);
        }
        if self.pending(&me, &t, now)? {
            return Ok(RequestOutcome::AlreadyPending);
        }
        // A cooldown after a decline, removal or block, and the daily cap of the target: both
        // are told like an unknown tag (the sender must not learn the target's state).
        if self.count(
            "SELECT COUNT(*) FROM request_cooldowns WHERE from_key = ?1 AND to_key = ?2 AND until_ms > ?3",
            params![me.as_slice(), t.as_slice(), ms_to_sql(now)],
        )? > 0
        {
            return Err(FriendError::NotFound);
        }
        let day = ms_to_sql(now / MS_PER_DAY);
        if self.count(
            "SELECT COALESCE(SUM(n), 0) FROM request_daily WHERE to_key = ?1 AND day = ?2",
            params![t.as_slice(), day],
        )? >= self.limits.per_target_day
        {
            return Err(FriendError::NotFound);
        }
        let cutoff = ms_to_sql(self.request_cutoff(now));
        if self.count(
            "SELECT COUNT(*) FROM requests WHERE from_key = ?1 AND created_ms > ?2",
            params![me.as_slice(), cutoff],
        )? >= self.limits.max_sent
            || self.friend_count(&me)? >= self.limits.max_friends
        {
            return Err(FriendError::Limit);
        }
        // A full inbox is told like an unknown tag: it must not show that the tag exists.
        if self.count(
            "SELECT COUNT(*) FROM requests WHERE to_key = ?1 AND created_ms > ?2",
            params![t.as_slice(), cutoff],
        )? >= self.limits.max_received
        {
            return Err(FriendError::NotFound);
        }
        let tx = self.conn.transaction()?;
        tx.execute(
            "INSERT OR REPLACE INTO requests (from_key, to_key, created_ms) VALUES (?1, ?2, ?3)",
            params![me.as_slice(), t.as_slice(), ms_to_sql(now)],
        )?;
        tx.execute(
            "INSERT INTO request_daily (to_key, day, n) VALUES (?1, ?2, 1) \
             ON CONFLICT (to_key, day) DO UPDATE SET n = n + 1",
            params![t.as_slice(), day],
        )?;
        tx.commit()?;
        Ok(RequestOutcome::Created)
    }

    /// `me` accepts the open request from `name#number`.
    ///
    /// # Errors
    /// [`FriendError`].
    pub fn friend_accept(&mut self, me: [u8; 32], name: &str, number: u16, now: u64) -> Result<(), FriendError> {
        let t = self.target(&me, name, number)?;
        if !self.pending(&t, &me, now)? {
            return Err(FriendError::NotFound);
        }
        self.befriend(&me, &t, now)
    }

    /// End a friendship and cancel or decline requests either way. Never fails for a missing
    /// tag, friendship or request (idempotent, and it says nothing about the tag).
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn friend_remove(&mut self, me: [u8; 32], name: &str, number: u16, now: u64) -> Result<(), FriendError> {
        let Some(t) = self.key_of_tag(name, number)? else { return Ok(()) };
        // Declining an open request from `t` starts the cooldown for `t`.
        self.unlink(&me, &t, now, Cool::IfRequested)
    }

    fn unlink(&mut self, me: &[u8; 32], t: &[u8; 32], now: u64, cool: Cool) -> Result<(), FriendError> {
        let (lo, hi) = pair(me, t);
        let until = ms_to_sql(now.saturating_add(self.limits.cooldown_ms));
        let tx = self.conn.transaction()?;
        match cool {
            Cool::IfRequested => {
                tx.execute(
                    "INSERT OR REPLACE INTO request_cooldowns (from_key, to_key, until_ms) \
                     SELECT from_key, to_key, ?3 FROM requests WHERE from_key = ?1 AND to_key = ?2",
                    params![t.as_slice(), me.as_slice(), until],
                )?;
            }
            Cool::Always => {
                tx.execute(
                    "INSERT OR REPLACE INTO request_cooldowns (from_key, to_key, until_ms) VALUES (?1, ?2, ?3)",
                    params![t.as_slice(), me.as_slice(), until],
                )?;
            }
        }
        tx.execute(
            "DELETE FROM friends WHERE a = ?1 AND b = ?2",
            params![lo.as_slice(), hi.as_slice()],
        )?;
        tx.execute(
            "DELETE FROM presence_hidden WHERE (owner = ?1 AND friend = ?2) OR (owner = ?2 AND friend = ?1)",
            params![lo.as_slice(), hi.as_slice()],
        )?;
        tx.execute(
            "DELETE FROM requests WHERE (from_key = ?1 AND to_key = ?2) OR (from_key = ?2 AND to_key = ?1)",
            params![lo.as_slice(), hi.as_slice()],
        )?;
        tx.commit()?;
        Ok(())
    }

    /// Block `name#number`: removes the friendship and requests both ways and starts a cooldown
    /// for the blocked key. An unknown tag or your own is a no-op `Ok`, and a full block list
    /// answers `Limit` for any tag that is not already blocked, so nothing here tells which tags
    /// exist.
    ///
    /// # Errors
    /// [`FriendError::Limit`], [`FriendError::Unavailable`].
    pub fn friend_block(&mut self, me: [u8; 32], name: &str, number: u16, now: u64) -> Result<(), FriendError> {
        let t = self.key_of_tag(name, number)?.filter(|t| *t != me);
        let full = self.count("SELECT COUNT(*) FROM blocks WHERE blocker = ?1", [me.as_slice()])? >= self.limits.max_blocks;
        let already = match &t {
            Some(t) => self.count(
                "SELECT COUNT(*) FROM blocks WHERE blocker = ?1 AND blocked = ?2",
                params![me.as_slice(), t.as_slice()],
            )? > 0,
            None => false,
        };
        if full && !already {
            return Err(FriendError::Limit);
        }
        let Some(t) = t else { return Ok(()) };
        if !already {
            self.conn.execute(
                "INSERT INTO blocks (blocker, blocked, created_ms) VALUES (?1, ?2, ?3)",
                params![me.as_slice(), t.as_slice(), ms_to_sql(now)],
            )?;
        }
        self.unlink(&me, &t, now, Cool::Always)
    }

    /// Drop every open request to `me` (no block slots used) and start a cooldown for each
    /// sender. Returns how many were open.
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn friend_clear_requests(&mut self, me: [u8; 32], now: u64) -> Result<u32, FriendError> {
        let until = ms_to_sql(now.saturating_add(self.limits.cooldown_ms));
        let cutoff = ms_to_sql(self.request_cutoff(now));
        let tx = self.conn.transaction()?;
        tx.execute(
            "INSERT OR REPLACE INTO request_cooldowns (from_key, to_key, until_ms) \
             SELECT from_key, to_key, ?2 FROM requests WHERE to_key = ?1 AND created_ms > ?3",
            params![me.as_slice(), until, cutoff],
        )?;
        let live: i64 = tx.query_row(
            "SELECT COUNT(*) FROM requests WHERE to_key = ?1 AND created_ms > ?2",
            params![me.as_slice(), cutoff],
            |r| r.get(0),
        )?;
        tx.execute("DELETE FROM requests WHERE to_key = ?1", [me.as_slice()])?;
        tx.commit()?;
        Ok(u32::try_from(live).unwrap_or(u32::MAX))
    }

    /// Lift a block. Idempotent; says nothing about the tag.
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn friend_unblock(&mut self, me: [u8; 32], name: &str, number: u16) -> Result<(), FriendError> {
        let Some(t) = self.key_of_tag(name, number)? else { return Ok(()) };
        self.conn.execute(
            "DELETE FROM blocks WHERE blocker = ?1 AND blocked = ?2",
            params![me.as_slice(), t.as_slice()],
        )?;
        Ok(())
    }

    /// `me` hides (`hidden`) from or shows itself again to the friend `name#number`. Hiding is
    /// only for a friend that is not blocked either way (anything else is `NotFound`, like an
    /// unknown tag); showing again is idempotent and says nothing about the tag.
    ///
    /// # Errors
    /// [`FriendError::NotFound`], [`FriendError::Unavailable`].
    pub fn friend_hide(&mut self, me: [u8; 32], name: &str, number: u16, hidden: bool) -> Result<(), FriendError> {
        let t = self.key_of_tag(name, number)?;
        if !hidden {
            if let Some(t) = t {
                self.conn.execute(
                    "DELETE FROM presence_hidden WHERE owner = ?1 AND friend = ?2",
                    params![me.as_slice(), t.as_slice()],
                )?;
            }
            return Ok(());
        }
        match t {
            Some(t) if t != me && self.are_friends(&me, &t)? && !self.blocked_either(&me, &t)? => {
                self.conn.execute(
                    "INSERT OR IGNORE INTO presence_hidden (owner, friend) VALUES (?1, ?2)",
                    params![me.as_slice(), t.as_slice()],
                )?;
                Ok(())
            }
            _ => Err(FriendError::NotFound),
        }
    }

    /// The keys that hide from `viewer` (their owners showed themselves offline to it).
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn hidden_from(&self, viewer: [u8; 32]) -> Result<HashSet<[u8; 32]>, FriendError> {
        let mut st = self
            .conn
            .prepare("SELECT owner FROM presence_hidden WHERE friend = ?1")?;
        let rows = st.query_map([viewer.as_slice()], |r| r.get::<_, Vec<u8>>(0))?;
        let mut out = HashSet::new();
        for row in rows {
            if let Some(k) = blob32(&row?) {
                out.insert(k);
            }
        }
        Ok(out)
    }

    /// Whom to tell that `me` came online: its own tag and its unblocked, unbanned friends that
    /// `me` has not hidden from. `None` for an unknown key.
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn online_targets(&self, me: [u8; 32]) -> Result<Option<OnlineTargets>, FriendError> {
        let Some(acc) = self.account(&me)? else { return Ok(None) };
        let mut st = self
            .conn
            .prepare("SELECT friend FROM presence_hidden WHERE owner = ?1")?;
        let rows = st.query_map([me.as_slice()], |r| r.get::<_, Vec<u8>>(0))?;
        let mut hidden = HashSet::new();
        for row in rows {
            if let Some(k) = blob32(&row?) {
                hidden.insert(k);
            }
        }
        let friends = self
            .friends_of(me)?
            .into_iter()
            .map(|(k, _)| k)
            .filter(|k| !hidden.contains(k) && !self.cache.banned(k))
            .collect();
        Ok(Some((acc.tag(), friends)))
    }

    /// The key behind `name#number` and the tag of `me`: who an event about `me` goes to, and
    /// what it says.
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn event_peer(&self, me: [u8; 32], name: &str, number: u16) -> Result<Option<([u8; 32], Tag)>, FriendError> {
        let (Some(t), Some(acc)) = (self.key_of_tag(name, number)?, self.account(&me)?) else {
            return Ok(None);
        };
        Ok(Some((t, acc.tag())))
    }

    /// How `me` and `other` stand: `(friends, blocked either way)`. For the party finder.
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn relation(&self, me: &[u8; 32], other: &[u8; 32]) -> Result<(bool, bool), FriendError> {
        Ok((self.are_friends(me, other)?, self.blocked_either(me, other)?))
    }

    /// The keys `me` blocked or that blocked `me`.
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn blocked_keys(&self, me: [u8; 32]) -> Result<HashSet<[u8; 32]>, FriendError> {
        let mut st = self.conn.prepare(
            "SELECT blocked FROM blocks WHERE blocker = ?1 UNION SELECT blocker FROM blocks WHERE blocked = ?1",
        )?;
        let rows = st.query_map([me.as_slice()], |r| r.get::<_, Vec<u8>>(0))?;
        let mut out = HashSet::new();
        for row in rows {
            if let Some(k) = blob32(&row?) {
                out.insert(k);
            }
        }
        Ok(out)
    }

    /// The tag of `me`, if it is registered.
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn tag_of(&self, me: [u8; 32]) -> Result<Option<Tag>, FriendError> {
        Ok(self.account(&me)?.map(|a| a.tag()))
    }

    /// The friends of `me` (key and tag), without anyone who blocked or is blocked by `me`.
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn friends_of(&self, me: [u8; 32]) -> Result<Vec<([u8; 32], Tag)>, FriendError> {
        let mut st = self.conn.prepare(
            "SELECT acc.key, acc.display, acc.number FROM ( \
                 SELECT b AS o FROM friends WHERE a = ?1 UNION ALL SELECT a AS o FROM friends WHERE b = ?1) f \
             JOIN accounts acc ON acc.key = f.o \
             WHERE NOT EXISTS (SELECT 1 FROM blocks \
                 WHERE (blocker = ?1 AND blocked = f.o) OR (blocker = f.o AND blocked = ?1)) \
             ORDER BY acc.display_skel, acc.number",
        )?;
        let rows = st.query_map([me.as_slice()], |r| {
            Ok((r.get::<_, Vec<u8>>(0)?, r.get::<_, String>(1)?, r.get::<_, i64>(2)?))
        })?;
        let mut out = Vec::new();
        for row in rows {
            let (k, name, n) = row?;
            if let (Some(k), Ok(number)) = (blob32(&k), u16::try_from(n)) {
                out.push((k, Tag { name, number }));
            }
        }
        Ok(out)
    }

    /// Open requests `(incoming, outgoing)` of `me` as tags, live ones only and without blocked
    /// keys.
    ///
    /// # Errors
    /// [`FriendError::Unavailable`].
    pub fn requests_of(&self, me: [u8; 32], now: u64) -> Result<(Vec<Tag>, Vec<Tag>), FriendError> {
        let cutoff = ms_to_sql(self.request_cutoff(now));
        let run = |sql: &str| -> Result<Vec<Tag>, FriendError> {
            let mut st = self.conn.prepare(sql)?;
            let rows = st.query_map(params![me.as_slice(), cutoff], |r| {
                Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?))
            })?;
            let mut out = Vec::new();
            for row in rows {
                let (name, n) = row?;
                if let Ok(number) = u16::try_from(n) {
                    out.push(Tag { name, number });
                }
            }
            Ok(out)
        };
        let blocked = "NOT EXISTS (SELECT 1 FROM blocks \
             WHERE (blocker = ?1 AND blocked = acc.key) OR (blocker = acc.key AND blocked = ?1))";
        let incoming = run(&format!(
            "SELECT acc.display, acc.number FROM requests r JOIN accounts acc ON acc.key = r.from_key \
             WHERE r.to_key = ?1 AND r.created_ms > ?2 AND {blocked} ORDER BY r.created_ms, acc.number"
        ))?;
        let outgoing = run(&format!(
            "SELECT acc.display, acc.number FROM requests r JOIN accounts acc ON acc.key = r.to_key \
             WHERE r.from_key = ?1 AND r.created_ms > ?2 AND {blocked} ORDER BY r.created_ms, acc.number"
        ))?;
        Ok((incoming, outgoing))
    }
}
