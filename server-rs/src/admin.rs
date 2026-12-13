//! The moderation command line: `skypc-server [--config <file>] admin <command>`.
//!
//! It is local only: it opens the SQLite file named by the config's `store_path` through the
//! same [`Store`] code as the server, so there is no admin endpoint on any socket. It may run
//! while the server runs (WAL mode; a write waits up to 5 s for the writer lock). Nothing it
//! reads or prints is an address: none is ever stored. A ban or unban reaches the running
//! server's cache at its next sweep (at most 30 s later); the server then refuses the key at
//! authentication and the finder closes its rooms and kicks its members in the same sweep.
//!
//! | Command | Effect |
//! | --- | --- |
//! | `ban <tag\|keyid> [--days N] [--reason code]` | ban (permanent without `--days`; never shortens an existing longer or permanent ban); `code` is a number or name from [`crate::moderation::REASONS`] |
//! | `unban <tag\|keyid>` | lift the ban and any mute; reports made before now no longer count |
//! | `list-reports [--tag <tag> \| --pending]` | the newest 200 reports (key ids, reason, time), of one tag, or only of keys marked "needs review"; first line `needs_review_count: N` |
//! | `dismiss <tag\|keyid>` | the reports about the key were wrong: earlier reports stop counting, the mute and the review mark go, audited as `dismiss` |
//! | `unmute <tag\|keyid>` | lift the mute only (the reports keep counting, the review mark stays), audited as `unmute` |
//! | `show <tag\|keyid>` | account, ban, mute, reports and audit entries of one key |
//! | `backup <path>` | write a consistent copy of the store to a new file `path` (mode 0600; its parent directory is created, mode 0700, if missing; refused if `path` exists) with SQLite's `VACUUM INTO`, safe while the server runs |
//! | `purge-expired` | remove what has expired now (reports, ended bans and mutes, old audit rows) |
//!
//! A target is a tag (`Name#1234`), a 16-digit key id or a 64-digit public key (lowercase hex).
//! A key id also finds keys that deleted their account, through their reports and bans. Every
//! `ban` and `unban` writes a row to `admin_actions` with the config's `admin_label` as the only
//! operator identity.
use std::fmt::Write as _;

use rusqlite::OptionalExtension;

use crate::auth::{hex_array, key_id};
use crate::friends::parse_tag;
use crate::moderation::{reason_code, reason_name};
use crate::store::{Db, MS_PER_DAY, Store, StoreError, blob32, ms_from_sql, ms_to_sql};

/// Reports `list-reports` prints at most.
const LIST_MAX: u32 = 200;
/// Longest ban `--days` accepts.
const DAYS_MAX: u32 = 3650;

const USAGE: &str = "usage: skypc-server [--config <file>] admin <command>
  ban <tag|keyid> [--days N] [--reason code]
  unban <tag|keyid>
  list-reports [--tag <tag> | --pending]
  dismiss <tag|keyid>
  unmute <tag|keyid>
  show <tag|keyid>
  backup <path>
  purge-expired";

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn secs(ms: u64) -> u64 {
    ms / 1000
}

/// Run one admin command (`args` start after `admin`) and return what to print.
///
/// # Errors
/// A message for the operator (bad usage, unknown target, store failure).
pub fn run(args: &[String], store: &Store, label: &str, now: u64) -> Result<String, String> {
    let args = args.to_vec();
    let label = label.to_string();
    store
        .call(move |db| exec(db, &args, &label, now))
        .map_err(|e| e.to_string())?
}

