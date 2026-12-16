//! Party finder: listings, join consent, rooms, invitations and relay tickets. In memory only.
//!
//! | Route | Answer |
//! | --- | --- |
//! | `POST /v1/listings {preset, tags, place, slots, build, rom, show_tag, friends_only}` | `201 {"id", "expires_s", "muted_until_ms"?}`; replaces the caller's listing; `muted_until_ms` only while the caller's own key is muted from public listings |
//! | `GET /v1/listings?build=&place=` | `200 [listing]`: at most 50, friends' first, each group shuffled |
//! | `DELETE /v1/listings/{id}` | `204`, always |
//! | `POST /v1/listings/{id}/heartbeat` | `200 {"ok", "free"}`; `404` unless the caller's live listing |
//! | `POST /v1/listings/{id}/join` | `202 {"pending_id"}`; the host gets [`Event::JoinRequest`] (with the asker's `key_hash`) |
//! | `POST /v1/joins/{pending_id}/answer {accept}` | `200 {"ok"}` (host only); the joiner gets [`Event::JoinAccepted`] (the `pending_id` as `id`, ticket, the host's `host_key_hash` and `tag`) or [`Event::JoinDeclined`] |
//! | `POST /v1/rooms {listing_id}` or `{invite_tag}` | `201 {"room", "ticket", "slot": 0}`: the host's own ticket (again for its existing room); with `invite_tag` also the invitee's `"tag"` and `"key_hash"` |
//! | `POST /v1/rooms/{id}/invite {tag}` | `200 {"ok", "tag", "key_hash"}`: invites one more friend to the caller's room; `tag` (as registered) and `key_hash` are the invitee's |
//! | `POST /v1/rooms/{id}/invite/accept` | `200 {"room", "ticket", "slot", "host_key_hash"}` for the invited friend |
//!
//! A listing in `GET`: `{"id", "preset", "tags", "place", "slots", "free", "build", "rom",
//! "friends_only", "friend", "age_s", "tag"?}` (`tag` only with `show_tag`). Ids (listing, pending
//! join, room) and tickets are random 128-bit values in lowercase hex, never sequential. No
//! answer, event or listing carries an address.
//!
//! # Build check
//!
//! With `min_build` above 0, every finder route needs the header [`HDR_BUILD`] (`X-Skypc-Build`)
//! with the client's build, `<number>` or `<number>-<hex>` (for example `120-1a2b3c`); `POST
//! /v1/listings` also carries it as `build`. A build number below `min_build`, or a missing or
//! malformed header (builds from before the finder), gets `426 {"error": "upgrade_required",
//! "message", "min_build"}` with a readable message. `min_build = 0` turns the check off. The
//! header is not signed: it is a compatibility gate, not a security check.
//!
//! # Titles and ROMs
//!
//! There is no free text: a listing's title is `preset`, an index into [`PRESETS`], plus up to
//! [`MAX_TAGS`] distinct indices into [`TAGS`]. Clients show their own translations of those
//! tables (the English text here is the reference). `rom` is `<eu|us|jp>-<SHA-1 of the .nds>` and
//! must be in `known_roms` (config; the default lists the three retail dumps).
//!
//! # Consent
//!
//! A join request reserves nothing. It reaches the host as a [`Event::JoinRequest`] (with the
//! joiner's tag) and lapses after `join_ttl_s` (30). Only when the host accepts is a ticket made:
//! a random 128-bit single-use token in the room's table, bound to the joiner's key hash
//! ([`key_hash`]), valid `ticket_ttl_s` (30) and holding one slot until it is redeemed at the relay
//! ([`Tickets::redeem`]) or lapses. Accepting needs the room (`POST /v1/rooms`) to exist. An
//! "auto-accept" setting is the client's: it answers every request itself.
//!
//! A refused request, one that lapsed and one whose listing went away all end in the same
//! [`Event::JoinDeclined`] (the lapsed one at the next sweep). A joiner the host refused (or
//! blocked) is remembered for the listing's lifetime: asking again answers `202` as usual, but
//! the host is not told and the request lapses into the same `JoinDeclined`. A request dropped
//! because of a block ends silently.
//!
//! Strangers need a key older than `new_key_wait_s` to join a public listing (`429 too_soon`);
//! friends of the host are exempt. A listing holds `finder_pending_per_listing` (16) pending
//! joins from strangers, at most `finder_pending_per_addr48` (4) of them from one address (IPv6
//! by /48), plus `finder_pending_friends_reserved` (4) more for friends of the host.
//!
//! # Generic answers
//!
//! | Status | `error` | When |
//! | --- | --- | --- |
//! | 400 | `invalid` | body, query or tag malformed; unknown ROM |
//! | 404 | `not_found` | unknown or expired listing, pending join, room or invitation; not the caller's; host or joiner blocked either way; friends-only listing of a non-friend; banned host; one's own listing |
//! | 409 | `already_joined` | the joiner already holds a ticket or a place in that room |
//! | 409 | `full` | no free slot (join, accept, invitation accept) |
//! | 409 | `busy` | the listing's pending joins are at their cap (or this address's share of it) |
//! | 409 | `limit` | the caller holds `finder_joins_per_key` (4) pending joins, or its rooms are at a cap |
//! | 409 | `no_room` | accept before the host made the room |
//! | 426 | `upgrade_required` | see above |
//! | 429 | `too_soon` | a public listing, or a stranger's join to one, from a key younger than `new_key_wait_s` |
//! | 429 | `rate_limited` | the key's bucket (`finder_create_*`, `finder_write_*`, `finder_read_*`), then the loose address bucket |
//! | 503 | `unavailable` | a global cap (or the new keys' share of it) is reached, or the store is busy |
//!
//! # Rooms
//!
//! A room is made by its host for one listing or for invited friends. Slot 0 is the host's; guest
//! slots are `1..=slots` of the listing (`relay_players_per_room - 1` for invitation rooms). A key
//! hosts at most `relay_rooms_per_key` (2) rooms (`rooms_per_new_key`, 1, while it is younger than
//! `new_key_wait_s`, and then only for friends-only listings and invitations); one address at most
//! `relay_rooms_per_addr` (4, IPv6 by /64) and one IPv6 /48 at most `relay_rooms_per_addr48` (8).
//! The address buckets are kept in memory for those counts only. `finder_reserved_aged_pct` (20 %)
//! of `listings_max` and `rooms_max` is kept for aged keys.
//!
//! A room lives `room_ttl_s` (120) after it was last touched and outlives its listing; a host who
//! publishes again gets its live room back on the new listing. A member not touched for
//! `relay_idle_s` (30) is released by the sweep (and queued as a kick), so a guest who vanished
//! can join again. **The relay should touch through a [`Toucher`]** ([`Rooms::toucher`]): it
//! updates two atomics and takes no lock. Touch at most about once per second per member anyway.
//! `touch` answers `false`, and [`Rooms::take_kicks`] answers `None`, once the room is gone: the
//! relay then drops everyone in it. A reconnect of the same key keeps its Toucher valid.
//!
//! A block between the host and a member (or ticket holder, or invitee) of the host's room drops
//! that member: its slot is held for the relay (until [`Rooms::take_kicks`] took it, or 10 s), its
//! key hash is recorded so it cannot come back ([`Rooms::is_blocked`]). Between two guests, the one
//! who blocked leaves. Banned members are dropped the same way by the sweep. [`Rooms::leave`]
//! removes a member only if slot and key hash match, so a stale kick never removes a newcomer.
//!
//! # Resume
//!
//! After a restart the relay re-makes a room from the host's resume credential
//! ([`Rooms::resume_host`]: same id, the caps of a new room, the host's blocks) and lets the
//! credential's roster guests back into their reserved slots ([`Rooms::resume_guest`], 60 s).
//!
//! # Locks
//!
//! Two mutexes: listings and pending joins (`lst`), rooms and tickets (`rms`). Order: `lst`
//! before `rms`, never the other way round. Neither is held across an await, while calling the
//! store, while checking bans or while pushing events: `GET /v1/listings` copies its candidates
//! under `lst`, reads free counts under `rms` alone, then filters and builds its answer unlocked.
use std::collections::{HashMap, HashSet, VecDeque};
use std::net::{IpAddr, SocketAddr};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};

use axum::Json;
use axum::body::Bytes;
use axum::extract::{ConnectInfo, Path, State};
use axum::http::{HeaderMap, HeaderName, HeaderValue, StatusCode, Uri};
use axum::response::{IntoResponse, Response};
use rand::Rng;
use rand::seq::SliceRandom;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

use crate::auth::{
    AuthError, AuthedKey, BanCheck, HDR_SERVER_TIME, KeyLookup, bucket_ip, bucket_ip48,
    error_response, error_with, hex_array, key_id,
};
use crate::config::Config;
use crate::events::{Event, Hub};
use crate::limits::KeyedLimiter;
use crate::server::AppState;

/// The request header with the client's build.
pub const HDR_BUILD: &str = "x-skypc-build";
/// Listings in one `GET /v1/listings` answer.
pub const PAGE: usize = 50;
/// Tags per listing.
pub const MAX_TAGS: usize = 3;
/// A kicked member's slot stays held this long unless the relay took the kick, milliseconds.
pub const KICK_HOLD_MS: u64 = 10_000;
/// Longest build string, bytes.
const MAX_BUILD_LEN: usize = 26;
/// Least time between two sweeps triggered by a full table, milliseconds.
const SWEEP_RETRY_MS: u64 = 1000;
/// Tracked keys and addresses in the finder buckets.
const LIMITER_KEYS: usize = 1 << 16;
/// A block is remembered here this long (it closes the race with a request that read the store before it).
const BLOCK_MEMORY_MS: u64 = 120_000;
/// Block pairs remembered at most.
const BLOCKS_MAX: usize = 100_000;
/// Refused joiners remembered per listing.
const DECLINED_MAX: usize = 256;
/// Idle kicks kept per room until the relay takes them.
const KICKS_MAX: usize = 32;
/// Block and ban kicks kept per room until the relay takes them (a memory bound only: each needs
/// a member that was blocked or banned, so a relay that takes its kicks never comes near it).
const STICKY_KICKS_MAX: usize = 1024;
/// Blocked keys per room before the room is closed instead of growing further.
pub const BLOCKED_MAX: usize = 4 * STICKY_KICKS_MAX;

/// Listing titles: `preset` indexes this table (reference English; clients translate).
pub const PRESETS: &[&str] = &[
    "Let's explore together!",
    "Help me with a rescue!",
    "Looking for a team",
    "Taking it easy",
    "Going deep",
    "Training run",
    "Treasure hunting",
    "Story run",
    "Post-game challenge",
    "First time here!",
];

/// Listing tags: `tags` index this table (reference English; clients translate).
pub const TAGS: &[&str] = &[
    "Beginners welcome",
    "Experienced",
    "Relaxed",
    "Fast",
    "Rescue",
    "Exploring",
    "Training",
    "Treasure",
    "Story",
    "Post-game",
];

/// A room id: random 128 bits.
pub type RoomId = [u8; 16];
/// A relay ticket: random 128 bits, single use.
pub type Ticket = [u8; 16];
type ListingId = [u8; 16];
type PendingId = [u8; 16];
type Key = [u8; 32];

/// What a redeemed ticket gives the relay.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct RoomSlot {
    /// The room.
    pub room: RoomId,
    /// The slot (0 is the host).
    pub slot: u8,
    /// [`key_hash`] of the key the ticket was made for.
    pub key_hash: [u8; 32],
    /// The host's own ticket.
    pub host: bool,
}

/// SHA-256 of a public key: what tickets and room members are bound to.
#[must_use]
pub fn key_hash(public_key: &[u8; 32]) -> [u8; 32] {
    let d = Sha256::digest(public_key);
    let mut out = [0u8; 32];
    for (o, i) in out.iter_mut().zip(d.iter()) {
        *o = *i;
    }
    out
}

fn random16() -> [u8; 16] {
    let mut b = [0u8; 16];
    rand::rng().fill_bytes(&mut b);
    b
}

fn hex(b: &[u8]) -> String {
    let mut s = String::with_capacity(b.len() * 2);
    for x in b {
        s.push_str(&format!("{x:02x}"));
    }
    s
}

fn pair(a: &Key, b: &Key) -> (Key, Key) {
    if a <= b { (*a, *b) } else { (*b, *a) }
}

