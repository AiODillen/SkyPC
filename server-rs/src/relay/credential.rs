//! Resume credentials: how a room survives a relay restart without any room state on disk.
//!
//! While a member is connected the relay hands it a sealed CREDENTIAL ([`super::wire`]) and
//! refreshes it every half of `resume_credential_ttl_s` (10 minutes) and whenever the room's
//! roster changes. A credential is an HMAC with the server's resume secret, the only thing kept
//! on disk ([`load_or_create_secret`], a 0600 file, never logged):
//!
//! ```text
//! credential (48 bytes) = version 0x01 || slot u8 || guests u8 || flags u8 || zero 4
//!                         || expiry u64be (ms) || room 16 || mac 16
//! flags                 = bit 0: the room is a listing's room (re-linked to the host's listing)
//! mac = HMAC-SHA256(secret, "SKYPC-CRED\0" || credential[0..32] || key hash 32 || roster 100)[..16]
//! roster (100 bytes)    = n u8 (0..=3) || n x (slot u8 || key hash 32) || zero padding
//! ```
//!
//! The key hash is SHA-256 of the member's Ed25519 key (it is not in the credential: RESUME
//! carries the key and its signature). The host's credential (slot 0) binds the roster of the
//! guests connected when it was made; a guest's binds an empty roster.
//!
//! After a restart a RESUME with the **host's** credential recreates the finder room (same id,
//! same guest slots) after re-checking everything a new room needs: the key is registered and not
//! banned, the per-key and per-address room caps and `rooms_max` (the RESUME's source address),
//! and the host's blocks in the store (blocked roster members are dropped and stay out). Only the
//! roster's guests may then re-attach, each with its own credential, at its slot, for
//! [`RESERVE_MS`]; a guest's credential alone never creates a room. The host's RESUME also lists
//! the key hashes it kicked (signed, not MAC'd: it can only take guests out), and the relay sends
//! the host a fresh credential right after every KICK, so a kicked guest comes back neither with
//! an older host credential nor after a crash right after the kick. A credential carries no
//! authority beyond what its room had; a host can re-make a room it closed while its credential
//! lives (10 minutes), as it could make a new one. Revoke all of them by replacing the secret
//! file (and restarting).
use std::collections::HashSet;
use std::future::Future;
use std::io::{Read, Write};
use std::path::Path;
use std::pin::Pin;
use std::sync::Arc;

use hmac::{Hmac, KeyInit, Mac};
use sha2::Sha256;

use crate::finder::RoomId;
use crate::store::{Store, StoreCache};
use crate::{BanCheck, KeyLookup};

type HmacSha256 = Hmac<Sha256>;

/// Credential length.
pub const CRED_LEN: usize = 48;
/// Roster length: count, three entries of slot and key hash.
pub const ROSTER_LEN: usize = 1 + ROSTER_MAX * 33;
/// Guests a roster lists at most.
pub const ROSTER_MAX: usize = 3;
/// Credential format version.
pub const CRED_VERSION: u8 = 1;
/// Where the MAC starts.
pub const CRED_MAC_AT: usize = 32;
/// A recreated room keeps each roster guest's slot this long, milliseconds.
pub const RESERVE_MS: u64 = 60_000;
const DOMAIN: &[u8] = b"SKYPC-CRED\0";
/// Flags bit 0: a listing's room.
pub const FLAG_LISTING: u8 = 0x01;

/// A roster: the guests (slot, key hash) a host credential binds.
pub type Roster = [u8; ROSTER_LEN];
/// Key hashes a host's RESUME lists as kicked, at most.
pub const KICKED_MAX: usize = 8;
/// Kicked list length: count, [`KICKED_MAX`] key hashes.
pub const KICKED_LEN: usize = 1 + KICKED_MAX * 32;
/// A host's kicked list: `n u8 || n x key hash 32 || zero padding`.
pub type Kicked = [u8; KICKED_LEN];

/// Encode the newest [`KICKED_MAX`] of `hashes` (the last ones).
#[must_use]
pub fn kicked(hashes: &[[u8; 32]]) -> Kicked {
    let newest = hashes.get(hashes.len().saturating_sub(KICKED_MAX)..).unwrap_or_default();
    let mut out = [0u8; KICKED_LEN];
    for (k, kh) in newest.iter().enumerate() {
        for (o, b) in out.iter_mut().skip(1 + k * 32).zip(kh.iter()) {
            *o = *b;
        }
    }
    if let Some(n) = out.first_mut() {
        *n = u8::try_from(newest.len()).unwrap_or(0);
    }
    out
}