fn exec(db: &mut Db, args: &[String], label: &str, now: u64) -> Result<String, String> {
    let usage = || USAGE.to_string();
    let Some((cmd, rest)) = args.split_first() else { return Err(usage()) };
    match cmd.as_str() {
        "ban" => {
            let (target, flags) = rest.split_first().ok_or_else(usage)?;
            let (mut days, mut reason) = (None, 0u8);
            let mut it = flags.iter();
            while let Some(f) = it.next() {
                let v = it.next().ok_or_else(|| format!("{f} needs a value"))?;
                match f.as_str() {
                    "--days" => {
                        let n: u32 = v.parse().map_err(|_| "--days must be a number".to_string())?;
                        if !(1..=DAYS_MAX).contains(&n) {
                            return Err(format!("--days must be 1 to {DAYS_MAX}"));
                        }
                        days = Some(n);
                    }
                    "--reason" => reason = reason_code(v).ok_or_else(|| format!("unknown reason '{v}'"))?,
                    _ => return Err(usage()),
                }
            }
            let key = resolve(db, target)?;
            let until = days.map(|d| now.saturating_add(u64::from(d) * MS_PER_DAY));
            let detail = format!("reason={reason} until={}", until.map_or("permanent".to_string(), |u| secs(u).to_string()));
            db.ban_key(key, now, until, reason, Some(("ban", label, &detail))).map_err(|e| e.to_string())?;
            // A ban never shortens an earlier one: say what holds now.
            let held = match db.ban_state(&key, now).map_err(|e| e.to_string())? {
                Some(None) | None => "permanent".to_string(),
                Some(Some(u)) => format!("until {}", secs(u)),
            };
            Ok(format!("banned {} ({held})\n", hex(&key_id(&key))))
        }
        "unban" => {
            let [target] = rest else { return Err(usage()) };
            let key = resolve(db, target)?;
            let was = db.ban_state(&key, now).map_err(|e| e.to_string())?.is_some();
            db.unban_key(key, now, Some(("unban", label, ""))).map_err(|e| e.to_string())?;
            Ok(format!("unbanned {}{}\n", hex(&key_id(&key)), if was { "" } else { " (was not banned)" }))
        }
        "list-reports" => {
            let (filter, pending) = match rest {
                [] => (None, false),
                [f] if f == "--pending" => (None, true),
                [f, t] if f == "--tag" => (Some(resolve(db, t)?), false),
                _ => return Err(usage()),
            };
            list_reports(db, filter, pending).map_err(|e| e.to_string())
        }
        "dismiss" => {
            let [target] = rest else { return Err(usage()) };
            let key = resolve(db, target)?;
            db.dismiss_key(key, now, label).map_err(|e| e.to_string())?;
            Ok(format!("dismissed {}\n", hex(&key_id(&key))))
        }
        "unmute" => {
            let [target] = rest else { return Err(usage()) };
            let key = resolve(db, target)?;
            db.unmute_key(key, now, label).map_err(|e| e.to_string())?;
            Ok(format!("unmuted {}\n", hex(&key_id(&key))))
        }
        "show" => {
            let [target] = rest else { return Err(usage()) };
            let key = resolve(db, target)?;
            show(db, &key, now).map_err(|e| e.to_string())
        }
        "backup" => {
            let [path] = rest else { return Err(usage()) };
            backup(db, std::path::Path::new(path))
        }
        "purge-expired" => {
            if !rest.is_empty() {
                return Err(usage());
            }
            let s = db.sweep(now).map_err(|e| e.to_string())?;
            Ok(format!(
                "purged: {} reports, {} bans, {} mutes, {} audit rows\n",
                s.reports, s.bans, s.mutes, s.audit
            ))
        }
        _ => Err(usage()),
    }
}

/// Write a consistent copy of the store to the new file `path` (mode 0600). `VACUUM INTO` reads
/// one snapshot, so the copy is consistent while the server writes; the file is created here
/// first (exclusively, owner-only) because SQLite accepts an existing empty file.
fn backup(db: &Db, path: &std::path::Path) -> Result<String, String> {
    use std::os::unix::fs::{DirBuilderExt as _, OpenOptionsExt as _};
    let text = path.to_str().ok_or_else(|| "the path must be valid UTF-8".to_string())?;
    // A missing parent directory is made (mode 0700): the container image has no shell to mkdir with.
    if let Some(dir) = path.parent().filter(|d| !d.as_os_str().is_empty() && !d.exists()) {
        std::fs::DirBuilder::new()
            .recursive(true)
            .mode(0o700)
            .create(dir)
            .map_err(|e| format!("cannot create {}: {e}", dir.display()))?;
    }
    std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(0o600)
        .open(path)
        .map_err(|e| format!("cannot create {text}: {e} (the target must not exist)"))?;
    let done = db.conn().execute("VACUUM INTO ?1", [text]);
    if let Err(e) = done {
        let _ = std::fs::remove_file(path);
        return Err(format!("backup failed: {e}"));
    }
    let size = std::fs::metadata(path).map_or(0, |m| m.len());
    Ok(format!("backup written: {text} ({size} bytes)\n"))
}

/// A tag, key id or public key to a key.
fn resolve(db: &Db, target: &str) -> Result<[u8; 32], String> {
    let unknown = || "no such tag or key".to_string();
    let sql = |e: rusqlite::Error| format!("store: {e}");
    if target.contains('#') {
        let (name, number) = parse_tag(target).ok_or_else(|| "not a tag (Name#1234)".to_string())?;
        return db.key_of_tag(name, number).map_err(sql)?.ok_or_else(unknown);
    }
    if let Some(k) = hex_array::<32>(target) {
        return Ok(k);
    }
    let Some(id) = hex_array::<8>(target) else {
        return Err("target must be a tag, a 16-digit key id or a 64-digit key".to_string());
    };
    let found: Option<Vec<u8>> = db
        .conn()
        .query_row("SELECT key FROM accounts WHERE key_id = ?1", [id.as_slice()], |r| r.get(0))
        .optional()
        .map_err(sql)?;
    if let Some(k) = found.as_deref().and_then(blob32) {
        return Ok(k);
    }
    // A key without an account (deleted): reports, bans and mutes still name it.
    let mut st = db
        .conn()
        .prepare("SELECT reported FROM reports UNION SELECT key FROM bans UNION SELECT key FROM mutes")
        .map_err(sql)?;
    let rows = st.query_map([], |r| r.get::<_, Vec<u8>>(0)).map_err(sql)?;
    for row in rows {
        if let Some(k) = blob32(&row.map_err(sql)?)
            && key_id(&k) == id
        {
            return Ok(k);
        }
    }
    Err(unknown())
}