/// The build number of `<number>` or `<number>-<1 to 16 lowercase hex>`; `None` if malformed.
#[must_use]
pub fn build_number(s: &str) -> Option<u32> {
    if s.is_empty() || s.len() > MAX_BUILD_LEN {
        return None;
    }
    let (num, suffix) = match s.split_once('-') {
        Some((n, x)) => (n, Some(x)),
        None => (s, None),
    };
    if num.is_empty() || num.len() > 9 || !num.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    if let Some(x) = suffix
        && (x.is_empty() || x.len() > 16 || !x.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f')))
    {
        return None;
    }
    num.parse().ok()
}

/// Is `s` a well-formed ROM id, `<eu|us|jp>-<40 lowercase hex>` (SHA-1 of the dump)?
#[must_use]
pub fn rom_ok(s: &str) -> bool {
    let Some((region, hash)) = s.split_once('-') else { return false };
    matches!(region, "eu" | "us" | "jp") && hash.len() == 40 && hash.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

// ---------------------------------------------------------------------------------------------
// Listings and pending joins (`lst`).

struct Listing {
    host: Key,
    preset: u8,
    tags: Vec<u8>,
    place: u8,
    slots: u8,
    build: String,
    rom: String,
    host_tag: Option<String>,
    friends_only: bool,
    aged: bool,
    created: u64,
    expires: u64,
    pending: Vec<PendingId>,
    declined: VecDeque<Key>,
}

impl Listing {
    fn decline(&mut self, key: Key) {
        if self.declined.contains(&key) {
            return;
        }
        if self.declined.len() >= DECLINED_MAX {
            self.declined.pop_front();
        }
        self.declined.push_back(key);
    }
}

struct Pending {
    listing: ListingId,
    host: Key,
    joiner: Key,
    expires: u64,
    /// A refused joiner asked again: the host is not told and cannot answer it.
    ghost: bool,
    friend: bool,
    addr48: IpAddr,
}

/// A join request dropped: who to tell (if anybody) and which notice to retract from the host.
struct Notice {
    joiner: Key,
    host: Key,
    id: PendingId,
    tell: bool,
}

#[derive(Default)]
struct Lst {
    listings: HashMap<ListingId, Listing>,
    by_host: HashMap<Key, ListingId>,
    pending: HashMap<PendingId, Pending>,
    joins: HashMap<Key, Vec<PendingId>>,
    /// Recent blocks (sorted key pair -> when), and the same in time order for O(1) eviction
    /// (entries whose time no longer matches the map are stale and skipped).
    blocks: HashMap<(Key, Key), u64>,
    block_order: VecDeque<((Key, Key), u64)>,
    /// Listings of keys younger than the new-key wait.
    fresh: usize,
    last_sweep: Option<u64>,
}

impl Lst {
    /// Remember a block; the oldest entries make room when `max` are held (never a skipped insert).
    fn remember_block(&mut self, p: (Key, Key), now: u64, max: usize) {
        self.forget_blocks_before(now.saturating_sub(BLOCK_MEMORY_MS));
        while !self.blocks.contains_key(&p) && self.blocks.len() >= max.max(1) {
            if !self.pop_block() {
                break;
            }
        }
        self.blocks.insert(p, now);
        self.block_order.push_back((p, now));
        // Refreshed pairs leave stale entries behind: compact now and then (amortised O(1)).
        if self.block_order.len() > max.max(1).saturating_mul(2) {
            let live = &self.blocks;
            self.block_order.retain(|(k, t)| live.get(k) == Some(t));
        }
    }

    /// Drop the oldest entry of the time order; false when it is empty.
    fn pop_block(&mut self) -> bool {
        let Some((k, t)) = self.block_order.pop_front() else { return false };
        if self.blocks.get(&k) == Some(&t) {
            self.blocks.remove(&k);
        }
        true
    }

    fn forget_blocks_before(&mut self, cutoff: u64) {
        while self.block_order.front().is_some_and(|(_, t)| *t < cutoff) {
            self.pop_block();
        }
    }

    fn blocked(&self, a: &Key, b: &Key) -> bool {
        self.blocks.contains_key(&pair(a, b))
    }

    fn remove_pending(&mut self, id: &PendingId) -> Option<Pending> {
        let p = self.pending.remove(id)?;
        if let Some(l) = self.listings.get_mut(&p.listing) {
            l.pending.retain(|x| x != id);
        }
        if let Some(v) = self.joins.get_mut(&p.joiner) {
            v.retain(|x| x != id);
            if v.is_empty() {
                self.joins.remove(&p.joiner);
            }
        }
        Some(p)
    }

    fn drop_pending(&mut self, id: &PendingId, tell: bool, out: &mut Vec<Notice>) {
        if let Some(p) = self.remove_pending(id) {
            // A ghost never reached the host; it still ends in the generic notice.
            out.push(Notice { joiner: p.joiner, host: p.host, id: *id, tell });
        }
    }

    fn prune(&mut self, ids: Vec<PendingId>, now: u64, out: &mut Vec<Notice>) {
        for id in ids {
            if self.pending.get(&id).is_some_and(|p| now >= p.expires) {
                self.drop_pending(&id, true, out);
            }
        }
    }

    fn remove_listing(&mut self, lid: &ListingId, out: &mut Vec<Notice>, gone: &mut Vec<ListingId>) {
        let Some(l) = self.listings.get(lid) else { return };
        for id in l.pending.clone() {
            self.drop_pending(&id, true, out);
        }
        let Some(l) = self.listings.remove(lid) else { return };
        if !l.aged {
            self.fresh = self.fresh.saturating_sub(1);
        }
        if self.by_host.get(&l.host) == Some(lid) {
            self.by_host.remove(&l.host);
        }
        gone.push(*lid);
    }

    /// Expiry (and the banned keys in `banned`).
    fn sweep(&mut self, now: u64, banned: &HashSet<Key>, out: &mut Vec<Notice>, gone: &mut Vec<ListingId>) {
        self.last_sweep = Some(now);
        let dead: Vec<ListingId> = self
            .listings
            .iter()
            .filter(|(_, l)| now >= l.expires || banned.contains(&l.host))
            .map(|(id, _)| *id)
            .collect();
        for id in &dead {
            self.remove_listing(id, out, gone);
        }
        let lapsed: Vec<PendingId> = self
            .pending
            .iter()
            .filter(|(_, p)| now >= p.expires || banned.contains(&p.joiner))
            .map(|(id, _)| *id)
            .collect();
        for id in &lapsed {
            self.drop_pending(id, true, out);
        }
        self.forget_blocks_before(now.saturating_sub(BLOCK_MEMORY_MS));
    }
}

// ---------------------------------------------------------------------------------------------
// Rooms and tickets (`rms`).

struct TicketEntry {
    key: Key,
    slot: u8,
    host: bool,
    expires: u64,
}

struct Member {
    slot: u8,
    key: Key,
    seen: Arc<AtomicU64>,
}

struct Kick {
    slot: u8,
    kh: [u8; 32],
    at: u64,
    /// A block or ban: never dropped to make room for idle kicks.
    sticky: bool,
}

struct Room {
    host: Key,
    addr64: IpAddr,
    addr48: IpAddr,
    listing: Option<ListingId>,
    for_listing: bool,
    aged: bool,
    guests: u8,
    members: Vec<Member>,
    tickets: HashMap<Ticket, TicketEntry>,
    invites: HashMap<Key, u64>,
    blocked: HashSet<[u8; 32]>,
    kicks: Vec<Kick>,
    /// Guest slots kept for the roster of a resumed room: (slot, key hash, until).
    reserved: Vec<(u8, [u8; 32], u64)>,
    created: u64,
    expires: Arc<AtomicU64>,
    /// Set when the room is removed, so [`Toucher`]s can tell.
    closed: Arc<AtomicBool>,
}

impl Room {
    fn alive(&self, now: u64) -> bool {
        now < self.expires.load(Ordering::Relaxed)
    }

    fn fresh(m: &Member, now: u64, idle_ms: u64) -> bool {
        now < m.seen.load(Ordering::Relaxed).saturating_add(idle_ms)
    }

    /// Guest slots held by live members, live tickets and open kicks.
    fn occupied(&self, now: u64, idle_ms: u64) -> HashSet<u8> {
        let mut s: HashSet<u8> = self
            .members
            .iter()
            .filter(|m| m.slot != 0 && Self::fresh(m, now, idle_ms))
            .map(|m| m.slot)
            .collect();
        s.extend(self.tickets.values().filter(|t| !t.host && now < t.expires).map(|t| t.slot));
        s.extend(self.kicks.iter().filter(|k| now < k.at.saturating_add(KICK_HOLD_MS)).map(|k| k.slot));
        s.extend(self.reserved.iter().filter(|r| now < r.2).map(|r| r.0));
        s
    }

    fn free(&self, now: u64, idle_ms: u64) -> u8 {
        let used = u8::try_from(self.occupied(now, idle_ms).len()).unwrap_or(u8::MAX);
        self.guests.saturating_sub(used)
    }

    fn free_slot(&self, now: u64, idle_ms: u64) -> Option<u8> {
        let used = self.occupied(now, idle_ms);
        (1..=self.guests).find(|s| !used.contains(s))
    }

    /// Does `key` hold a place (live member or live ticket)?
    fn holds(&self, key: &Key, now: u64, idle_ms: u64) -> bool {
        self.members.iter().any(|m| m.key == *key && Self::fresh(m, now, idle_ms))
            || self.tickets.values().any(|t| t.key == *key && now < t.expires)
    }

    /// Record `kh` as blocked in this room: the one insert path of `blocked`. False when the set
    /// is now past [`BLOCKED_MAX`]: the caller must close the room (fail closed, a blocked key is
    /// never forgotten while its room lives).
    #[must_use]
    fn block(&mut self, kh: [u8; 32]) -> bool {
        self.blocked.insert(kh);
        self.blocked.len() <= BLOCKED_MAX
    }

    /// Does `key` take part in this room (host, member, ticket holder or invitee)?
    fn involves(&self, key: &Key) -> bool {
        self.host == *key
            || self.members.iter().any(|m| m.key == *key)
            || self.tickets.values().any(|t| t.key == *key)
            || self.invites.contains_key(key)
    }

    /// Queue a kick. Idle kicks are capped at [`KICKS_MAX`] (one whose slot hold ran out goes
    /// first, else the oldest); block and ban kicks are kept, up to [`STICKY_KICKS_MAX`].
    fn kick(&mut self, slot: u8, kh: [u8; 32], now: u64, sticky: bool) {
        self.kicks.push(Kick { slot, kh, at: now, sticky });
        let count = |k: &Vec<Kick>, s: bool| k.iter().filter(|x| x.sticky == s).count();
        if count(&self.kicks, false) > KICKS_MAX {
            let victim = self
                .kicks
                .iter()
                .position(|k| !k.sticky && now >= k.at.saturating_add(KICK_HOLD_MS))
                .or_else(|| self.kicks.iter().position(|k| !k.sticky));
            if let Some(i) = victim {
                self.kicks.remove(i);
            }
        }
        if count(&self.kicks, true) > STICKY_KICKS_MAX
            && let Some(i) = self.kicks.iter().position(|k| k.sticky)
        {
            self.kicks.remove(i);
        }
    }
}

#[derive(Default)]
struct Rms {
    rooms: HashMap<RoomId, Room>,
    tickets: HashMap<Ticket, RoomId>,
    by_listing: HashMap<ListingId, RoomId>,
    by_key: HashMap<Key, usize>,
    by_addr64: HashMap<IpAddr, usize>,
    by_addr48: HashMap<IpAddr, usize>,
    /// Rooms of keys younger than the new-key wait.
    fresh: usize,
    last_sweep: Option<u64>,
}

fn dec<K: std::hash::Hash + Eq>(m: &mut HashMap<K, usize>, k: &K) {
    if let Some(n) = m.get_mut(k) {
        *n = n.saturating_sub(1);
        if *n == 0 {
            m.remove(k);
        }
    }
}

impl Rms {
    fn remove_room(&mut self, rid: &RoomId) {
        let Some(r) = self.rooms.remove(rid) else { return };
        r.closed.store(true, Ordering::Relaxed);
        for t in r.tickets.keys() {
            self.tickets.remove(t);
        }
        dec(&mut self.by_key, &r.host);
        dec(&mut self.by_addr64, &r.addr64);
        dec(&mut self.by_addr48, &r.addr48);
        if !r.aged {
            self.fresh = self.fresh.saturating_sub(1);
        }
        if let Some(l) = r.listing
            && self.by_listing.get(&l) == Some(rid)
        {
            self.by_listing.remove(&l);
        }
    }

    fn unlink(&mut self, gone: &[ListingId]) {
        for lid in gone {
            if let Some(rid) = self.by_listing.remove(lid)
                && let Some(r) = self.rooms.get_mut(&rid)
            {
                r.listing = None;
            }
        }
    }

    fn room_of(&self, lid: &ListingId, now: u64) -> Option<(RoomId, &Room)> {
        let rid = self.by_listing.get(lid)?;
        self.rooms.get(rid).filter(|r| r.alive(now)).map(|r| (*rid, r))
    }

    fn listing_free(&self, lid: &ListingId, slots: u8, now: u64, idle_ms: u64) -> u8 {
        self.room_of(lid, now).map_or(slots, |(_, r)| r.free(now, idle_ms))
    }

    fn mint(&mut self, rid: &RoomId, key: Key, slot: u8, host: bool, expires: u64) -> Option<Ticket> {
        let room = self.rooms.get_mut(rid)?;
        if host {
            // One host ticket at a time: a new one voids the old.
            let old: Vec<Ticket> = room.tickets.iter().filter(|(_, e)| e.host).map(|(id, _)| *id).collect();
            for o in &old {
                room.tickets.remove(o);
                self.tickets.remove(o);
            }
        }
        let t = random16();
        room.tickets.insert(t, TicketEntry { key, slot, host, expires });
        self.tickets.insert(t, *rid);
        Some(t)
    }

    /// Take everything `key` holds in room `rid` (members, tickets, invitation); `block` keeps it
    /// out for good (past [`BLOCKED_MAX`] the room closes). Removed members are queued as kicks.
    fn evict(&mut self, rid: &RoomId, key: &Key, block: bool, now: u64) {
        let Some(room) = self.rooms.get_mut(rid) else { return };
        let gone: Vec<Ticket> = room.tickets.iter().filter(|(_, t)| t.key == *key).map(|(id, _)| *id).collect();
        for t in &gone {
            room.tickets.remove(t);
            self.tickets.remove(t);
        }
        room.invites.remove(key);
        let kh = key_hash(key);
        let mut slots = Vec::new();
        room.members.retain(|m| {
            if m.key == *key {
                slots.push(m.slot);
                false
            } else {
                true
            }
        });
        let keep = !block || room.block(kh);
        for s in slots {
            room.kick(s, kh, now, block);
        }
        if !keep {
            self.remove_room(rid);
        }
    }

    /// Expiry, idle members (and the banned keys in `banned`).
    fn sweep(&mut self, now: u64, idle_ms: u64, banned: &HashSet<Key>) {
        self.last_sweep = Some(now);
        let dead: Vec<RoomId> = self
            .rooms
            .iter()
            .filter(|(_, r)| !r.alive(now) || banned.contains(&r.host))
            .map(|(id, _)| *id)
            .collect();
        for id in &dead {
            self.remove_room(id);
        }
        let ids: Vec<RoomId> = self.rooms.keys().copied().collect();
        for rid in &ids {
            let mut evict = Vec::new();
            if let Some(room) = self.rooms.get_mut(rid) {
                let lapsed: Vec<Ticket> = room.tickets.iter().filter(|(_, t)| now >= t.expires).map(|(id, _)| *id).collect();
                for t in &lapsed {
                    room.tickets.remove(t);
                    self.tickets.remove(t);
                }
                room.invites.retain(|k, until| now < *until && !banned.contains(k));
                room.reserved.retain(|r| now < r.2);
                let mut idle = Vec::new();
                room.members.retain(|m| {
                    // The host's own idleness is the room's: it lapses with the room.
                    if m.slot != 0 && !Room::fresh(m, now, idle_ms) {
                        idle.push((m.slot, key_hash(&m.key)));
                        false
                    } else {
                        true
                    }
                });
                for (s, kh) in idle {
                    room.kick(s, kh, now, false);
                }
                evict.extend(room.members.iter().map(|m| m.key).filter(|k| banned.contains(k)));
                evict.extend(room.tickets.values().map(|t| t.key).filter(|k| banned.contains(k)));
            }
            for k in evict {
                self.evict(rid, &k, true, now);
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// The finder.

struct Shared {
    lst: Mutex<Lst>,
    rms: Mutex<Rms>,
    hub: Arc<Hub>,
    bans: Arc<dyn BanCheck>,
    /// Registered keys ([`Finder::with_keys`]); `None`: every key counts as registered.
    keys: Option<Arc<dyn KeyLookup>>,
    listing_ttl_ms: u64,
    join_ttl_ms: u64,
    ticket_ttl_ms: u64,
    invite_ttl_ms: u64,
    room_ttl_ms: u64,
    idle_ms: u64,
    listings_max: usize,
    listings_fresh_max: usize,
    pending_max: usize,
    pending_per_listing: usize,
    friends_reserved: usize,
    per_addr48: usize,
    joins_per_key: usize,
    rooms_max: usize,
    rooms_fresh_max: usize,
    rooms_per_key: usize,
    rooms_per_new_key: usize,
    rooms_per_addr64: usize,
    rooms_per_addr48: usize,
    max_guests: u8,
    known_roms: HashSet<String>,
}

impl Shared {
    fn lst(&self) -> MutexGuard<'_, Lst> {
        self.lst.lock().unwrap_or_else(PoisonError::into_inner)
    }

    fn rms(&self) -> MutexGuard<'_, Rms> {
        self.rms.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// Tell joiners about dropped requests and retract the host's notices. Call without locks.
    fn notify(&self, notices: Vec<Notice>) {
        for n in notices {
            let id = hex(&n.id);
            self.hub
                .retract(&n.host, |e| matches!(e, Event::JoinRequest { id: x, .. } if *x == id));
            if n.tell {
                self.hub.push_from(n.joiner, Some(n.host), Event::JoinDeclined { id });
            }
        }
    }

    /// An expiry-only sweep of `lst` from a full table, at most once per [`SWEEP_RETRY_MS`].
    fn try_sweep_lst(&self, g: &mut Lst, now: u64, out: &mut Vec<Notice>, gone: &mut Vec<ListingId>) {
        if g.last_sweep.is_some_and(|l| now.abs_diff(l) < SWEEP_RETRY_MS) {
            return;
        }
        g.sweep(now, &HashSet::new(), out, gone);
    }

    /// An expiry-only sweep of `rms` from a full table, at most once per [`SWEEP_RETRY_MS`].
    fn try_sweep_rms(&self, g: &mut Rms, now: u64) {
        if g.last_sweep.is_some_and(|l| now.abs_diff(l) < SWEEP_RETRY_MS) {
            return;
        }
        g.sweep(now, self.idle_ms, &HashSet::new());
    }

    /// Is `key` banned or no longer registered (deleted)? Never under a lock of ours.
    fn gone(&self, key: &Key) -> bool {
        self.bans.banned(key)
            || self
                .keys
                .as_ref()
                .is_some_and(|k| k.known(&key_id(key)) != Some(*key))
    }

    /// The banned or deleted keys among `keys`; never under a lock of ours.
    fn banned_of(&self, keys: HashSet<Key>) -> HashSet<Key> {
        keys.into_iter().filter(|k| self.gone(k)).collect()
    }
}

/// The finder's tables: listings, pending joins, rooms and tickets. Cheap to clone.
#[derive(Clone)]
pub struct Finder {
    shared: Arc<Shared>,
}

/// The relay's view of tickets (Task 8). Cheap to clone; shares the finder's tables.
#[derive(Clone)]
pub struct Tickets {
    shared: Arc<Shared>,
}

/// The relay's view of rooms (Task 8). Cheap to clone; shares the finder's tables.
#[derive(Clone)]
pub struct Rooms {
    shared: Arc<Shared>,
}

/// Keeps one room (and one member of it) alive without taking any lock ([`Rooms::toucher`]).
#[derive(Clone)]
pub struct Toucher {
    room: Arc<AtomicU64>,
    closed: Arc<AtomicBool>,
    member: Option<Arc<AtomicU64>>,
    room_ttl_ms: u64,
}

impl Toucher {
    /// The room lives another `room_ttl_s` and the member counts as seen at `now_ms`. False once
    /// the room was closed, removed or has lapsed (a late touch never revives it): the relay
    /// then drops everyone in it.
    #[must_use]
    pub fn touch(&self, now_ms: u64) -> bool {
        if self.closed.load(Ordering::Relaxed) || now_ms >= self.room.load(Ordering::Relaxed) {
            return false;
        }
        self.room.fetch_max(now_ms.saturating_add(self.room_ttl_ms), Ordering::Relaxed);
        if let Some(m) = &self.member {
            m.fetch_max(now_ms, Ordering::Relaxed);
        }
        true
    }

    /// Is the room still open at `now_ms`? Read-only (two atomic loads): the relay checks it on
    /// every packet so a closed room stops relaying at once, and touches only once a second.
    #[must_use]
    pub fn live(&self, now_ms: u64) -> bool {
        !self.closed.load(Ordering::Relaxed) && now_ms < self.room.load(Ordering::Relaxed)
    }
}

/// The filter of `GET /v1/listings`.
#[derive(Debug, Default, Clone)]
pub struct ListingFilter {
    /// Only this exact build.
    pub build: Option<String>,
    /// Only this place.
    pub place: Option<u8>,
}

/// A listing as a viewer sees it.
#[derive(Debug, Clone, Serialize)]
pub struct ListingView {
    id: String,
    preset: u8,
    tags: Vec<u8>,
    place: u8,
    slots: u8,
    free: u8,
    build: String,
    rom: String,
    friends_only: bool,
    friend: bool,
    age_s: u64,
    #[serde(skip_serializing_if = "Option::is_none")]
    tag: Option<String>,
}

/// What a host publishes (checked by the handler).
struct Spec {
    preset: u8,
    tags: Vec<u8>,
    place: u8,
    slots: u8,
    build: String,
    rom: String,
    host_tag: Option<String>,
    friends_only: bool,
}

/// Why a finder call failed; each maps to one generic answer.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FinderError {
    /// `404 not_found`.
    NotFound,
    /// `409 already_joined`.
    Already,
    /// `409 full`.
    Full,
    /// `409 busy`.
    Busy,
    /// `409 limit`.
    Limit,
    /// `409 no_room`.
    NoRoom,
    /// `503 unavailable`.
    Unavailable,
}

/// `max * (100 - pct) / 100`, at least 1.
fn fresh_share(max: usize, pct: u32) -> usize {
    let keep = usize::try_from(100u32.saturating_sub(pct.min(90))).unwrap_or(100);
    (max.saturating_mul(keep) / 100).max(1)
}

impl Finder {
    /// Empty tables with the limits of `config`; events go through `hub`, and keys `bans` bans
    /// are treated as gone.
    #[must_use]
    pub fn new(config: &Config, hub: Arc<Hub>, bans: Arc<dyn BanCheck>) -> Self {
        let ms = |s: u64| s.saturating_mul(1000);
        let us = |n: u32| usize::try_from(n).unwrap_or(usize::MAX).max(1);
        let max_guests = u8::try_from(config.relay_players_per_room.saturating_sub(1)).unwrap_or(u8::MAX).max(1);
        let listings_max = config.listings_max.max(1);
        let rooms_max = config.rooms_max.max(1);
        Self {
            shared: Arc::new(Shared {
                lst: Mutex::new(Lst::default()),
                rms: Mutex::new(Rms::default()),
                hub,
                bans,
                keys: None,
                listing_ttl_ms: ms(config.listing_ttl_s),
                join_ttl_ms: ms(config.join_ttl_s),
                ticket_ttl_ms: ms(config.ticket_ttl_s),
                invite_ttl_ms: ms(config.invite_ttl_s),
                room_ttl_ms: ms(config.room_ttl_s),
                idle_ms: ms(config.relay_idle_s),
                listings_max,
                listings_fresh_max: fresh_share(listings_max, config.finder_reserved_aged_pct),
                pending_max: config.finder_pending_max.max(1),
                pending_per_listing: config.finder_pending_per_listing.max(1),
                friends_reserved: config.finder_pending_friends_reserved,
                per_addr48: config.finder_pending_per_addr48.max(1),
                joins_per_key: config.finder_joins_per_key.max(1),
                rooms_max,
                rooms_fresh_max: fresh_share(rooms_max, config.finder_reserved_aged_pct),
                rooms_per_key: us(config.relay_rooms_per_key),
                rooms_per_new_key: us(config.rooms_per_new_key),
                rooms_per_addr64: us(config.relay_rooms_per_addr),
                rooms_per_addr48: us(config.relay_rooms_per_addr48),
                max_guests,
                known_roms: config.known_roms.iter().cloned().collect(),
            }),
        }
    }

    /// Also treat keys that `keys` does not know (deleted accounts) as gone: the sweep drops
    /// their listings, joins, rooms and places, and a ticket of theirs is not redeemed (this
    /// closes the race of a request in flight while its key is deleted). Otherwise as
    /// [`Finder::new`]; the server uses this.
    #[must_use]
    pub fn with_registry(
        config: &Config,
        hub: Arc<Hub>,
        bans: Arc<dyn BanCheck>,
        keys: Arc<dyn KeyLookup>,
    ) -> Self {
        let mut f = Self::new(config, hub, bans);
        // Just made: the only handle, so this always succeeds.
        if let Some(sh) = Arc::get_mut(&mut f.shared) {
            sh.keys = Some(keys);
        }
        f
    }

    /// Guest slots of an invitation room (`relay_players_per_room - 1`).
    #[must_use]
    pub fn max_guests(&self) -> u8 {
        self.shared.max_guests
    }

    /// An invitation room of `host` (an aged key at `addr`) with a ticket for each of `guests`,
    /// made directly (no HTTP, no store, no friendship check). For the relay's tests, its fuzz
    /// target and load tests only; the API never calls it.
    ///
    /// # Errors
    /// The first [`FinderError`] of making the room, inviting or accepting.
    #[cfg(any(test, feature = "testing"))]
    #[allow(clippy::type_complexity)]
    pub fn room_with_tickets(
        &self,
        host: &[u8; 32],
        guests: &[[u8; 32]],
        addr: IpAddr,
        now: u64,
    ) -> Result<(RoomId, Ticket, Vec<(Ticket, u8)>), FinderError> {
        let first = guests.first().copied().unwrap_or([0xEE; 32]);
        let (rid, host_ticket) = self.invite_room(*host, first, true, addr, now)?;
        let mut out = Vec::new();
        for (i, g) in guests.iter().enumerate() {
            if i > 0 {
                self.invite(host, &rid, *g, now)?;
            }
            out.push(self.accept_invite(g, &rid, now)?);
        }
        Ok((rid, host_ticket, out))
    }

    /// Listing lifetime, seconds.
    #[must_use]
    pub fn listing_ttl_s(&self) -> u64 {
        self.shared.listing_ttl_ms / 1000
    }

    /// Is `rom` one of `known_roms` (any well-formed id when that list is empty)?
    #[must_use]
    pub fn rom_known(&self, rom: &str) -> bool {
        rom_ok(rom) && (self.shared.known_roms.is_empty() || self.shared.known_roms.contains(rom))
    }

    /// The ticket table for the relay.
    #[must_use]
    pub fn tickets(&self) -> Tickets {
        Tickets { shared: self.shared.clone() }
    }

    /// The room table for the relay.
    #[must_use]
    pub fn rooms(&self) -> Rooms {
        Rooms { shared: self.shared.clone() }
    }

    /// Listings held (expired ones until swept).
    #[must_use]
    pub fn listing_count(&self) -> usize {
        self.shared.lst().listings.len()
    }

    /// Pending joins held (lapsed ones until swept).
    #[must_use]
    pub fn pending_count(&self) -> usize {
        self.shared.lst().pending.len()
    }

    /// Drop expired listings, join requests (their joiners get [`Event::JoinDeclined`]), tickets,
    /// invitations, idle members and rooms, and everything of banned keys (banned members are
    /// kicked). Run periodically ([`crate::sweep::spawn`]). Bans are checked with no lock held.
    pub fn sweep(&self, now: u64) {
        let sh = &self.shared;
        let keys: HashSet<Key> = {
            let g = sh.lst();
            g.listings.values().map(|l| l.host).chain(g.pending.values().map(|p| p.joiner)).collect()
        };
        let banned = sh.banned_of(keys);
        let (mut out, mut gone) = (Vec::new(), Vec::new());
        sh.lst().sweep(now, &banned, &mut out, &mut gone);
        sh.rms().unlink(&gone);
        let keys: HashSet<Key> = {
            let g = sh.rms();
            g.rooms
                .values()
                .flat_map(|r| {
                    std::iter::once(r.host)
                        .chain(r.members.iter().map(|m| m.key))
                        .chain(r.tickets.values().map(|t| t.key))
                        .chain(r.invites.keys().copied())
                })
                .collect()
        };
        let banned = sh.banned_of(keys);
        sh.rms().sweep(now, sh.idle_ms, &banned);
        sh.notify(out);
    }

    /// Forget everything of `key` (deleted account): its listing, join requests, hosted rooms
    /// and its places in other rooms (the relay is told to drop it).
    pub fn drop_key(&self, key: &Key, now: u64) {
        let sh = &self.shared;
        let (mut out, mut gone) = (Vec::new(), Vec::new());
        {
            let mut g = sh.lst();
            if let Some(lid) = g.by_host.get(key).copied() {
                g.remove_listing(&lid, &mut out, &mut gone);
            }
            for id in g.joins.get(key).cloned().unwrap_or_default() {
                g.drop_pending(&id, false, &mut out);
            }
        }
        {
            let mut r = sh.rms();
            r.unlink(&gone);
            let hosted: Vec<RoomId> = r.rooms.iter().filter(|(_, x)| x.host == *key).map(|(id, _)| *id).collect();
            for id in &hosted {
                r.remove_room(id);
            }
            // Only the rooms it takes part in: an unrelated room's block set never grows.
            let rest: Vec<RoomId> = r
                .rooms
                .iter()
                .filter(|(_, x)| x.involves(key))
                .map(|(id, _)| *id)
                .collect();
            for id in &rest {
                r.evict(id, key, true, now);
            }
        }
        sh.notify(out);
    }

    /// `a` blocked `b`: the pair is remembered (closing the race with requests that read the
    /// store before the block), join requests between them end silently, each one's listing
    /// refuses the other, and they no longer share a room (the non-host side leaves; between two
    /// guests, `a`).
    pub fn on_block(&self, a: &Key, b: &Key, now: u64) {
        let sh = &self.shared;
        let mut out = Vec::new();
        {
            let mut g = sh.lst();
            g.remember_block(pair(a, b), now, BLOCKS_MAX);
            let ids: Vec<PendingId> = g
                .pending
                .iter()
                .filter(|(_, p)| (p.joiner == *a && p.host == *b) || (p.joiner == *b && p.host == *a))
                .map(|(id, _)| *id)
                .collect();
            for id in &ids {
                g.drop_pending(id, false, &mut out);
            }
            for (host, other) in [(a, b), (b, a)] {
                if let Some(lid) = g.by_host.get(host).copied()
                    && let Some(l) = g.listings.get_mut(&lid)
                {
                    l.decline(*other);
                }
            }
        }
        {
            let mut r = sh.rms();
            let mut evictions = Vec::new();
            for (rid, room) in &r.rooms {
                if room.involves(a) && room.involves(b) {
                    evictions.push((*rid, if room.host == *a { *b } else { *a }));
                }
            }
            for (rid, k) in evictions {
                r.evict(&rid, &k, true, now);
            }
        }
        sh.notify(out);
    }

    fn publish(&self, host: Key, spec: Spec, aged: bool, now: u64) -> Result<ListingId, FinderError> {
        let sh = &self.shared;
        let (mut out, mut gone) = (Vec::new(), Vec::new());
        let r = (|| {
            let mut g = sh.lst();
            let old = g.by_host.get(&host).copied().filter(|id| g.listings.contains_key(id));
            let old_fresh = old.and_then(|id| g.listings.get(&id)).is_some_and(|l| !l.aged);
            // Check every cap before the old listing goes: a refusal leaves it as it was.
            if old.is_none() && g.listings.len() >= sh.listings_max {
                sh.try_sweep_lst(&mut g, now, &mut out, &mut gone);
                if g.listings.len() >= sh.listings_max {
                    return Err(FinderError::Unavailable);
                }
            }
            if !aged && !old_fresh && g.fresh >= sh.listings_fresh_max {
                return Err(FinderError::Unavailable);
            }
            // Refusals outlive a republish (the same host, the same game).
            let declined = old.and_then(|id| g.listings.get(&id)).map(|l| l.declined.clone()).unwrap_or_default();
            if let Some(old) = old {
                g.remove_listing(&old, &mut out, &mut gone);
            }
            let id = random16();
            let slots = spec.slots;
            g.listings.insert(
                id,
                Listing {
                    host,
                    preset: spec.preset,
                    tags: spec.tags,
                    place: spec.place,
                    slots,
                    build: spec.build,
                    rom: spec.rom,
                    host_tag: spec.host_tag,
                    friends_only: spec.friends_only,
                    aged,
                    created: now,
                    expires: now.saturating_add(sh.listing_ttl_ms),
                    pending: Vec::new(),
                    declined,
                },
            );
            g.by_host.insert(host, id);
            if !aged {
                g.fresh += 1;
            }
            // The host's game goes on: its newest live listing room follows it (lst -> rms order).
            let mut r = sh.rms();
            r.unlink(&gone);
            gone.clear();
            let live = |l: &Option<ListingId>| l.is_some_and(|l| g.listings.contains_key(&l));
            let room = r
                .rooms
                .iter()
                .filter(|(_, x)| x.host == host && x.for_listing && x.alive(now) && !live(&x.listing))
                .max_by_key(|(_, x)| x.created)
                .map(|(rid, _)| *rid);
            if let Some(rid) = room {
                if let Some(x) = r.rooms.get_mut(&rid) {
                    x.listing = Some(id);
                    x.guests = slots;
                }
                r.by_listing.retain(|_, v| *v != rid);
                r.by_listing.insert(id, rid);
            }
            Ok(id)
        })();
        sh.rms().unlink(&gone);
        sh.notify(out);
        r
    }

    fn list(&self, viewer: &Key, friends: &HashSet<Key>, blocked: &HashSet<Key>, filter: &ListingFilter, now: u64) -> Vec<ListingView> {
        let sh = &self.shared;
        // 1. Candidates, copied under `lst`.
        let mut cands: Vec<(ListingId, Key, ListingView)> = Vec::new();
        {
            let g = sh.lst();
            for (id, l) in &g.listings {
                if now >= l.expires || blocked.contains(&l.host) {
                    continue;
                }
                let friend = friends.contains(&l.host);
                if (l.friends_only && !friend && l.host != *viewer)
                    || filter.build.as_ref().is_some_and(|b| *b != l.build)
                    || filter.place.is_some_and(|p| p != l.place)
                {
                    continue;
                }
                let v = ListingView {
                    id: hex(id),
                    preset: l.preset,
                    tags: l.tags.clone(),
                    place: l.place,
                    slots: l.slots,
                    free: l.slots,
                    build: l.build.clone(),
                    rom: l.rom.clone(),
                    friends_only: l.friends_only,
                    friend,
                    age_s: now.saturating_sub(l.created) / 1000,
                    tag: l.host_tag.clone(),
                };
                cands.push((*id, l.host, v));
            }
        }
        // 2. Free slots, under `rms` alone.
        {
            let r = sh.rms();
            for (id, _, v) in &mut cands {
                v.free = r.listing_free(id, v.slots, now, sh.idle_ms);
            }
        }
        // 3. Bans and the page, unlocked.
        let (mut first, mut rest) = (Vec::new(), Vec::new());
        for (_, host, v) in cands {
            if v.free == 0 || sh.bans.banned(&host) {
                continue;
            }
            // A muted host stays visible to its friends (and to itself) only.
            if !v.friend && host != *viewer && sh.bans.muted(&host) {
                continue;
            }
            if v.friend { first.push(v) } else { rest.push(v) }
        }
        let mut rng = rand::rng();
        first.shuffle(&mut rng);
        rest.shuffle(&mut rng);
        first.extend(rest);
        first.truncate(PAGE);
        first
    }

    fn heartbeat(&self, host: &Key, id: &ListingId, now: u64) -> Option<u8> {
        let sh = &self.shared;
        let slots = {
            let mut g = sh.lst();
            let l = g.listings.get_mut(id).filter(|l| l.host == *host && now < l.expires)?;
            l.expires = now.saturating_add(sh.listing_ttl_ms);
            l.slots
        };
        Some(sh.rms().listing_free(id, slots, now, sh.idle_ms))
    }

    fn delete(&self, host: &Key, id: &ListingId) {
        let sh = &self.shared;
        let (mut out, mut gone) = (Vec::new(), Vec::new());
        {
            let mut g = sh.lst();
            if g.listings.get(id).is_some_and(|l| l.host == *host) {
                g.remove_listing(id, &mut out, &mut gone);
            }
        }
        sh.rms().unlink(&gone);
        sh.notify(out);
    }

    /// The host key and the preset id of a live listing (for `POST /v1/reports`; anonymous
    /// listings resolve too: the report names the key, the reporter never sees it).
    #[must_use]
    pub fn report_target(&self, id: &[u8; 16], now: u64) -> Option<([u8; 32], u8)> {
        self.shared.lst().listings.get(id).filter(|l| now < l.expires).map(|l| (l.host, l.preset))
    }

    /// The host and the friends-only flag of a live listing.
    fn host_of(&self, id: &ListingId, now: u64) -> Option<(Key, bool)> {
        self.shared.lst().listings.get(id).filter(|l| now < l.expires).map(|l| (l.host, l.friends_only))
    }

    /// Is this pending join still held (not dropped since it was made)?
    fn pending_live(&self, id: &PendingId) -> bool {
        self.shared.lst().pending.contains_key(id)
    }

    /// Record a join request; `(id, tell the host)`.
    fn join(&self, joiner: Key, lid: &ListingId, host: &Key, friend: bool, addr48: IpAddr, now: u64) -> Result<(PendingId, bool), FinderError> {
        let sh = &self.shared;
        let mut out = Vec::new();
        let r = (|| {
            let mut g = sh.lst();
            if !g.listings.get(lid).is_some_and(|l| l.host == *host && now < l.expires) || g.blocked(&joiner, host) {
                return Err(FinderError::NotFound);
            }
            let ids = g.listings.get(lid).map(|l| l.pending.clone()).unwrap_or_default();
            g.prune(ids, now, &mut out);
            let ids = g.joins.get(&joiner).cloned().unwrap_or_default();
            g.prune(ids, now, &mut out);
            let Some(l) = g.listings.get(lid) else { return Err(FinderError::NotFound) };
            if let Some(id) = l.pending.iter().find(|id| g.pending.get(*id).is_some_and(|p| p.joiner == joiner)) {
                return Ok((*id, false));
            }
            // A refused joiner (a ghost) goes through the same checks, so its answers look like
            // anyone's; it just never reaches the host.
            let ghost = l.declined.contains(&joiner);
            {
                // lst -> rms order.
                let r = sh.rms();
                if r.room_of(lid, now).is_some_and(|(_, room)| room.holds(&joiner, now, sh.idle_ms)) {
                    return Err(FinderError::Already);
                }
                if r.listing_free(lid, l.slots, now, sh.idle_ms) == 0 {
                    return Err(FinderError::Full);
                }
            }
            let live: Vec<&Pending> = l.pending.iter().filter_map(|id| g.pending.get(id)).filter(|p| !p.ghost).collect();
            let all = live.len();
            let strangers = live.iter().filter(|p| !p.friend).count();
            let same_site = live.iter().filter(|p| !p.friend && p.addr48 == addr48).count();
            let cap_all = sh.pending_per_listing.saturating_add(sh.friends_reserved);
            if all >= cap_all || (!friend && (strangers >= sh.pending_per_listing || same_site >= sh.per_addr48)) {
                return Err(FinderError::Busy);
            }
            if g.joins.get(&joiner).map_or(0, Vec::len) >= sh.joins_per_key {
                return Err(FinderError::Limit);
            }
            if g.pending.len() >= sh.pending_max {
                let mut gone = Vec::new();
                sh.try_sweep_lst(&mut g, now, &mut out, &mut gone);
                sh.rms().unlink(&gone);
                if g.pending.len() >= sh.pending_max || !g.listings.contains_key(lid) {
                    return Err(FinderError::Busy);
                }
            }
            let id = random16();
            let p = Pending { listing: *lid, host: *host, joiner, expires: now.saturating_add(sh.join_ttl_ms), ghost, friend, addr48 };
            g.pending.insert(id, p);
            if let Some(l) = g.listings.get_mut(lid) {
                l.pending.push(id);
            }
            g.joins.entry(joiner).or_default().push(id);
            Ok((id, !ghost))
        })();
        sh.notify(out);
        r
    }

    /// The joiner of a live pending join the host can answer.
    fn joiner_of(&self, host: &Key, pid: &PendingId, now: u64) -> Option<Key> {
        let g = self.shared.lst();
        g.pending.get(pid).filter(|p| p.host == *host && !p.ghost && now < p.expires).map(|p| p.joiner)
    }

    /// Drop a pending join silently (a block found by the handler).
    fn drop_silently(&self, pid: &PendingId) {
        let mut out = Vec::new();
        self.shared.lst().drop_pending(pid, false, &mut out);
        self.shared.notify(out);
    }

    /// The host answers; on accept, the joiner and its ticket.
    fn answer(&self, host: &Key, pid: &PendingId, accept: bool, now: u64) -> Result<Option<(Key, Ticket)>, FinderError> {
        let sh = &self.shared;
        let mut out = Vec::new();
        let r = (|| {
            let mut g = sh.lst();
            let Some(p) = g.pending.get(pid).filter(|p| p.host == *host && !p.ghost) else {
                return Err(FinderError::NotFound);
            };
            let (joiner, lid, expired) = (p.joiner, p.listing, now >= p.expires);
            if g.blocked(host, &joiner) {
                g.drop_pending(pid, false, &mut out);
                return Err(FinderError::NotFound);
            }
            if expired {
                g.drop_pending(pid, true, &mut out);
                return Err(FinderError::NotFound);
            }
            if !accept {
                g.drop_pending(pid, true, &mut out);
                if let Some(l) = g.listings.get_mut(&lid) {
                    l.decline(joiner);
                }
                return Ok(None);
            }
            // lst -> rms order.
            let mut r = sh.rms();
            let Some((rid, room)) = r.room_of(&lid, now) else { return Err(FinderError::NoRoom) };
            // No ticket that redeem would refuse, and none for someone already holding a place.
            if room.blocked.contains(&key_hash(&joiner)) {
                g.drop_pending(pid, false, &mut out);
                return Err(FinderError::NotFound);
            }
            if room.holds(&joiner, now, sh.idle_ms) || room.invites.contains_key(&joiner) {
                g.drop_pending(pid, false, &mut out);
                return Err(FinderError::Already);
            }
            let slot = room.free_slot(now, sh.idle_ms).ok_or(FinderError::Full)?;
            // Answered: the notice is retracted from the host; the joiner hears JoinAccepted.
            g.drop_pending(pid, false, &mut out);
            let t = r.mint(&rid, joiner, slot, false, now.saturating_add(sh.ticket_ttl_ms)).ok_or(FinderError::NotFound)?;
            Ok(Some((joiner, t)))
        })();
        sh.notify(out);
        r
    }

    fn room_caps(&self, r: &mut Rms, host: &Key, aged: bool, a64: IpAddr, a48: IpAddr, now: u64) -> Result<(), FinderError> {
        let sh = &self.shared;
        let per_key = if aged { sh.rooms_per_key } else { sh.rooms_per_new_key };
        let over = |r: &Rms| {
            r.by_key.get(host).copied().unwrap_or(0) >= per_key
                || r.by_addr64.get(&a64).copied().unwrap_or(0) >= sh.rooms_per_addr64
                || r.by_addr48.get(&a48).copied().unwrap_or(0) >= sh.rooms_per_addr48
        };
        if over(r) {
            // Lapsed rooms may still be counted.
            sh.try_sweep_rms(r, now);
            if over(r) {
                return Err(FinderError::Limit);
            }
        }
        if r.rooms.len() >= sh.rooms_max {
            sh.try_sweep_rms(r, now);
        }
        if r.rooms.len() >= sh.rooms_max || (!aged && r.fresh >= sh.rooms_fresh_max) {
            return Err(FinderError::Unavailable);
        }
        Ok(())
    }

    #[allow(clippy::too_many_arguments)]
    fn new_room(&self, r: &mut Rms, host: Key, listing: Option<ListingId>, guests: u8, aged: bool, addr: IpAddr, now: u64) -> Result<(RoomId, Ticket), FinderError> {
        let rid = random16();
        self.insert_room(r, rid, host, listing, guests, aged, addr, now)?;
        let t = r.mint(&rid, host, 0, true, now.saturating_add(self.shared.ticket_ttl_ms)).ok_or(FinderError::Unavailable)?;
        Ok((rid, t))
    }

    /// Make room `rid` after the room caps (per key, per address, `rooms_max`, new keys' share).
    #[allow(clippy::too_many_arguments)]
    fn insert_room(&self, r: &mut Rms, rid: RoomId, host: Key, listing: Option<ListingId>, guests: u8, aged: bool, addr: IpAddr, now: u64) -> Result<(), FinderError> {
        let sh = &self.shared;
        let (a64, a48) = (bucket_ip(addr), bucket_ip48(addr));
        self.room_caps(r, &host, aged, a64, a48, now)?;
        r.rooms.insert(
            rid,
            Room {
                host,
                addr64: a64,
                addr48: a48,
                listing,
                for_listing: listing.is_some(),
                aged,
                guests,
                members: Vec::new(),
                tickets: HashMap::new(),
                invites: HashMap::new(),
                blocked: HashSet::new(),
                kicks: Vec::new(),
                reserved: Vec::new(),
                created: now,
                expires: Arc::new(AtomicU64::new(now.saturating_add(sh.room_ttl_ms))),
                closed: Arc::new(AtomicBool::new(false)),
            },
        );
        *r.by_key.entry(host).or_insert(0) += 1;
        *r.by_addr64.entry(a64).or_insert(0) += 1;
        *r.by_addr48.entry(a48).or_insert(0) += 1;
        if !aged {
            r.fresh += 1;
        }
        if let Some(l) = listing {
            r.by_listing.insert(l, rid);
        }
        Ok(())
    }

    /// The room of the host's listing and a host ticket: a new room, or a fresh host ticket for
    /// the existing one.
    fn listing_room(&self, host: Key, lid: &ListingId, aged: bool, addr: IpAddr, now: u64) -> Result<(RoomId, Ticket), FinderError> {
        let sh = &self.shared;
        let g = sh.lst();
        let l = g.listings.get(lid).filter(|l| l.host == host && now < l.expires).ok_or(FinderError::NotFound)?;
        // A new key only hosts friends-only games.
        if !aged && !l.friends_only {
            return Err(FinderError::Limit);
        }
        let slots = l.slots;
        let mut r = sh.rms();
        if let Some((rid, _)) = r.room_of(lid, now) {
            let t = r.mint(&rid, host, 0, true, now.saturating_add(sh.ticket_ttl_ms)).ok_or(FinderError::NotFound)?;
            return Ok((rid, t));
        }
        self.new_room(&mut r, host, Some(*lid), slots, aged, addr, now)
    }

    /// An invitation room for `friend`, with the invitation; all or nothing.
    fn invite_room(&self, host: Key, friend: Key, aged: bool, addr: IpAddr, now: u64) -> Result<(RoomId, Ticket), FinderError> {
        let sh = &self.shared;
        if sh.lst().blocked(&host, &friend) {
            return Err(FinderError::NotFound);
        }
        let mut r = sh.rms();
        let made = self.new_room(&mut r, host, None, sh.max_guests, aged, addr, now)?;
        match r.rooms.get_mut(&made.0) {
            Some(room) => {
                room.invites.insert(friend, now.saturating_add(sh.invite_ttl_ms));
                Ok(made)
            }
            None => {
                r.remove_room(&made.0);
                Err(FinderError::Unavailable)
            }
        }
    }

    /// The host of a live room.
    fn room_host(&self, rid: &RoomId, now: u64) -> Option<Key> {
        self.shared.rms().rooms.get(rid).filter(|r| r.alive(now)).map(|r| r.host)
    }

    /// Invite `friend` to the host's room.
    fn invite(&self, host: &Key, rid: &RoomId, friend: Key, now: u64) -> Result<(), FinderError> {
        let sh = &self.shared;
        if sh.lst().blocked(host, &friend) {
            return Err(FinderError::NotFound);
        }
        let mut r = sh.rms();
        let room = r.rooms.get_mut(rid).filter(|x| x.host == *host && x.alive(now)).ok_or(FinderError::NotFound)?;
        if room.blocked.contains(&key_hash(&friend)) {
            return Err(FinderError::NotFound);
        }
        if room.holds(&friend, now, sh.idle_ms) {
            return Err(FinderError::Already);
        }
        room.invites.retain(|_, until| now < *until);
        if !room.invites.contains_key(&friend) && room.invites.len() >= usize::from(room.free(now, sh.idle_ms)) {
            return Err(FinderError::Full);
        }
        room.invites.insert(friend, now.saturating_add(sh.invite_ttl_ms));
        Ok(())
    }

    /// The invited `friend` takes its place: a ticket. The invitation is used only on success.
    fn accept_invite(&self, friend: &Key, rid: &RoomId, now: u64) -> Result<(Ticket, u8), FinderError> {
        let sh = &self.shared;
        let host = self.room_host(rid, now).ok_or(FinderError::NotFound)?;
        if sh.lst().blocked(friend, &host) {
            return Err(FinderError::NotFound);
        }
        let mut r = sh.rms();
        let room = r.rooms.get_mut(rid).filter(|x| x.alive(now) && x.host == host).ok_or(FinderError::NotFound)?;
        let until = room.invites.get(friend).copied().ok_or(FinderError::NotFound)?;
        if now >= until || room.blocked.contains(&key_hash(friend)) {
            room.invites.remove(friend);
            return Err(FinderError::NotFound);
        }
        if room.holds(friend, now, sh.idle_ms) {
            return Err(FinderError::Already);
        }
        let slot = room.free_slot(now, sh.idle_ms).ok_or(FinderError::Full)?;
        room.invites.remove(friend);
        let t = r.mint(rid, *friend, slot, false, now.saturating_add(sh.ticket_ttl_ms)).ok_or(FinderError::NotFound)?;
        Ok((t, slot))
    }
}

impl Tickets {
    /// Use `ticket` for the key whose [`key_hash`] is `joiner_key_hash`. Single use: the ticket
    /// becomes the room member at its slot and the room is touched. `None` for an unknown or
    /// expired ticket (an expired one is dropped), a ticket of another key (not consumed), a
    /// banned key, a key blocked in that room, or a slot that a live member of another key holds
    /// (not consumed; an idle one there is dropped and kicked). The same key in the same slot (a
    /// reconnect) replaces its old membership. Bans are checked with no lock held.
    #[must_use]
    pub fn redeem(&self, ticket: &[u8; 16], joiner_key_hash: &[u8; 32], now_ms: u64) -> Option<RoomSlot> {
        let sh = &self.shared;
        let key = {
            let mut g = sh.rms();
            let g = &mut *g;
            let rid = *g.tickets.get(ticket)?;
            let Some(room) = g.rooms.get_mut(&rid) else {
                g.tickets.remove(ticket);
                return None;
            };
            let entry = room.tickets.get(ticket)?;
            if now_ms >= entry.expires || !room.alive(now_ms) {
                room.tickets.remove(ticket);
                g.tickets.remove(ticket);
                return None;
            }
            let kh = key_hash(&entry.key);
            if kh != *joiner_key_hash || room.blocked.contains(&kh) {
                return None;
            }
            entry.key
        };
        if sh.gone(&key) {
            return None;
        }
        let mut g = sh.rms();
        let g = &mut *g;
        let rid = *g.tickets.get(ticket)?;
        let room = g.rooms.get_mut(&rid)?;
        let entry = room.tickets.get(ticket).filter(|e| e.key == key && now_ms < e.expires)?;
        let slot = entry.slot;
        let host = entry.host;
        if room.members.iter().any(|m| m.slot == slot && m.key != key && Room::fresh(m, now_ms, sh.idle_ms)) {
            return None;
        }
        // A reconnect keeps the member's `seen`, so the relay's old Toucher stays valid.
        let seen = room
            .members
            .iter()
            .find(|m| m.key == key)
            .map_or_else(|| Arc::new(AtomicU64::new(now_ms)), |m| m.seen.clone());
        seen.fetch_max(now_ms, Ordering::Relaxed);
        let mut kicked = Vec::new();
        room.members.retain(|m| {
            if m.slot == slot && m.key != key {
                kicked.push((m.slot, key_hash(&m.key)));
                false
            } else {
                m.key != key
            }
        });
        for (s, kh) in kicked {
            room.kick(s, kh, now_ms, false);
        }
        room.tickets.remove(ticket);
        g.tickets.remove(ticket);
        room.members.push(Member { slot, key, seen });
        room.expires.fetch_max(now_ms.saturating_add(sh.room_ttl_ms), Ordering::Relaxed);
        Some(RoomSlot { room: rid, slot, key_hash: *joiner_key_hash, host })
    }

    /// A new ticket for the host of `room` (slot 0), for example to reconnect. `None` unless
    /// `host_key` hosts that live room. One host ticket per room at a time.
    #[must_use]
    pub fn mint_host_ticket(&self, room: &RoomId, host_key: &[u8; 32], now_ms: u64) -> Option<Ticket> {
        let mut g = self.shared.rms();
        if !g.rooms.get(room).is_some_and(|r| r.host == *host_key && r.alive(now_ms)) {
            return None;
        }
        let ttl = self.shared.ticket_ttl_ms;
        g.mint(room, *host_key, 0, true, now_ms.saturating_add(ttl))
    }

    /// Tickets held (lapsed ones until swept).
    #[must_use]
    pub fn len(&self) -> usize {
        self.shared.rms().tickets.len()
    }

    /// True when no ticket is held.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
}

impl Rooms {
    /// The member with this slot and key hash left: its slot is free again. Nothing happens if
    /// the slot holds someone else (a stale kick). The host (slot 0, its key hash) closes the room.
    pub fn leave(&self, room: &RoomId, slot: u8, key_hash_of: &[u8; 32]) {
        let mut g = self.shared.rms();
        let Some(r) = g.rooms.get_mut(room) else { return };
        if slot == 0 && key_hash(&r.host) == *key_hash_of {
            g.remove_room(room);
            return;
        }
        r.members.retain(|m| !(m.slot == slot && key_hash(&m.key) == *key_hash_of));
    }

    /// The host kicked the guest at `slot` with this key hash (relay `KICK`): the key hash is
    /// blocked from this room ([`Rooms::is_blocked`]), always, and every ticket and invitation of
    /// that key for this room is void, also when the finder holds no matching member (it may have
    /// lapsed or left first). The member at `slot` is removed only if it has that key. True if
    /// the room exists and `slot` is a guest slot; false (nothing changes) otherwise. Every
    /// blocked key needed a ticket the host accepted, so the set stays small; should it ever pass
    /// [`BLOCKED_MAX`] the room is closed (fail closed: a kicked key is never forgotten while its
    /// room lives).
    pub fn kick(&self, room: &RoomId, slot: u8, key_hash_of: &[u8; 32]) -> bool {
        if slot == 0 {
            return false;
        }
        let mut g = self.shared.rms();
        let g = &mut *g;
        let Some(r) = g.rooms.get_mut(room) else { return false };
        r.members.retain(|m| !(m.slot == slot && key_hash(&m.key) == *key_hash_of));
        r.invites.retain(|k, _| key_hash(k) != *key_hash_of);
        let full = !r.block(*key_hash_of);
        let gone: Vec<Ticket> = r
            .tickets
            .iter()
            .filter(|(_, t)| key_hash(&t.key) == *key_hash_of)
            .map(|(id, _)| *id)
            .collect();
        for t in &gone {
            r.tickets.remove(t);
            g.tickets.remove(t);
        }
        if full {
            g.remove_room(room);
        }
        true
    }

    /// Guest slots of `room`, and whether it is a listing's room (for resume credentials).
    #[must_use]
    pub fn kind(&self, room: &RoomId) -> Option<(u8, bool)> {
        self.shared.rms().rooms.get(room).map(|r| (r.guests, r.for_listing))
    }

    /// The host re-attaches to `room` with a verified resume credential (after a restart, or
    /// after the relay dropped it). If the room is live and `host` hosts it, this is a reconnect.
    /// If it does not exist it is made again with the same id and `guests` slots (at most
    /// `relay_players_per_room - 1`), after the same caps as a new room (per key, per address
    /// of `addr`, `rooms_max`; `aged` as for a new room) and a ban check. Each `roster` guest
    /// not in `blocked` (key hashes; they are also recorded as blocked) gets its slot reserved
    /// for `reserve_ms`, re-attachable only through [`Rooms::resume_guest`]. Every `kicked` key
    /// hash (the host's RESUME list) is blocked in the room, in the roster or not, so no
    /// invitation, join or auto-accept brings it back. A `listing` room is
    /// a listing's room again: linked to the host's live listing if that has no live room yet,
    /// else to the next listing the host publishes. Should the room's block set pass
    /// [`BLOCKED_MAX`] the room is closed and the resume refused (as [`Rooms::kick`]). `None`: refuse.
    #[allow(clippy::too_many_arguments)]
    #[must_use]
    pub fn resume_host(
        &self,
        room: &RoomId,
        host: &[u8; 32],
        guests: u8,
        listing: bool,
        roster: &[(u8, [u8; 32])],
        blocked: &HashSet<[u8; 32]>,
        kicked: &[[u8; 32]],
        aged: bool,
        addr: IpAddr,
        now_ms: u64,
        reserve_ms: u64,
    ) -> Option<RoomSlot> {
        let sh = &self.shared;
        if sh.gone(host) {
            return None;
        }
        let finder = Finder { shared: sh.clone() };
        // Lock order lst -> rms (the listing link).
        let lst = listing.then(|| sh.lst());
        let mut g = sh.rms();
        let g = &mut *g;
        match g.rooms.get(room) {
            Some(r) if r.host == *host && r.alive(now_ms) => {}
            Some(_) => return None,
            None => {
                let guests = guests.clamp(1, sh.max_guests);
                let lid = lst
                    .as_ref()
                    .and_then(|l| l.by_host.get(host).copied().filter(|id| l.listings.get(id).is_some_and(|x| now_ms < x.expires)))
                    .filter(|id| g.room_of(id, now_ms).is_none());
                finder.insert_room(g, *room, *host, lid, guests, aged, addr, now_ms).ok()?;
                let r = g.rooms.get_mut(room)?;
                r.for_listing = listing;
                let mut over = false;
                for (slot, kh) in roster {
                    if blocked.contains(kh) {
                        over |= !r.block(*kh);
                    } else if (1..=guests).contains(slot) {
                        r.reserved.push((*slot, *kh, now_ms.saturating_add(reserve_ms)));
                    }
                }
                if over {
                    g.remove_room(room);
                    return None;
                }
            }
        }
        let r = g.rooms.get_mut(room)?;
        // Past the cap the room closes and the resume is refused (never a forgotten kick).
        let mut over = false;
        for kh in kicked {
            over |= !r.block(*kh);
        }
        if over {
            g.remove_room(room);
            return None;
        }
        let seen = r
            .members
            .iter()
            .find(|m| m.key == *host)
            .map_or_else(|| Arc::new(AtomicU64::new(now_ms)), |m| m.seen.clone());
        seen.fetch_max(now_ms, Ordering::Relaxed);
        r.members.retain(|m| m.key != *host);
        r.members.push(Member { slot: 0, key: *host, seen });
        r.expires.fetch_max(now_ms.saturating_add(sh.room_ttl_ms), Ordering::Relaxed);
        Some(RoomSlot { room: *room, slot: 0, key_hash: key_hash(host), host: true })
    }

    /// A guest re-attaches to the live `room` at `slot` with a verified resume credential: only
    /// into the slot the room reserved for its key hash on [`Rooms::resume_host`], or as a
    /// reconnect of the member already at that slot with that key. Not for a banned key, a key
    /// blocked in the room, or a slot a live member of another key holds. `None`: refuse.
    #[must_use]
    pub fn resume_guest(&self, room: &RoomId, slot: u8, key: &[u8; 32], now_ms: u64) -> Option<RoomSlot> {
        let sh = &self.shared;
        if slot == 0 || sh.gone(key) {
            return None;
        }
        let kh = key_hash(key);
        let mut g = sh.rms();
        let r = g.rooms.get_mut(room).filter(|r| r.alive(now_ms) && !r.closed.load(Ordering::Relaxed))?;
        if r.blocked.contains(&kh) || slot > r.guests {
            return None;
        }
        let member = r.members.iter().find(|m| m.slot == slot && m.key == *key).map(|m| m.seen.clone());
        let reserved = r.reserved.iter().position(|x| x.0 == slot && x.1 == kh && now_ms < x.2);
        if member.is_none() && reserved.is_none() {
            return None;
        }
        if r.members.iter().any(|m| m.slot == slot && m.key != *key && Room::fresh(m, now_ms, sh.idle_ms)) {
            return None;
        }
        if let Some(i) = reserved {
            r.reserved.remove(i);
        }
        let seen = member.unwrap_or_else(|| Arc::new(AtomicU64::new(now_ms)));
        seen.fetch_max(now_ms, Ordering::Relaxed);
        let mut stale = Vec::new();
        r.members.retain(|m| {
            if m.slot == slot && m.key != *key {
                stale.push(key_hash(&m.key));
            }
            m.slot != slot && m.key != *key
        });
        for k in stale {
            r.kick(slot, k, now_ms, false);
        }
        r.members.push(Member { slot, key: *key, seen });
        r.expires.fetch_max(now_ms.saturating_add(sh.room_ttl_ms), Ordering::Relaxed);
        Some(RoomSlot { room: *room, slot, key_hash: kh, host: false })
    }

    /// Close `room`: its tickets are void and its listing has no room any more.
    pub fn close(&self, room: &RoomId) {
        self.shared.rms().remove_room(room);
    }

    /// Keep `room` alive for another `room_ttl_s`. Takes the lock: prefer [`Rooms::toucher`] on the
    /// packet path. False for an unknown or lapsed room.
    pub fn touch(&self, room: &RoomId, now_ms: u64) -> bool {
        let g = self.shared.rms();
        match g.rooms.get(room).filter(|r| r.alive(now_ms)) {
            Some(r) => {
                r.expires.fetch_max(now_ms.saturating_add(self.shared.room_ttl_ms), Ordering::Relaxed);
                true
            }
            None => false,
        }
    }

    /// A lock-free handle that keeps `room` alive and, if a member with this key hash is in it,
    /// marks that member as seen. Take it once (after [`Tickets::redeem`]) and call
    /// [`Toucher::touch`] at most about once per second.
    #[must_use]
    pub fn toucher(&self, room: &RoomId, key_hash_of: &[u8; 32]) -> Option<Toucher> {
        let g = self.shared.rms();
        let r = g.rooms.get(room)?;
        let member = r.members.iter().find(|m| key_hash(&m.key) == *key_hash_of).map(|m| m.seen.clone());
        Some(Toucher { room: r.expires.clone(), closed: r.closed.clone(), member, room_ttl_ms: self.shared.room_ttl_ms })
    }

    /// `(slot, key hash)` of the members (redeemed tickets), or `None` for an unknown room.
    #[must_use]
    pub fn members(&self, room: &RoomId) -> Option<Vec<(u8, [u8; 32])>> {
        let g = self.shared.rms();
        g.rooms.get(room).map(|r| r.members.iter().map(|m| (m.slot, key_hash(&m.key))).collect())
    }

    /// Was the key with this hash dropped from `room` by a block or ban (it may not come back)?
    #[must_use]
    pub fn is_blocked(&self, room: &RoomId, key_hash_of: &[u8; 32]) -> bool {
        self.shared.rms().rooms.get(room).is_some_and(|r| r.blocked.contains(key_hash_of))
    }

    /// The `(slot, key hash)` members the relay must drop now (blocks, bans, idle), taken once;
    /// taking them frees the held slots. Pass each to [`Rooms::leave`] after dropping it.
    ///
    /// `None` when the room is gone (closed, left by its host, lapsed and swept, its host deleted
    /// or banned): the relay drops every member of it. A lapsed room that the sweep has not
    /// reached yet already answers `false` to [`Toucher::touch`].
    #[must_use]
    pub fn take_kicks(&self, room: &RoomId) -> Option<Vec<(u8, [u8; 32])>> {
        let mut g = self.shared.rms();
        let r = g.rooms.get_mut(room)?;
        if r.closed.load(Ordering::Relaxed) {
            return None;
        }
        Some(std::mem::take(&mut r.kicks).into_iter().map(|k| (k.slot, k.kh)).collect())
    }

    /// Rooms held (lapsed ones until swept).
    #[must_use]
    pub fn len(&self) -> usize {
        self.shared.rms().rooms.len()
    }

    /// True when no room is held.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
}

// ---------------------------------------------------------------------------------------------
// Rate limits.

/// The finder buckets: the key's first, then a loose per-address one.
pub struct FinderLimits {
    create: KeyedLimiter<[u8; 32]>,
    write: KeyedLimiter<[u8; 32]>,
    read: KeyedLimiter<[u8; 32]>,
    by_addr: KeyedLimiter<IpAddr>,
    min_build: u32,
}

#[derive(Clone, Copy)]
enum Gate {
    Create,
    Write,
    Read,
}

impl FinderLimits {
    /// Buckets from the config.
    #[must_use]
    pub fn new(c: &Config) -> Self {
        fn keyed<K: std::hash::Hash + Eq + Clone>(per_min: u32, burst: u32) -> KeyedLimiter<K> {
            KeyedLimiter::new(f64::from(per_min) / 60.0, f64::from(burst), LIMITER_KEYS)
        }
        Self {
            create: keyed(c.finder_create_per_min, c.finder_create_burst),
            write: keyed(c.finder_write_per_min, c.finder_write_burst),
            read: keyed(c.finder_read_per_min, c.finder_read_burst),
            by_addr: keyed(c.finder_addr_per_min, c.finder_addr_burst),
            min_build: c.min_build,
        }
    }
}

// ---------------------------------------------------------------------------------------------
// HTTP.

/// `426` with a message a player can read.
fn upgrade_required(min: u32, now: u64) -> Response {
    let message = format!("This version of SkyPC is too old for online play. Please update to build {min} or newer.");
    let mut r = (
        StatusCode::UPGRADE_REQUIRED,
        Json(serde_json::json!({ "error": "upgrade_required", "message": message, "min_build": min, "server_ms": now })),
    )
        .into_response();
    r.headers_mut().insert(HeaderName::from_static(HDR_SERVER_TIME), HeaderValue::from(now));
    r
}

fn failure(e: FinderError, now: u64) -> Response {
    let (status, code) = match e {
        FinderError::NotFound => (StatusCode::NOT_FOUND, "not_found"),
        FinderError::Already => (StatusCode::CONFLICT, "already_joined"),
        FinderError::Full => (StatusCode::CONFLICT, "full"),
        FinderError::Busy => (StatusCode::CONFLICT, "busy"),
        FinderError::Limit => (StatusCode::CONFLICT, "limit"),
        FinderError::NoRoom => (StatusCode::CONFLICT, "no_room"),
        FinderError::Unavailable => (StatusCode::SERVICE_UNAVAILABLE, "unavailable"),
    };
    error_with(status, code, now)
}

fn not_found(now: u64) -> Response {
    failure(FinderError::NotFound, now)
}

fn unavailable(now: u64) -> Response {
    failure(FinderError::Unavailable, now)
}

fn invalid(now: u64) -> Response {
    error_with(StatusCode::BAD_REQUEST, "invalid", now)
}

fn too_soon(now: u64) -> Response {
    error_with(StatusCode::TOO_MANY_REQUESTS, "too_soon", now)
}

/// Is `me` older than the new-key wait?
fn aged(st: &AppState, me: &Key, now: u64) -> bool {
    st.store()
        .cache()
        .created_ms(me)
        .is_some_and(|c| now >= c.saturating_add(st.new_key_wait_ms()))
}

/// The build check and the buckets of a finder route; `Ok` is the time and client address.
fn gate(st: &AppState, me: &Key, peer: SocketAddr, headers: &HeaderMap, kind: Gate) -> Result<(u64, IpAddr), Response> {
    let now = st.auth().now_ms();
    let l = st.finder_limits();
    if l.min_build > 0 {
        let build = headers.get(HDR_BUILD).and_then(|v| v.to_str().ok()).and_then(build_number);
        if build.is_none_or(|b| b < l.min_build) {
            return Err(upgrade_required(l.min_build, now));
        }
    }
    let limited = || error_response(AuthError::Limited, now);
    let addr = st.auth().client_addr(headers, Some(peer.ip())).ok_or_else(limited)?;
    let keyed = match kind {
        Gate::Create => &l.create,
        Gate::Write => &l.write,
        Gate::Read => &l.read,
    };
    if !keyed.allow(me, now, 1.0) || !l.by_addr.allow(&bucket_ip(addr), now, 1.0) {
        return Err(limited());
    }
    Ok((now, addr))
}

fn parse_id(s: &str) -> Option<[u8; 16]> {
    hex_array::<16>(s)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct ListingBody {
    preset: u8,
    tags: Vec<u8>,
    place: u8,
    slots: u8,
    build: String,
    rom: String,
    show_tag: bool,
    friends_only: bool,
}

/// `POST /v1/listings`.
pub async fn publish(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    body: Bytes,
) -> Response {
    let (now, _) = match gate(&st, &me, peer, &headers, Gate::Create) {
        Ok(x) => x,
        Err(r) => return r,
    };
    let Ok(b) = serde_json::from_slice::<ListingBody>(&body) else { return invalid(now) };
    let finder = st.finder();
    let mut seen = HashSet::new();
    let tags_ok = b.tags.len() <= MAX_TAGS && b.tags.iter().all(|t| usize::from(*t) < TAGS.len() && seen.insert(*t));
    let max_guests = finder.max_guests();
    if usize::from(b.preset) >= PRESETS.len()
        || !tags_ok
        || !(1..=max_guests.min(3)).contains(&b.slots)
        || !finder.rom_known(&b.rom)
    {
        return invalid(now);
    }
    let min = st.finder_limits().min_build;
    match build_number(&b.build) {
        None => return invalid(now),
        Some(n) if n < min => return upgrade_required(min, now),
        Some(_) => {}
    }
    let is_aged = aged(&st, &me, now);
    if !b.friends_only && !is_aged {
        return too_soon(now);
    }
    let host_tag = if b.show_tag {
        match st.store().call_async(move |db| db.tag_of(me)).await {
            Ok(Ok(Some(t))) => Some(t.to_string()),
            Ok(Ok(None)) => return error_response(AuthError::UnknownKey, now),
            Ok(Err(_)) | Err(_) => return unavailable(now),
        }
    } else {
        None
    };
    let spec = Spec {
        preset: b.preset,
        tags: b.tags,
        place: b.place,
        slots: b.slots,
        build: b.build,
        rom: b.rom,
        host_tag,
        friends_only: b.friends_only,
    };
    match finder.publish(me, spec, is_aged, now) {
        Ok(id) => {
            let mut body = serde_json::json!({ "id": hex(&id), "expires_s": finder.listing_ttl_s() });
            // The caller's own mute (and nobody else's) so the client can tell the player.
            if let (Some(until), Some(o)) = (st.store().cache().muted_until(&me).filter(|u| *u > now), body.as_object_mut()) {
                o.insert("muted_until_ms".to_string(), until.into());
            }
            (StatusCode::CREATED, Json(body)).into_response()
        }
        Err(e) => failure(e, now),
    }
}

/// `?build=&place=`; unknown parameters are ignored, malformed known ones are `None`.
fn filter_param(uri: &Uri) -> Option<ListingFilter> {
    let mut f = ListingFilter::default();
    let Some(q) = uri.query() else { return Some(f) };
    for pair in q.split('&') {
        if let Some(v) = pair.strip_prefix("build=") {
            if !v.is_empty() {
                build_number(v)?;
                f.build = Some(v.to_string());
            }
        } else if let Some(v) = pair.strip_prefix("place=")
            && !v.is_empty()
        {
            if v.len() > 3 || !v.bytes().all(|b| b.is_ascii_digit()) {
                return None;
            }
            f.place = Some(v.parse().ok()?);
        }
    }
    Some(f)
}

/// `GET /v1/listings?build=&place=`.
pub async fn list(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    uri: Uri,
) -> Response {
    let (now, _) = match gate(&st, &me, peer, &headers, Gate::Read) {
        Ok(x) => x,
        Err(r) => return r,
    };
    let Some(filter) = filter_param(&uri) else { return invalid(now) };
    let rel = st
        .store()
        .call_async(move |db| Ok::<_, crate::store::FriendError>((db.friends_of(me)?, db.blocked_keys(me)?)))
        .await;
    let (friends, blocked) = match rel {
        Ok(Ok((f, b))) => (f.into_iter().map(|(k, _)| k).collect::<HashSet<_>>(), b),
        Ok(Err(_)) | Err(_) => return unavailable(now),
    };
    Json(st.finder().list(&me, &friends, &blocked, &filter, now)).into_response()
}

/// `DELETE /v1/listings/{id}`: `204` whatever the id.
pub async fn delete(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Path(id): Path<String>,
) -> Response {
    if let Err(r) = gate(&st, &me, peer, &headers, Gate::Write) {
        return r;
    }
    if let Some(id) = parse_id(&id) {
        st.finder().delete(&me, &id);
    }
    StatusCode::NO_CONTENT.into_response()
}

/// `POST /v1/listings/{id}/heartbeat`.
pub async fn heartbeat(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Path(id): Path<String>,
) -> Response {
    let (now, _) = match gate(&st, &me, peer, &headers, Gate::Write) {
        Ok(x) => x,
        Err(r) => return r,
    };
    match parse_id(&id).and_then(|id| st.finder().heartbeat(&me, &id, now)) {
        Some(free) => Json(serde_json::json!({ "ok": true, "free": free })).into_response(),
        None => not_found(now),
    }
}

/// `POST /v1/listings/{id}/join`.
pub async fn join(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Path(id): Path<String>,
) -> Response {
    let (now, addr) = match gate(&st, &me, peer, &headers, Gate::Write) {
        Ok(x) => x,
        Err(r) => return r,
    };
    let finder = st.finder();
    let Some(lid) = parse_id(&id) else { return not_found(now) };
    let Some((host, friends_only)) = finder.host_of(&lid, now) else { return not_found(now) };
    if host == me || st.store().cache().banned(&host) {
        return not_found(now);
    }
    let rel = st
        .store()
        .call_async(move |db| Ok::<_, crate::store::FriendError>((db.relation(&me, &host)?, db.tag_of(me)?)))
        .await;
    let ((friends, blocked), tag) = match rel {
        Ok(Ok(((f, b), Some(t)))) => ((f, b), t.to_string()),
        Ok(Ok((_, None))) => return error_response(AuthError::UnknownKey, now),
        Ok(Err(_)) | Err(_) => return unavailable(now),
    };
    if blocked || (friends_only && !friends) {
        return not_found(now);
    }
    if !friends && !aged(&st, &me, now) {
        return too_soon(now);
    }
    // `join` re-checks the listing and the blocks recorded since the store was read.
    match finder.join(me, &lid, &host, friends, bucket_ip48(addr), now) {
        Ok((pid, tell)) => {
            let id = hex(&pid);
            if tell {
                // The host alone hears the asker's key hash (to name the PEER that may follow).
                st.hub().push_from(host, Some(me), Event::JoinRequest { id: id.clone(), tag, key_hash: key_hash(&me) });
                // Dropped meanwhile (a block, the listing gone): take the notice back.
                if !finder.pending_live(&pid) {
                    st.hub()
                        .retract(&host, |e| matches!(e, Event::JoinRequest { id: x, .. } if *x == id));
                }
            }
            (StatusCode::ACCEPTED, Json(serde_json::json!({ "pending_id": id }))).into_response()
        }
        Err(e) => failure(e, now),
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct AnswerBody {
    accept: bool,
}

/// `POST /v1/joins/{pending_id}/answer {accept}`.
pub async fn answer(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Path(id): Path<String>,
    body: Bytes,
) -> Response {
    let (now, _) = match gate(&st, &me, peer, &headers, Gate::Write) {
        Ok(x) => x,
        Err(r) => return r,
    };
    let Ok(b) = serde_json::from_slice::<AnswerBody>(&body) else { return invalid(now) };
    let Some(pid) = parse_id(&id) else { return not_found(now) };
    let finder = st.finder();
    // The host's own tag goes with the acceptance: the guest pins the host's key to it (also for
    // a listing that does not show it: whoever plays with the host knows who it is).
    let mut own_tag = String::new();
    if b.accept {
        // The relation may have changed since the request: look again.
        let Some(joiner) = finder.joiner_of(&me, &pid, now) else { return not_found(now) };
        match st
            .store()
            .call_async(move |db| Ok::<_, crate::store::FriendError>((db.relation(&me, &joiner)?, db.tag_of(me)?)))
            .await
        {
            Ok(Ok(((_, false), Some(t)))) if !st.store().cache().banned(&joiner) => own_tag = t.to_string(),
            Ok(Ok(((_, false), None))) => return error_response(AuthError::UnknownKey, now),
            Ok(Ok(_)) => {
                finder.drop_silently(&pid);
                return not_found(now);
            }
            Ok(Err(_)) | Err(_) => return unavailable(now),
        }
    }
    match finder.answer(&me, &pid, b.accept, now) {
        Ok(accepted) => {
            if let Some((joiner, ticket)) = accepted {
                st.hub().push_from(joiner, Some(me), Event::JoinAccepted { id: hex(&pid), ticket, host_key_hash: key_hash(&me), tag: own_tag });
            }
            Json(serde_json::json!({ "ok": true })).into_response()
        }
        Err(e) => failure(e, now),
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct RoomBody {
    listing_id: Option<String>,
    invite_tag: Option<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct InviteBody {
    tag: String,
}

/// A friend resolved from the tag a caller typed.
struct Friendly {
    key: Key,
    /// The friend's tag as the account has it: tags resolve by look-alike skeleton, so the
    /// caller's spelling may differ, and a client keys its pins by this string.
    tag: String,
    /// The caller's own tag.
    mine: String,
}

/// The friend `tag` of `me` (unblocked, not banned, not `me`); `Err` is the answer.
async fn friend_of(st: &AppState, me: Key, tag: &str, now: u64) -> Result<Friendly, Response> {
    let (name, number) = crate::friends::parse_tag(tag).ok_or_else(|| invalid(now))?;
    let name = name.to_string();
    let got = st
        .store()
        .call_async(move |db| -> Result<_, crate::store::FriendError> {
            let Some(other) = db.key_of_tag(&name, number)? else { return Ok(None) };
            let (friends, blocked) = db.relation(&me, &other)?;
            Ok(Some((other, friends && !blocked, db.tag_of(other)?, db.tag_of(me)?)))
        })
        .await;
    match got {
        Ok(Ok(Some((other, true, Some(theirs), Some(mine))))) if other != me && !st.store().cache().banned(&other) => {
            Ok(Friendly { key: other, tag: theirs.to_string(), mine: mine.to_string() })
        }
        Ok(Ok(_)) => Err(not_found(now)),
        Ok(Err(_)) | Err(_) => Err(unavailable(now)),
    }
}

/// `POST /v1/rooms {listing_id}` or `{invite_tag}`.
pub async fn create_room(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    body: Bytes,
) -> Response {
    let (now, addr) = match gate(&st, &me, peer, &headers, Gate::Write) {
        Ok(x) => x,
        Err(r) => return r,
    };
    let Ok(b) = serde_json::from_slice::<RoomBody>(&body) else { return invalid(now) };
    let finder = st.finder();
    let is_aged = aged(&st, &me, now);
    // Who an invitation room is for: the answer names them as the invite route does.
    let mut invitee = None;
    let made = match (b.listing_id, b.invite_tag) {
        (Some(lid), None) => {
            let Some(lid) = parse_id(&lid) else { return not_found(now) };
            finder.listing_room(me, &lid, is_aged, addr, now)
        }
        (None, Some(tag)) => {
            let friend = match friend_of(&st, me, &tag, now).await {
                Ok(x) => x,
                Err(r) => return r,
            };
            let made = finder.invite_room(me, friend.key, is_aged, addr, now);
            if let Ok((rid, _)) = &made {
                st.hub().push_from(friend.key, Some(me), Event::Invite { room: hex(rid), tag: friend.mine });
                invitee = Some((friend.tag, friend.key));
            }
            made
        }
        _ => return invalid(now),
    };
    match made {
        Ok((rid, ticket)) => {
            let mut answer = serde_json::json!({ "room": hex(&rid), "ticket": hex(&ticket), "slot": 0 });
            if let (Some((tag, friend)), Some(fields)) = (invitee, answer.as_object_mut()) {
                fields.insert("tag".into(), tag.into());
                fields.insert("key_hash".into(), hex(&key_hash(&friend)).into());
            }
            (StatusCode::CREATED, Json(answer)).into_response()
        }
        Err(e) => failure(e, now),
    }
}

/// `POST /v1/rooms/{id}/invite {tag}`: invite one more friend to the caller's room. The answer
/// names the invitee (their registered tag and key hash); only a successful invitation (the
/// caller's own live room, an unblocked friend) does, so this tells no one a key they could not
/// already invite.
pub async fn invite(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Path(id): Path<String>,
    body: Bytes,
) -> Response {
    let (now, _) = match gate(&st, &me, peer, &headers, Gate::Write) {
        Ok(x) => x,
        Err(r) => return r,
    };
    let Ok(b) = serde_json::from_slice::<InviteBody>(&body) else { return invalid(now) };
    let Some(rid) = parse_id(&id) else { return not_found(now) };
    let finder = st.finder();
    if finder.room_host(&rid, now) != Some(me) {
        return not_found(now);
    }
    let friend = match friend_of(&st, me, &b.tag, now).await {
        Ok(x) => x,
        Err(r) => return r,
    };
    match finder.invite(&me, &rid, friend.key, now) {
        Ok(()) => {
            st.hub().push_from(friend.key, Some(me), Event::Invite { room: hex(&rid), tag: friend.mine });
            Json(serde_json::json!({ "ok": true, "tag": friend.tag, "key_hash": hex(&key_hash(&friend.key)) })).into_response()
        }
        Err(e) => failure(e, now),
    }
}

/// `POST /v1/rooms/{id}/invite/accept`: the invited friend's ticket.
pub async fn accept_invite(
    State(st): State<AppState>,
    AuthedKey(me): AuthedKey,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Path(id): Path<String>,
) -> Response {
    let (now, _) = match gate(&st, &me, peer, &headers, Gate::Write) {
        Ok(x) => x,
        Err(r) => return r,
    };
    let Some(rid) = parse_id(&id) else { return not_found(now) };
    let finder = st.finder();
    let Some(host) = finder.room_host(&rid, now) else { return not_found(now) };
    if st.store().cache().banned(&host) {
        return not_found(now);
    }
    match st.store().call_async(move |db| db.relation(&me, &host)).await {
        Ok(Ok((_, false))) => {}
        Ok(Ok((_, true))) => return not_found(now),
        Ok(Err(_)) | Err(_) => return unavailable(now),
    }
    match finder.accept_invite(&me, &rid, now) {
        Ok((ticket, slot)) => Json(serde_json::json!({
            "room": hex(&rid), "ticket": hex(&ticket), "slot": slot, "host_key_hash": hex(&key_hash(&host)),
        }))
        .into_response(),
        Err(e) => failure(e, now),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::auth::{MemoryKeys, NoBans};
    use crate::clock::TestClock;
    use std::sync::OnceLock;

    #[test]
    fn build_strings_are_strict() {
        assert_eq!(build_number("120"), Some(120));
        assert_eq!(build_number("120-1a2b3c"), Some(120));
        for bad in ["", "-1", "12a", "120-", "120-XYZ", "120-1a2b3c4d5e6f7a8b9", "1234567890", "120-ab-cd", " 120"] {
            assert_eq!(build_number(bad), None, "{bad:?}");
        }
    }

    #[test]
    fn rom_strings_are_strict() {
        let h = "c838a5adf1ed32d2da8454976e5b1a1aa189c139";
        assert!(rom_ok(&format!("eu-{h}")));
        for bad in [
            "eu".to_string(),
            "eu-".to_string(),
            format!("xx-{h}"),
            "eu-c838a5ad".to_string(),
            format!("eu-{}", h.to_uppercase()),
            format!("eu-{h} "),
            format!("us-{h}0"),
        ] {
            assert!(!rom_ok(&bad), "{bad:?}");
        }
        for r in &Config::default().known_roms {
            assert!(rom_ok(r), "{r}");
        }
    }

    #[test]
    fn filter_is_strict() {
        let u = |s: &str| s.parse::<Uri>().unwrap();
        let f = filter_param(&u("/v1/listings?build=120-ab&place=7")).unwrap();
        assert_eq!((f.build.as_deref(), f.place), (Some("120-ab"), Some(7)));
        assert!(filter_param(&u("/v1/listings?place=256")).is_none());
        assert!(filter_param(&u("/v1/listings?place=-1")).is_none());
        assert!(filter_param(&u("/v1/listings?build=junk")).is_none());
        let f = filter_param(&u("/v1/listings?build=&place=&x=1")).unwrap();
        assert!(f.build.is_none() && f.place.is_none());
    }

    #[test]
    fn tables_fit_a_byte() {
        assert!(PRESETS.len() <= 256 && TAGS.len() <= 256);
    }

    /// A ban check that, once armed, takes both finder locks itself: if the finder called it with
    /// either lock held, the probe would deadlock.
    struct Probe {
        finder: OnceLock<Finder>,
        armed: AtomicBool,
        calls: AtomicU64,
    }

    impl BanCheck for Probe {
        fn banned(&self, _key: &[u8; 32]) -> bool {
            if self.armed.load(Ordering::SeqCst)
                && let Some(f) = self.finder.get()
            {
                let _ = f.listing_count();
                let _ = f.rooms().touch(&[0; 16], 0);
                self.calls.fetch_add(1, Ordering::SeqCst);
            }
            false
        }
    }

    fn spec(slots: u8) -> Spec {
        Spec {
            preset: 0,
            tags: vec![],
            place: 1,
            slots,
            build: "120".into(),
            rom: Config::default().known_roms.first().cloned().unwrap(),
            host_tag: None,
            friends_only: false,
        }
    }

    #[test]
    fn list_and_sweep_check_bans_outside_the_locks() {
        let config = Config::default();
        let clock = Arc::new(TestClock::new(1_000_000));
        let hub = Arc::new(Hub::new(&config, clock, Arc::new(MemoryKeys::default()), Arc::new(NoBans)));
        let probe = Arc::new(Probe { finder: OnceLock::new(), armed: AtomicBool::new(false), calls: AtomicU64::new(0) });
        let finder = Finder::new(&config, hub, probe.clone() as Arc<dyn BanCheck>);
        assert!(probe.finder.set(finder.clone()).is_ok());
        let now = 1_000_000;
        for n in 0..2000u16 {
            let mut k = [0u8; 32];
            k[..2].copy_from_slice(&n.to_be_bytes());
            let lid = finder.publish(k, spec(2), true, now).unwrap();
            if n < 50 {
                finder.listing_room(k, &lid, true, IpAddr::from([10, 0, (n >> 8) as u8, n as u8]), now).unwrap();
            }
        }
        probe.armed.store(true, Ordering::SeqCst);
        let (tx, rx) = std::sync::mpsc::channel();
        let f = finder.clone();
        std::thread::spawn(move || {
            let page = f.list(&[0xff; 32], &HashSet::new(), &HashSet::new(), &ListingFilter::default(), now);
            f.sweep(now);
            let _ = tx.send(page.len());
        });
        let got = rx.recv_timeout(std::time::Duration::from_secs(20)).expect("a lock was held while checking bans");
        assert_eq!(got, PAGE);
        assert!(probe.calls.load(Ordering::SeqCst) >= 2000);
    }

    #[test]
    fn block_and_ban_kicks_are_never_dropped_by_overflow() {
        let config = Config::default();
        let clock = Arc::new(TestClock::new(0));
        let hub = Arc::new(Hub::new(&config, clock, Arc::new(MemoryKeys::default()), Arc::new(NoBans)));
        let finder = Finder::new(&config, hub, Arc::new(NoBans));
        let host = [7u8; 32];
        let lid = finder.publish(host, spec(3), true, 0).unwrap();
        let (rid, _) = finder.listing_room(host, &lid, true, IpAddr::from([10, 0, 0, 1]), 0).unwrap();
        {
            let mut g = finder.shared.rms();
            let room = g.rooms.get_mut(&rid).unwrap();
            room.kick(1, [1; 32], 0, true);
            for n in 0..200u8 {
                room.kick(2, [n; 32], 20_000 + u64::from(n), false);
            }
            room.kick(3, [2; 32], 30_000, true);
        }
        let kicks = finder.rooms().take_kicks(&rid).unwrap();
        assert!(kicks.len() <= KICKS_MAX + 2);
        assert!(kicks.contains(&(1, [1; 32])), "the oldest block kick survives");
        assert!(kicks.contains(&(3, [2; 32])));
        assert!(kicks.contains(&(2, [199; 32])), "newest idle kick kept");
    }

    #[test]
    fn kick_always_blocks_and_closes_the_room_past_the_cap() {
        let config = Config::default();
        let clock = Arc::new(TestClock::new(0));
        let hub = Arc::new(Hub::new(&config, clock, Arc::new(MemoryKeys::default()), Arc::new(NoBans)));
        let finder = Finder::new(&config, hub, Arc::new(NoBans));
        let (host, g1, g2) = ([7u8; 32], [8u8; 32], [9u8; 32]);
        let ip = IpAddr::from([10, 0, 0, 1]);
        let (rid, _, ts) = finder.room_with_tickets(&host, &[g1, g2], ip, 0).unwrap();
        for ((t, _), k) in ts.iter().zip([g1, g2]) {
            assert!(finder.tickets().redeem(t, &key_hash(&k), 1).is_some());
        }
        let fill = |n: usize| {
            let mut g = finder.shared.rms();
            let room = g.rooms.get_mut(&rid).unwrap();
            for i in room.blocked.len()..n {
                let mut k = [0xAAu8; 32];
                k[..8].copy_from_slice(&(i as u64).to_be_bytes());
                room.blocked.insert(k);
            }
        };
        // Past the old cap of STICKY_KICKS_MAX the kick still blocks.
        fill(STICKY_KICKS_MAX + 5);
        assert!(finder.rooms().kick(&rid, 1, &key_hash(&g1)));
        assert!(finder.rooms().is_blocked(&rid, &key_hash(&g1)));
        // Past BLOCKED_MAX the room closes instead of forgetting anyone.
        fill(BLOCKED_MAX);
        assert!(finder.rooms().kick(&rid, 2, &key_hash(&g2)));
        assert!(finder.rooms().members(&rid).is_none(), "closed");
    }

    #[test]
    fn delete_blocks_only_where_the_key_was() {
        let config = Config::default();
        let clock = Arc::new(TestClock::new(0));
        let hub = Arc::new(Hub::new(
            &config,
            clock,
            Arc::new(MemoryKeys::default()),
            Arc::new(NoBans),
        ));
        let finder = Finder::new(&config, hub, Arc::new(NoBans));
        let (h1, h2, x, y) = ([1u8; 32], [2u8; 32], [3u8; 32], [4u8; 32]);
        let (r1, _, ts) = finder
            .room_with_tickets(&h1, &[x], IpAddr::from([10, 0, 0, 1]), 0)
            .unwrap();
        let (r2, _, _) = finder
            .room_with_tickets(&h2, &[y], IpAddr::from([10, 0, 0, 2]), 0)
            .unwrap();
        assert!(
            finder
                .tickets()
                .redeem(&ts[0].0, &key_hash(&x), 1)
                .is_some()
        );
        finder.drop_key(&x, 2);
        assert!(
            finder.rooms().is_blocked(&r1, &key_hash(&x)),
            "its own room keeps it out"
        );
        let g = finder.shared.rms();
        assert!(
            g.rooms.get(&r2).unwrap().blocked.is_empty(),
            "an unrelated room is untouched"
        );
    }

    #[test]
    fn deleted_keys_are_swept_and_cannot_redeem() {
        let config = Config::default();
        let clock = Arc::new(TestClock::new(0));
        let keys = Arc::new(MemoryKeys::default());
        let hub = Arc::new(Hub::new(&config, clock, keys.clone(), Arc::new(NoBans)));
        let finder = Finder::with_registry(&config, hub, Arc::new(NoBans), keys.clone());
        let (host, g1, other) = ([7u8; 32], [8u8; 32], [9u8; 32]);
        for k in [host, g1, other] {
            keys.insert(k);
        }
        let (rid, _, ts) = finder
            .room_with_tickets(&host, &[g1], IpAddr::from([10, 0, 0, 1]), 0)
            .unwrap();
        let lid = finder.publish(other, spec(2), true, 0).unwrap();
        // Deleted while its ticket was out (the store row is gone; the finder was not told yet).
        keys.remove(&g1);
        assert!(
            finder
                .tickets()
                .redeem(&ts[0].0, &key_hash(&g1), 1)
                .is_none(),
            "a deleted key redeems nothing"
        );
        keys.remove(&other);
        finder.sweep(2);
        assert!(
            finder.host_of(&lid, 2).is_none(),
            "the deleted host's listing is swept"
        );
        let g = finder.shared.rms();
        assert!(
            !g.rooms.get(&rid).unwrap().involves(&g1),
            "the deleted guest's places are swept"
        );
    }

    #[test]
    fn evict_closes_the_room_past_the_cap() {
        let config = Config::default();
        let clock = Arc::new(TestClock::new(0));
        let hub = Arc::new(Hub::new(
            &config,
            clock,
            Arc::new(MemoryKeys::default()),
            Arc::new(NoBans),
        ));
        let finder = Finder::new(&config, hub, Arc::new(NoBans));
        let (host, g1) = ([7u8; 32], [8u8; 32]);
        let (rid, _, ts) = finder
            .room_with_tickets(&host, &[g1], IpAddr::from([10, 0, 0, 1]), 0)
            .unwrap();
        assert!(
            finder
                .tickets()
                .redeem(&ts[0].0, &key_hash(&g1), 1)
                .is_some()
        );
        {
            let mut g = finder.shared.rms();
            let room = g.rooms.get_mut(&rid).unwrap();
            for i in 0..BLOCKED_MAX {
                let mut k = [0xAAu8; 32];
                k[..8].copy_from_slice(&(i as u64).to_be_bytes());
                room.blocked.insert(k);
            }
        }
        finder.on_block(&host, &g1, 2);
        assert!(
            finder.rooms().members(&rid).is_none(),
            "closed, nobody forgotten"
        );
    }

    #[test]
    fn resume_kicked_lists_cannot_pass_the_cap() {
        let config = Config::default();
        let clock = Arc::new(TestClock::new(0));
        let hub = Arc::new(Hub::new(
            &config,
            clock,
            Arc::new(MemoryKeys::default()),
            Arc::new(NoBans),
        ));
        let finder = Finder::new(&config, hub, Arc::new(NoBans));
        let host = [7u8; 32];
        let ip = IpAddr::from([10, 0, 0, 1]);
        let list = |base: u64, n: usize| -> Vec<[u8; 32]> {
            (0..n as u64)
                .map(|i| {
                    let mut k = [0xBBu8; 32];
                    k[..8].copy_from_slice(&(base + i).to_be_bytes());
                    k
                })
                .collect()
        };
        let none = HashSet::new();
        // One list past the cap: refused, no room left behind.
        let rid = [1u8; 16];
        let big = list(0, BLOCKED_MAX + 1);
        assert!(
            finder
                .rooms()
                .resume_host(&rid, &host, 3, false, &[], &none, &big, true, ip, 0, 1000)
                .is_none()
        );
        assert!(finder.rooms().members(&rid).is_none());
        // Repeated resumes of a live room with fresh lists: the set never passes the cap; the
        // room closes instead.
        let rid = [2u8; 16];
        let mut closed = false;
        for round in 0..4u64 {
            let l = list(round * 1_000_000, BLOCKED_MAX / 2 + 1);
            if finder
                .rooms()
                .resume_host(&rid, &host, 3, false, &[], &none, &l, true, ip, 1, 1000)
                .is_none()
            {
                closed = true;
                break;
            }
            let g = finder.shared.rms();
            assert!(g.rooms.get(&rid).unwrap().blocked.len() <= BLOCKED_MAX);
        }
        assert!(
            closed,
            "the room closes once its block set would pass the cap"
        );
        assert!(finder.rooms().members(&rid).is_none());
    }

    #[test]
    fn kick_blocks_and_voids_tickets_without_a_matching_member() {
        let config = Config::default();
        let clock = Arc::new(TestClock::new(0));
        let hub = Arc::new(Hub::new(&config, clock, Arc::new(MemoryKeys::default()), Arc::new(NoBans)));
        let finder = Finder::new(&config, hub, Arc::new(NoBans));
        let (host, g1) = ([7u8; 32], [8u8; 32]);
        let (rid, _, ts) = finder.room_with_tickets(&host, &[g1], IpAddr::from([10, 0, 0, 1]), 0).unwrap();
        // The guest never redeemed its ticket: no member at slot 1, the ticket is still out.
        assert!(finder.rooms().members(&rid).unwrap().iter().all(|(s, _)| *s != 1));
        assert!(finder.rooms().kick(&rid, 1, &key_hash(&g1)));
        assert!(finder.rooms().is_blocked(&rid, &key_hash(&g1)));
        assert!(finder.tickets().redeem(&ts[0].0, &key_hash(&g1), 1).is_none(), "its ticket is void");
        assert!(!finder.rooms().kick(&rid, 0, &key_hash(&host)), "never the host");
    }

    #[test]
    fn block_memory_evicts_oldest_when_full() {
        let mut l = Lst::default();
        let k = |n: u8| ([n; 32], [n.wrapping_add(100); 32]);
        for n in 0..4u8 {
            l.remember_block(k(n), u64::from(n), 3);
        }
        assert!(!l.blocks.contains_key(&k(0)), "oldest evicted");
        for n in 1..4u8 {
            assert!(l.blocks.contains_key(&k(n)), "{n} kept");
        }
        // Refreshing a pair moves it to the back.
        l.remember_block(k(1), 10, 3);
        l.remember_block(k(5), 11, 3);
        assert!(l.blocks.contains_key(&k(1)) && l.blocks.contains_key(&k(5)));
        assert!(!l.blocks.contains_key(&k(2)));
        assert!(l.blocks.len() <= 3);
    }

    #[test]
    fn toucher_needs_no_lock() {
        let config = Config::default();
        let clock = Arc::new(TestClock::new(0));
        let hub = Arc::new(Hub::new(&config, clock, Arc::new(MemoryKeys::default()), Arc::new(NoBans)));
        let finder = Finder::new(&config, hub, Arc::new(NoBans));
        let host = [7u8; 32];
        let lid = finder.publish(host, spec(1), true, 0).unwrap();
        let (rid, t) = finder.listing_room(host, &lid, true, IpAddr::from([10, 0, 0, 1]), 0).unwrap();
        let s = finder.tickets().redeem(&t, &key_hash(&host), 1).unwrap();
        let toucher = finder.rooms().toucher(&rid, &s.key_hash).unwrap();
        // Touch while the room lock is held elsewhere: no deadlock, and it counts.
        {
            let _held = finder.shared.rms();
            assert!(toucher.touch(100_000));
        }
        finder.sweep(150_000);
        assert!(finder.rooms().members(&rid).is_some(), "kept alive past the 120 s room TTL");
    }
}