/// The key hashes of `k`; `None` if malformed (count above [`KICKED_MAX`], non-zero padding).
#[must_use]
pub fn kicked_entries(k: &Kicked) -> Option<Vec<[u8; 32]>> {
    let n = usize::from(*k.first()?);
    if n > KICKED_MAX || k.get(1 + n * 32..)?.iter().any(|&b| b != 0) {
        return None;
    }
    (0..n).map(|i| k.get(1 + i * 32..1 + (i + 1) * 32)?.try_into().ok()).collect()
}

/// Encode `entries` (at most [`ROSTER_MAX`], sorted by slot); `None` if there are too many.
#[must_use]
pub fn roster(entries: &[(u8, [u8; 32])]) -> Option<Roster> {
    if entries.len() > ROSTER_MAX {
        return None;
    }
    let mut sorted = entries.to_vec();
    sorted.sort_unstable_by_key(|e| e.0);
    let mut out = [0u8; ROSTER_LEN];
    let mut i = 1;
    for (slot, kh) in &sorted {
        for (o, b) in out.iter_mut().skip(i).zip(std::iter::once(slot).chain(kh.iter())) {
            *o = *b;
        }
        i += 33;
    }
    if let Some(n) = out.first_mut() {
        *n = u8::try_from(sorted.len()).ok()?;
    }
    Some(out)
}

/// The entries of `r`; `None` if malformed (count above [`ROSTER_MAX`], non-zero padding, a slot
/// of 0 or listed twice).
#[must_use]
pub fn roster_entries(r: &Roster) -> Option<Vec<(u8, [u8; 32])>> {
    let n = usize::from(*r.first()?);
    if n > ROSTER_MAX {
        return None;
    }
    let mut out: Vec<(u8, [u8; 32])> = Vec::with_capacity(n);
    for k in 0..n {
        let at = 1 + k * 33;
        let slot = *r.get(at)?;
        let kh: [u8; 32] = r.get(at + 1..at + 33)?.try_into().ok()?;
        if slot == 0 || out.iter().any(|(s, _)| *s == slot) {
            return None;
        }
        out.push((slot, kh));
    }
    if r.get(1 + n * 33..)?.iter().any(|&b| b != 0) {
        return None;
    }
    Some(out)
}

/// A verified credential.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Credential {
    /// The room.
    pub room: RoomId,
    /// The member's slot (0: the host).
    pub slot: u8,
    /// The room's guest slots.
    pub guests: u8,
    /// The room was made for a listing (re-linked to the host's listing after a restart).
    pub listing: bool,
    /// Expiry, ms since the epoch.
    pub expiry: u64,
    /// The MAC (also the transcript's "ticket" of a RESUME).
    pub mac: [u8; 16],
}

fn tag(secret: &[u8; 32], head: &[u8], key_hash: &[u8; 32], roster: &Roster) -> Option<HmacSha256> {
    let mut m = <HmacSha256 as KeyInit>::new_from_slice(secret).ok()?;
    m.update(DOMAIN);
    m.update(head);
    m.update(key_hash);
    m.update(roster);
    Some(m)
}

impl Credential {
    /// A credential for the member `key_hash` at `slot` of `room` (with `guests` guest slots),
    /// binding `roster` (all zero for a guest), valid until `expiry` (ms); `listing`: the room is
    /// a listing's room.
    #[allow(clippy::too_many_arguments)]
    #[must_use]
    pub fn mint(
        secret: &[u8; 32],
        room: &RoomId,
        slot: u8,
        guests: u8,
        listing: bool,
        key_hash: &[u8; 32],
        roster: &Roster,
        expiry: u64,
    ) -> [u8; CRED_LEN] {
        let mut out = [0u8; CRED_LEN];
        let flags = if listing { FLAG_LISTING } else { 0 };
        let head: Vec<u8> = [CRED_VERSION, slot, guests, flags, 0, 0, 0, 0]
            .into_iter()
            .chain(expiry.to_be_bytes())
            .chain(room.iter().copied())
            .collect();
        for (o, b) in out.iter_mut().zip(head.iter()) {
            *o = *b;
        }
        if let Some(m) = tag(secret, &head, key_hash, roster) {
            for (o, b) in out.iter_mut().skip(CRED_MAC_AT).zip(m.finalize().into_bytes().iter()) {
                *o = *b;
            }
        }
        out
    }