/// `id` text of a key: its tag if it has an account, else its key id.
fn label_of(db: &Db, key: &[u8; 32]) -> String {
    let tag = db.tag_of(*key).ok().flatten();
    match tag {
        Some(t) => format!("{} {t}", hex(&key_id(key))),
        None => format!("{} (no account)", hex(&key_id(key))),
    }
}

fn list_reports(db: &Db, filter: Option<[u8; 32]>, pending: bool) -> Result<String, StoreError> {
    let mut st = db.conn().prepare(
        "SELECT id, reported, reporter, reason, created_ms FROM reports \
         WHERE (?1 IS NULL OR reported = ?1) \
         AND (?3 = 0 OR reported IN (SELECT key FROM mod_state WHERE review_ms IS NOT NULL)) \
         ORDER BY id DESC LIMIT ?2",
    )?;
    let rows = st.query_map(rusqlite::params![filter.as_ref().map(<[u8; 32]>::as_slice), LIST_MAX, i64::from(pending)], |r| {
        Ok((
            r.get::<_, i64>(0)?,
            r.get::<_, Vec<u8>>(1)?,
            r.get::<_, Vec<u8>>(2)?,
            r.get::<_, i64>(3)?,
            r.get::<_, i64>(4)?,
        ))
    })?;
    let mut out = format!("needs_review_count: {}\n", db.needs_review_count()?);
    let header = out.len();
    for row in rows {
        let (id, reported, reporter, reason, at) = row?;
        let (Some(reported), Some(reporter)) = (blob32(&reported), blob32(&reporter)) else { continue };
        let reason = u8::try_from(reason).ok().and_then(reason_name).unwrap_or("none");
        let _ = writeln!(
            out,
            "report {id} at={} reported={} reporter={} reason={reason}",
            secs(ms_from_sql(at)),
            label_of(db, &reported),
            hex(&key_id(&reporter)),
        );
    }
    if out.len() == header {
        out.push_str("no reports\n");
    }
    Ok(out)
}

fn show(db: &Db, key: &[u8; 32], now: u64) -> Result<String, StoreError> {
    let lim = db.limits.mod_limits;
    let mut out = String::new();
    let _ = writeln!(out, "key {}", hex(&key_id(key)));
    match db.tag_of(*key).ok().flatten() {
        Some(t) => {
            let created: i64 = db.conn().query_row("SELECT created_ms FROM accounts WHERE key = ?1", [key.as_slice()], |r| r.get(0))?;
            let _ = writeln!(out, "tag {t}, registered {}", secs(ms_from_sql(created)));
        }
        None => out.push_str("no account\n"),
    }
    let ban = match db.ban_state(key, now)? {
        None => "none".to_string(),
        Some(None) => "permanent".to_string(),
        Some(Some(u)) => format!("until {}", secs(u)),
    };
    let _ = writeln!(out, "ban {ban}");
    let mute: Option<i64> = db
        .conn()
        .query_row("SELECT until_ms FROM mutes WHERE key = ?1 AND until_ms > ?2", rusqlite::params![key.as_slice(), ms_to_sql(now)], |r| r.get(0))
        .optional()?;
    let _ = writeln!(out, "mute {}", mute.map_or("none".to_string(), |u| format!("until {}", secs(ms_from_sql(u)))));
    let total = db.count("SELECT COUNT(*) FROM reports WHERE reported = ?1", [key.as_slice()])?;
    let score = db.live_score(key, now)?;
    let filed = db.count("SELECT COUNT(*) FROM reports WHERE reporter = ?1", [key.as_slice()])?;
    let _ = writeln!(out, "reports about: {total} stored, weighted score {score} (mute at {}); filed by it: {filed}", lim.mute_threshold);
    let _ = writeln!(out, "needs review: {}", db.review_since(key)?.map_or("no".to_string(), |t| format!("since {}", secs(t))));
    let _ = writeln!(out, "needs_review_count: {}", db.needs_review_count()?);
    let mut st = db.conn().prepare(
        "SELECT action, at_ms, operator, detail FROM admin_actions WHERE target = ?1 ORDER BY id DESC LIMIT 20",
    )?;
    let rows = st.query_map([key.as_slice()], |r| {
        Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?, r.get::<_, String>(2)?, r.get::<_, String>(3)?))
    })?;
    for row in rows {
        let (action, at, operator, detail) = row?;
        let _ = writeln!(out, "action {action} at={} by={operator} {detail}", secs(ms_from_sql(at)));
    }
    Ok(out)
}