    /// Check `bytes` for the member `key_hash` with `roster` at `now_ms`: format, MAC (constant
    /// time), then `now_ms < expiry <= now_ms + max_ttl_ms` (a credential from the future is as
    /// bad as an expired one). A guest credential must come with an empty roster. `None`: refuse.
    #[must_use]
    pub fn verify(
        secret: &[u8; 32],
        bytes: &[u8; CRED_LEN],
        key_hash: &[u8; 32],
        roster: &Roster,
        now_ms: u64,
        max_ttl_ms: u64,
    ) -> Option<Self> {
        let head = bytes.get(..CRED_MAC_AT)?;
        let flags = *head.get(3)?;
        if head.first() != Some(&CRED_VERSION) || flags & !FLAG_LISTING != 0 || head.get(4..8)?.iter().any(|&b| b != 0) {
            return None;
        }
        let mac: [u8; 16] = bytes.get(CRED_MAC_AT..)?.try_into().ok()?;
        tag(secret, head, key_hash, roster)?.verify_truncated_left(&mac).ok()?;
        let slot = *head.get(1)?;
        let guests = *head.get(2)?;
        let expiry = u64::from_be_bytes(head.get(8..16)?.try_into().ok()?);
        let room: RoomId = head.get(16..32)?.try_into().ok()?;
        let entries = roster_entries(roster)?;
        if (slot != 0 && !entries.is_empty()) || entries.iter().any(|(s, _)| *s > guests) {
            return None;
        }
        if now_ms >= expiry || expiry > now_ms.saturating_add(max_ttl_ms) {
            return None;
        }
        Some(Self { room, slot, guests, listing: flags & FLAG_LISTING != 0, expiry, mac })
    }
}

/// Read the 32-byte resume secret from `path`, or create it (0600, random) if it does not
/// exist or is empty (a crash between create and write; logged). Never logged itself.
///
/// The file must be a regular file (a symbolic link is refused, also one swapped in between the
/// check and the open) that only its owner can read. A new secret is written to a temporary
/// file in the same directory, synced, renamed into place, and the directory is synced.
///
/// # Errors
/// The file cannot be read or created, is a link or not a regular file, is not exactly 32
/// bytes, or (Unix) can be read by anyone but its owner.
pub fn load_or_create_secret(path: &Path) -> std::io::Result<[u8; 32]> {
    let bad = |m: &str| std::io::Error::new(std::io::ErrorKind::InvalidData, m.to_string());
    let meta = match std::fs::symlink_metadata(path) {
        Ok(m) => m,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return create_secret(path),
        Err(e) => return Err(e),
    };
    if !meta.file_type().is_file() {
        return Err(bad("the resume secret must be a regular file, not a link"));
    }
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        if meta.permissions().mode() & 0o077 != 0 {
            return Err(bad("the resume secret file must be private (chmod 600)"));
        }
    }
    if meta.len() == 0 {
        tracing::warn!("the resume secret file was empty; writing a new secret");
        return create_secret(path);
    }
    let mut f = std::fs::File::open(path)?;
    #[cfg(unix)]
    {
        // The file opened is the one checked (no link swapped in between).
        use std::os::unix::fs::MetadataExt;
        let opened = f.metadata()?;
        if (opened.dev(), opened.ino()) != (meta.dev(), meta.ino()) {
            return Err(bad("the resume secret file changed while it was opened"));
        }
    }
    let mut buf = Vec::new();
    Read::take(&mut f, 64).read_to_end(&mut buf)?;
    <[u8; 32]>::try_from(buf.as_slice()).map_err(|_| bad("the resume secret file must hold 32 bytes"))
}

/// A new random secret at `path`: a temporary file (0600, `create_new`) in the same directory,
/// synced, renamed into place, then the directory synced.
fn create_secret(path: &Path) -> std::io::Result<[u8; 32]> {
    let dir = match path.parent() {
        Some(d) if !d.as_os_str().is_empty() => d.to_path_buf(),
        _ => std::path::PathBuf::from("."),
    };
    let name = path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let n = super::session::random32();
    let tmp = dir.join(format!(".{name}.{:02x}{:02x}{:02x}{:02x}.tmp", n[0], n[1], n[2], n[3]));
    let mut opts = std::fs::OpenOptions::new();
    opts.write(true).create_new(true);
    #[cfg(unix)]
    std::os::unix::fs::OpenOptionsExt::mode(&mut opts, 0o600);
    let s = super::session::random32();
    let written = (|| {
        let mut f = opts.open(&tmp)?;
        f.write_all(&s)?;
        f.sync_all()?;
        std::fs::rename(&tmp, path)?;
        std::fs::File::open(&dir)?.sync_all()
    })();
    if written.is_err() {
        let _ = std::fs::remove_file(&tmp);
    }
    written.map(|()| s)
}

/// A boxed future of the block lookup.
pub type BlocksFuture = Pin<Box<dyn Future<Output = Option<HashSet<[u8; 32]>>> + Send>>;

/// What the relay re-checks on a RESUME: the account and (for a host) its blocks.
pub trait ResumeCheck: Send + Sync {
    /// `Some(aged)` for a registered key that is not banned (`aged`: older than the new-key
    /// wait); `None`: refuse. Cheap (in memory).
    fn account(&self, key: &[u8; 32], now_ms: u64) -> Option<bool>;
    /// The keys `key` blocked or that blocked it; `None` if the store failed (refuse).
    fn blocks(&self, key: [u8; 32]) -> BlocksFuture;
}

/// The server's [`ResumeCheck`]: the store's key and ban cache, and the store for blocks.
pub struct StoreResume {
    cache: Arc<StoreCache>,
    store: Store,
    new_key_wait_ms: u64,
}

impl StoreResume {
    /// Over `store`; keys younger than `new_key_wait_ms` are not aged.
    #[must_use]
    pub fn new(store: Store, new_key_wait_ms: u64) -> Self {
        Self { cache: store.cache(), store, new_key_wait_ms }
    }
}

impl ResumeCheck for StoreResume {
    fn account(&self, key: &[u8; 32], now_ms: u64) -> Option<bool> {
        let created = self.cache.created_ms(key)?;
        if self.cache.banned(key) || self.cache.known(&crate::key_id(key)) != Some(*key) {
            return None;
        }
        Some(now_ms >= created.saturating_add(self.new_key_wait_ms))
    }

    fn blocks(&self, key: [u8; 32]) -> BlocksFuture {
        let store = self.store.clone();
        Box::pin(async move { store.call_async(move |db| db.blocked_keys(key).ok()).await.ok().flatten() })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mint_verify_round_trip_and_binding() {
        let s = [7u8; 32];
        let kh = [1u8; 32];
        let r = roster(&[(2, [9; 32]), (1, [8; 32])]).unwrap();
        assert_eq!(roster_entries(&r).unwrap(), vec![(1, [8; 32]), (2, [9; 32])]);
        let c = Credential::mint(&s, &[3; 16], 0, 3, true, &kh, &r, 10_000);
        let v = Credential::verify(&s, &c, &kh, &r, 5_000, 600_000).unwrap();
        assert_eq!((v.room, v.slot, v.guests, v.listing, v.expiry), ([3; 16], 0, 3, true, 10_000));
        let mut f = c;
        f[3] = 0;
        assert!(Credential::verify(&s, &f, &kh, &r, 5_000, 600_000).is_none(), "the flags are under the MAC");
        f[3] = 3;
        assert!(Credential::verify(&s, &f, &kh, &r, 5_000, 600_000).is_none(), "unknown flags");
        assert!(Credential::verify(&s, &c, &[2; 32], &r, 5_000, 600_000).is_none(), "other key");
        assert!(Credential::verify(&s, &c, &kh, &roster(&[]).unwrap(), 5_000, 600_000).is_none(), "other roster");
        assert!(Credential::verify(&[8; 32], &c, &kh, &r, 5_000, 600_000).is_none(), "other secret");
        assert!(Credential::verify(&s, &c, &kh, &r, 10_000, 600_000).is_none(), "expired");
        assert!(Credential::verify(&s, &c, &kh, &r, 5_000, 1_000).is_none(), "too far ahead");
        let g = Credential::mint(&s, &[3; 16], 2, 3, false, &kh, &r, 10_000);
        assert!(Credential::verify(&s, &g, &kh, &r, 5_000, 600_000).is_none(), "a guest has no roster");
        let mut bad = r;
        bad[99] = 1;
        assert!(roster_entries(&bad).is_none());
        assert!(roster(&[(1, [0; 32]); 4]).is_none());
    }

    #[cfg(unix)]
    #[test]
    fn secret_file_is_private_regular_and_recovers_from_empty() {
        use std::os::unix::fs::PermissionsExt;
        let d = std::env::temp_dir().join(format!("skypc-secret-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        let p = d.join("resume.key");
        let a = load_or_create_secret(&p).unwrap();
        assert_eq!(std::fs::metadata(&p).unwrap().permissions().mode() & 0o777, 0o600);
        assert_eq!(load_or_create_secret(&p).unwrap(), a, "kept");
        assert_eq!(std::fs::read_dir(&d).unwrap().count(), 1, "no temporary file left");
        // A crash between create and write leaves an empty file: a new secret.
        std::fs::write(&p, b"").unwrap();
        let b = load_or_create_secret(&p).unwrap();
        assert_ne!(a, b);
        assert_eq!(std::fs::read(&p).unwrap(), b.to_vec());
        // A link is refused, even to a good file.
        let l = d.join("link.key");
        std::os::unix::fs::symlink(&p, &l).unwrap();
        assert!(load_or_create_secret(&l).is_err());
        // Readable by others, or the wrong size: refused.
        std::fs::set_permissions(&p, std::fs::Permissions::from_mode(0o644)).unwrap();
        assert!(load_or_create_secret(&p).is_err());
        std::fs::set_permissions(&p, std::fs::Permissions::from_mode(0o600)).unwrap();
        std::fs::write(&p, [1u8; 31]).unwrap();
        assert!(load_or_create_secret(&p).is_err());
        let _ = std::fs::remove_dir_all(&d);
    }

}
