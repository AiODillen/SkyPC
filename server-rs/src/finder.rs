//! Party finder: listings, join consent, rooms, invitations and relay tickets. In memory only.
//!
//! | Route | Answer |
//! | --- | --- |
//! | `POST /v1/listings {preset, tags, place, slots, build, rom, show_tag, friends_only}` | `201 {"id", "expires_s"}`; replaces the caller's listing |
//! | `GET /v1/listings?build=&place=` | `200 [listing]`: at most 50, friends' first, each group shuffled |
//! | `DELETE /v1/listings/{id}` | `204`, always |
//! | `POST /v1/listings/{id}/heartbeat` | `200 {"ok", "free"}`; `404` unless the caller's live listing |
//! | `POST /v1/listings/{id}/join` | `202 {"pending_id"}`; the host gets [`Event::JoinRequest`] |
//! | `POST /v1/joins/{pending_id}/answer {accept}` | `200 {"ok"}` (host only); the joiner gets [`Event::JoinAccepted`] or [`Event::JoinDeclined`] |
//! | `POST /v1/rooms {listing_id}` or `{invite_tag}` | `201 {"room", "ticket", "slot": 0}`: the host's own ticket |
//! | `POST /v1/rooms/{id}/invite {tag}` | `200 {"ok"}`: invites one more friend to the caller's room |
//! | `POST /v1/rooms/{id}/invite/accept` | `200 {"room", "ticket", "slot"}` for the invited friend |
//!
//! A listing in `GET`: `{"id", "preset", "tags", "place", "slots", "free", "build", "rom",
//! "friends_only", "friend", "age_s", "tag"?}` (`tag` only with `show_tag`). Ids (listing, pending
//! join, room) and tickets are random 128-bit values in lowercase hex, never sequential. No
//! answer, event or listing carries an address.
//!
//! # Build check
//!
//! Every finder route needs the header [`HDR_BUILD`] (`X-Skypc-Build`) with the client's build,
//! `<number>` or `<number>-<hex>` (for example `120-1a2b3c`); `POST /v1/listings` also carries it as
//! `build`. A build number below `min_build`, or a missing or malformed header (builds from before
//! the finder), gets `426 {"error": "upgrade_required", "message", "min_build"}` with a readable
//! message. The header is not signed: it is a compatibility gate, not a security check.
//!
//! # Titles
//!
//! There is no free text: a listing's title is `preset`, an index into [`PRESETS`], plus up to
//! [`MAX_TAGS`] distinct indices into [`TAGS`]. Clients show their own translations of those
//! tables (the English text here is the reference). `rom` is the ROM region and hash,
//! `eu|us|jp-<8 to 64 hex>`.
//!
//! # Consent
//!
//! A join request reserves nothing. It reaches the host as a [`Event::JoinRequest`] (with the
//! joiner's tag) and lapses after `join_ttl_s` (30). Only when the host accepts is a ticket made:
//! a random 128-bit single-use token in the room's table, bound to the joiner's key hash
//! ([`key_hash`]), valid `ticket_ttl_s` (30) and holding one slot until it is redeemed at the relay
//! ([`Tickets::redeem`]) or lapses. Accepting needs the room ([`POST /v1/rooms`]) to exist. An
//! "auto-accept" setting is the client's: it answers every request itself.
//!
//! A refused request, one that lapsed and one whose listing went away all end in the same
//! [`Event::JoinDeclined`] (the lapsed one at the next sweep). A request dropped because of a block
//! ends silently.
//!
//! # Generic answers
//!
//! | Status | `error` | When |
//! | --- | --- | --- |
//! | 400 | `invalid` | body, query or tag malformed |
//! | 404 | `not_found` | unknown or expired listing, pending join, room or invitation; not the caller's; host or joiner blocked either way; friends-only listing of a non-friend; banned host; one's own listing |
//! | 409 | `already_joined` | the joiner already holds a ticket or a place in that listing's room |
//! | 409 | `full` | no free slot (join, accept, invitation accept) |
//! | 409 | `busy` | the listing holds `finder_pending_per_listing` (16) pending joins |
//! | 409 | `limit` | the caller holds `finder_joins_per_key` (4) pending joins, or its rooms are at the per-key (2) or per-address (4) cap |
//! | 409 | `no_room` | accept before the host made the room |
//! | 409 | `exists` | the listing already has a room |
//! | 426 | `upgrade_required` | see above |
//! | 429 | `too_soon` | a public listing from a key younger than `new_key_wait_s` (friends-only is allowed) |
//! | 429 | `rate_limited` | the key's bucket (`finder_create_*`, `finder_write_*`, `finder_read_*`), then the loose address bucket |
//! | 503 | `unavailable` | a global cap is reached or the store is busy |
//!
//! # Rooms
//!
//! A room is made by its host for one listing or for invited friends. Slot 0 is the host's; guest
//! slots are `1..=slots` of the listing (`relay_players_per_room - 1` for invitation rooms). A key
//! hosts at most `relay_rooms_per_key` (2) rooms and one address (IPv6 by /64) at most
//! `relay_rooms_per_addr` (4); the address is kept in memory for that count only. A room lives
//! `room_ttl_s` (120) after it was last touched ([`Rooms::touch`], also on redeem) and outlives
//! its listing. [`Rooms::leave`] frees a slot (the host leaving closes the room).
//!
//! A block between the host and a member (or ticket holder, or invitee) of the host's room drops
//! that member: its slot is freed, its key hash is recorded so it cannot come back
//! ([`Rooms::is_blocked`]) and the relay is told by [`Rooms::take_kicks`]. Between two guests, the
//! one who blocked leaves (a guest cannot kick another).
//!
//! All state sits behind one mutex that is never held across an await, while calling the
//! store or while pushing events.
use std::collections::{HashMap, HashSet};
use std::net::{IpAddr, SocketAddr};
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

use crate::auth::{AuthError, AuthedKey, BanCheck, HDR_SERVER_TIME, bucket_ip, error_response, error_with, hex_array};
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
/// Longest build string, bytes.
const MAX_BUILD_LEN: usize = 26;
/// Least time between two sweeps triggered by a full table, milliseconds.
const SWEEP_RETRY_MS: u64 = 1000;
/// Tracked keys and addresses in the finder buckets.
const LIMITER_KEYS: usize = 1 << 16;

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

fn rom_ok(s: &str) -> bool {
    let Some((region, hash)) = s.split_once('-') else { return false };
    matches!(region, "eu" | "us" | "jp")
        && (8..=64).contains(&hash.len())
        && hash.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

// ---------------------------------------------------------------------------------------------
// The table.

struct Listing {
    host: [u8; 32],
    preset: u8,
    tags: Vec<u8>,
    place: u8,
    slots: u8,
    build: String,
    rom: String,
    host_tag: Option<String>,
    friends_only: bool,
    created: u64,
    expires: u64,
    room: Option<RoomId>,
    pending: Vec<PendingId>,
}

struct Pending {
    listing: ListingId,
    host: [u8; 32],
    joiner: [u8; 32],
    expires: u64,
}

struct TicketEntry {
    key: [u8; 32],
    slot: u8,
    host: bool,
    expires: u64,
}

struct Room {
    host: [u8; 32],
    /// Bucketed client address of the host when it made the room, for the per-address cap.
    addr: IpAddr,
    listing: Option<ListingId>,
    guests: u8,
    /// `(slot, key)` of redeemed tickets.
    members: Vec<(u8, [u8; 32])>,
    tickets: HashMap<Ticket, TicketEntry>,
    invites: HashMap<[u8; 32], u64>,
    /// Key hashes that may not come back.
    blocked: HashSet<[u8; 32]>,
    /// `(slot, key hash)` the relay must drop.
    kicks: Vec<(u8, [u8; 32])>,
    expires: u64,
}

impl Room {
    /// Guest slots held by members and live tickets.
    fn occupied(&self, now: u64) -> HashSet<u8> {
        let mut s: HashSet<u8> = self.members.iter().map(|(slot, _)| *slot).filter(|s| *s != 0).collect();
        s.extend(self.tickets.values().filter(|t| !t.host && now < t.expires).map(|t| t.slot));
        s
    }

    fn free(&self, now: u64) -> u8 {
        let used = u8::try_from(self.occupied(now).len()).unwrap_or(u8::MAX);
        self.guests.saturating_sub(used)
    }

    fn free_slot(&self, now: u64) -> Option<u8> {
        let used = self.occupied(now);
        (1..=self.guests).find(|s| !used.contains(s))
    }

    /// Does `key` hold a place (member or live ticket)?
    fn holds(&self, key: &[u8; 32], now: u64) -> bool {
        self.members.iter().any(|(_, k)| k == key) || self.tickets.values().any(|t| t.key == *key && now < t.expires)
    }
}

/// A join request dropped: who to tell (if anybody) and which notice to retract from the host.
struct Notice {
    joiner: [u8; 32],
    host: [u8; 32],
    id: PendingId,
    tell: bool,
}

#[derive(Default)]
struct Table {
    listings: HashMap<ListingId, Listing>,
    by_host: HashMap<[u8; 32], ListingId>,
    pending: HashMap<PendingId, Pending>,
    joins: HashMap<[u8; 32], Vec<PendingId>>,
    rooms: HashMap<RoomId, Room>,
    tickets: HashMap<Ticket, RoomId>,
    rooms_by_key: HashMap<[u8; 32], usize>,
    rooms_by_addr: HashMap<IpAddr, usize>,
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

impl Table {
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
            out.push(Notice { joiner: p.joiner, host: p.host, id: *id, tell });
        }
    }

    /// Drop the lapsed pending joins of listing `lid`.
    fn prune_listing(&mut self, lid: &ListingId, now: u64, out: &mut Vec<Notice>) {
        let ids: Vec<PendingId> = self.listings.get(lid).map(|l| l.pending.clone()).unwrap_or_default();
        for id in ids {
            if self.pending.get(&id).is_some_and(|p| now >= p.expires) {
                self.drop_pending(&id, true, out);
            }
        }
    }

    /// Drop the lapsed pending joins of `joiner`.
    fn prune_joiner(&mut self, joiner: &[u8; 32], now: u64, out: &mut Vec<Notice>) {
        let ids = self.joins.get(joiner).cloned().unwrap_or_default();
        for id in ids {
            if self.pending.get(&id).is_some_and(|p| now >= p.expires) {
                self.drop_pending(&id, true, out);
            }
        }
    }

    fn remove_listing(&mut self, lid: &ListingId, out: &mut Vec<Notice>) {
        let Some(l) = self.listings.get(lid) else { return };
        for id in l.pending.clone() {
            self.drop_pending(&id, true, out);
        }
        let Some(l) = self.listings.remove(lid) else { return };
        if self.by_host.get(&l.host) == Some(lid) {
            self.by_host.remove(&l.host);
        }
        if let Some(r) = l.room.and_then(|r| self.rooms.get_mut(&r)) {
            r.listing = None;
        }
    }

    fn remove_room(&mut self, rid: &RoomId) {
        let Some(r) = self.rooms.remove(rid) else { return };
        for t in r.tickets.keys() {
            self.tickets.remove(t);
        }
        dec(&mut self.rooms_by_key, &r.host);
        dec(&mut self.rooms_by_addr, &r.addr);
        if let Some(l) = r.listing.and_then(|l| self.listings.get_mut(&l)) {
            l.room = None;
        }
    }

    fn listing_free(&self, l: &Listing, now: u64) -> u8 {
        match l.room.and_then(|r| self.rooms.get(&r)) {
            Some(room) => room.free(now),
            None => l.slots,
        }
    }

    /// Make a ticket for `key` in room `rid` at `slot`.
    fn mint(&mut self, rid: &RoomId, key: [u8; 32], slot: u8, host: bool, expires: u64) -> Option<Ticket> {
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

    /// Take everything `key` holds in room `rid` (member, tickets, invitation); `kick` records it
    /// for the relay and keeps it out.
    fn evict(&mut self, rid: &RoomId, key: &[u8; 32], kick: bool) {
        let Some(room) = self.rooms.get_mut(rid) else { return };
        let gone: Vec<Ticket> = room.tickets.iter().filter(|(_, t)| t.key == *key).map(|(id, _)| *id).collect();
        for t in &gone {
            room.tickets.remove(t);
            self.tickets.remove(t);
        }
        room.invites.remove(key);
        let kh = key_hash(key);
        let mut slots = Vec::new();
        room.members.retain(|(s, k)| {
            if k == key {
                slots.push(*s);
                false
            } else {
                true
            }
        });
        if kick {
            room.blocked.insert(kh);
            for s in slots {
                room.kicks.push((s, kh));
            }
        }
    }
}

struct Shared {
    state: Mutex<Table>,
    hub: Arc<Hub>,
    bans: Arc<dyn BanCheck>,
    listing_ttl_ms: u64,
    join_ttl_ms: u64,
    ticket_ttl_ms: u64,
    invite_ttl_ms: u64,
    room_ttl_ms: u64,
    listings_max: usize,
    pending_max: usize,
    pending_per_listing: usize,
    joins_per_key: usize,
    rooms_max: usize,
    rooms_per_key: usize,
    rooms_per_addr: usize,
    max_guests: u8,
}

impl Shared {
    fn lock(&self) -> MutexGuard<'_, Table> {
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// Tell joiners about dropped requests and retract the host's notices. Call without the lock.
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

    fn sweep_locked(&self, g: &mut Table, now: u64, out: &mut Vec<Notice>) {
        g.last_sweep = Some(now);
        let dead: Vec<ListingId> = g
            .listings
            .iter()
            .filter(|(_, l)| now >= l.expires || self.bans.banned(&l.host))
            .map(|(id, _)| *id)
            .collect();
        for id in &dead {
            g.remove_listing(id, out);
        }
        let lapsed: Vec<PendingId> = g
            .pending
            .iter()
            .filter(|(_, p)| now >= p.expires || self.bans.banned(&p.joiner))
            .map(|(id, _)| *id)
            .collect();
        for id in &lapsed {
            g.drop_pending(id, true, out);
        }
        let rooms: Vec<RoomId> = g
            .rooms
            .iter()
            .filter(|(_, r)| now >= r.expires || self.bans.banned(&r.host))
            .map(|(id, _)| *id)
            .collect();
        for id in &rooms {
            g.remove_room(id);
        }
        let state = &mut *g;
        for room in state.rooms.values_mut() {
            let gone: Vec<Ticket> = room.tickets.iter().filter(|(_, t)| now >= t.expires).map(|(id, _)| *id).collect();
            for t in &gone {
                room.tickets.remove(t);
                state.tickets.remove(t);
            }
            room.invites.retain(|_, until| now < *until);
        }
    }

    /// A sweep from a full table, at most once per [`SWEEP_RETRY_MS`].
    fn try_sweep(&self, g: &mut Table, now: u64, out: &mut Vec<Notice>) {
        if g.last_sweep.is_some_and(|l| now.abs_diff(l) < SWEEP_RETRY_MS) {
            return;
        }
        self.sweep_locked(g, now, out);
    }
}

/// The finder's tables: listings, pending joins, rooms and tickets. Cheap to clone.
#[derive(Clone)]
pub struct Finder {
    shared: Arc<Shared>,
}

/// The relay's view of tickets (Task 8). Cheap to clone; shares the finder's table.
#[derive(Clone)]
pub struct Tickets {
    shared: Arc<Shared>,
}

/// The relay's view of rooms (Task 8). Cheap to clone; shares the finder's table.
#[derive(Clone)]
pub struct Rooms {
    shared: Arc<Shared>,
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
    /// `409 exists`.
    Exists,
    /// `503 unavailable`.
    Unavailable,
}

impl Finder {
    /// Empty tables with the limits of `config`; events go through `hub`, and keys `bans` bans
    /// are treated as gone.
    #[must_use]
    pub fn new(config: &Config, hub: Arc<Hub>, bans: Arc<dyn BanCheck>) -> Self {
        let ms = |s: u64| s.saturating_mul(1000);
        let max_guests = u8::try_from(config.relay_players_per_room.saturating_sub(1)).unwrap_or(u8::MAX).max(1);
        Self {
            shared: Arc::new(Shared {
                state: Mutex::new(Table::default()),
                hub,
                bans,
                listing_ttl_ms: ms(config.listing_ttl_s),
                join_ttl_ms: ms(config.join_ttl_s),
                ticket_ttl_ms: ms(config.ticket_ttl_s),
                invite_ttl_ms: ms(config.invite_ttl_s),
                room_ttl_ms: ms(config.room_ttl_s),
                listings_max: config.listings_max.max(1),
                pending_max: config.finder_pending_max.max(1),
                pending_per_listing: config.finder_pending_per_listing.max(1),
                joins_per_key: config.finder_joins_per_key.max(1),
                rooms_max: config.rooms_max.max(1),
                rooms_per_key: usize::try_from(config.relay_rooms_per_key).unwrap_or(usize::MAX).max(1),
                rooms_per_addr: usize::try_from(config.relay_rooms_per_addr).unwrap_or(usize::MAX).max(1),
                max_guests,
            }),
        }
    }

    /// Guest slots of an invitation room (`relay_players_per_room - 1`).
    #[must_use]
    pub fn max_guests(&self) -> u8 {
        self.shared.max_guests
    }

    /// Listing lifetime, seconds.
    #[must_use]
    pub fn listing_ttl_s(&self) -> u64 {
        self.shared.listing_ttl_ms / 1000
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
        self.shared.lock().listings.len()
    }

    /// Pending joins held (lapsed ones until swept).
    #[must_use]
    pub fn pending_count(&self) -> usize {
        self.shared.lock().pending.len()
    }

    /// Drop expired listings, join requests (their joiners get [`Event::JoinDeclined`]), tickets,
    /// invitations and rooms, and everything of banned keys. Run periodically
    /// ([`crate::sweep::spawn`]).
    pub fn sweep(&self, now: u64) {
        let mut out = Vec::new();
        {
            let mut g = self.shared.lock();
            self.shared.sweep_locked(&mut g, now, &mut out);
        }
        self.shared.notify(out);
    }

    /// Forget everything of `key` (deleted account): its listing, join requests, hosted rooms
    /// and its places in other rooms (the relay is told to drop it).
    pub fn drop_key(&self, key: &[u8; 32]) {
        let mut out = Vec::new();
        {
            let mut g = self.shared.lock();
            if let Some(lid) = g.by_host.get(key).copied() {
                g.remove_listing(&lid, &mut out);
            }
            for id in g.joins.get(key).cloned().unwrap_or_default() {
                g.drop_pending(&id, false, &mut out);
            }
            let hosted: Vec<RoomId> = g.rooms.iter().filter(|(_, r)| r.host == *key).map(|(id, _)| *id).collect();
            for id in &hosted {
                g.remove_room(id);
            }
            let rest: Vec<RoomId> = g.rooms.keys().copied().collect();
            for id in &rest {
                g.evict(id, key, true);
            }
        }
        self.shared.notify(out);
    }

    /// `a` blocked `b`: drop join requests between them, and the non-host side of any room they
    /// share (between two guests, `a` leaves).
    pub fn on_block(&self, a: &[u8; 32], b: &[u8; 32]) {
        let mut out = Vec::new();
        {
            let mut g = self.shared.lock();
            let ids: Vec<PendingId> = g
                .pending
                .iter()
                .filter(|(_, p)| (p.joiner == *a && p.host == *b) || (p.joiner == *b && p.host == *a))
                .map(|(id, _)| *id)
                .collect();
            for id in &ids {
                g.drop_pending(id, false, &mut out);
            }
            let mut evictions = Vec::new();
            for (rid, r) in &g.rooms {
                let involved = |k: &[u8; 32]| {
                    r.host == *k || r.members.iter().any(|(_, m)| m == k) || r.tickets.values().any(|t| t.key == *k) || r.invites.contains_key(k)
                };
                if !(involved(a) && involved(b)) {
                    continue;
                }
                let leaver = if r.host == *a { *b } else { *a };
                evictions.push((*rid, leaver));
            }
            for (rid, k) in evictions {
                g.evict(&rid, &k, true);
            }
        }
        self.shared.notify(out);
    }

    fn publish(&self, host: [u8; 32], spec: Spec, now: u64) -> Result<ListingId, FinderError> {
        let mut out = Vec::new();
        let r = {
            let mut g = self.shared.lock();
            let old = g.by_host.get(&host).copied();
            let mut room = None;
            if let Some(old) = old {
                room = g.listings.get(&old).and_then(|l| l.room);
                g.remove_listing(&old, &mut out);
            }
            if g.listings.len() >= self.shared.listings_max {
                self.shared.try_sweep(&mut g, now, &mut out);
            }
            if g.listings.len() >= self.shared.listings_max {
                Err(FinderError::Unavailable)
            } else {
                let id = random16();
                // The host's game goes on: its room follows it to the new listing.
                if let Some(r) = room.and_then(|r| g.rooms.get_mut(&r)) {
                    r.listing = Some(id);
                    r.guests = spec.slots;
                }
                g.listings.insert(
                    id,
                    Listing {
                        host,
                        preset: spec.preset,
                        tags: spec.tags,
                        place: spec.place,
                        slots: spec.slots,
                        build: spec.build,
                        rom: spec.rom,
                        host_tag: spec.host_tag,
                        friends_only: spec.friends_only,
                        created: now,
                        expires: now.saturating_add(self.shared.listing_ttl_ms),
                        room,
                        pending: Vec::new(),
                    },
                );
                g.by_host.insert(host, id);
                Ok(id)
            }
        };
        self.shared.notify(out);
        r
    }

    fn list(
        &self,
        viewer: &[u8; 32],
        friends: &HashSet<[u8; 32]>,
        blocked: &HashSet<[u8; 32]>,
        filter: &ListingFilter,
        now: u64,
    ) -> Vec<ListingView> {
        let (mut first, mut rest) = (Vec::new(), Vec::new());
        {
            let g = self.shared.lock();
            for (id, l) in &g.listings {
                if now >= l.expires || blocked.contains(&l.host) || self.shared.bans.banned(&l.host) {
                    continue;
                }
                let friend = friends.contains(&l.host);
                if l.friends_only && !friend && l.host != *viewer {
                    continue;
                }
                if filter.build.as_ref().is_some_and(|b| *b != l.build) || filter.place.is_some_and(|p| p != l.place) {
                    continue;
                }
                let free = g.listing_free(l, now);
                if free == 0 {
                    continue;
                }
                let v = ListingView {
                    id: hex(id),
                    preset: l.preset,
                    tags: l.tags.clone(),
                    place: l.place,
                    slots: l.slots,
                    free,
                    build: l.build.clone(),
                    rom: l.rom.clone(),
                    friends_only: l.friends_only,
                    friend,
                    age_s: now.saturating_sub(l.created) / 1000,
                    tag: l.host_tag.clone(),
                };
                if friend { first.push(v) } else { rest.push(v) }
            }
        }
        let mut rng = rand::rng();
        first.shuffle(&mut rng);
        rest.shuffle(&mut rng);
        first.extend(rest);
        first.truncate(PAGE);
        first
    }

    fn heartbeat(&self, host: &[u8; 32], id: &ListingId, now: u64) -> Option<u8> {
        let mut g = self.shared.lock();
        let ttl = self.shared.listing_ttl_ms;
        let l = g.listings.get_mut(id).filter(|l| l.host == *host && now < l.expires)?;
        l.expires = now.saturating_add(ttl);
        let l = g.listings.get(id)?;
        Some(g.listing_free(l, now))
    }

    fn delete(&self, host: &[u8; 32], id: &ListingId) {
        let mut out = Vec::new();
        {
            let mut g = self.shared.lock();
            if g.listings.get(id).is_some_and(|l| l.host == *host) {
                g.remove_listing(id, &mut out);
            }
        }
        self.shared.notify(out);
    }

    /// The host and the friends-only flag of a live listing.
    fn host_of(&self, id: &ListingId, now: u64) -> Option<([u8; 32], bool)> {
        let g = self.shared.lock();
        g.listings.get(id).filter(|l| now < l.expires).map(|l| (l.host, l.friends_only))
    }

    /// Record a join request; `(id, new)`.
    fn join(&self, joiner: [u8; 32], lid: &ListingId, host: &[u8; 32], now: u64) -> Result<(PendingId, bool), FinderError> {
        let mut out = Vec::new();
        let r = {
            let mut g = self.shared.lock();
            self.join_locked(&mut g, joiner, lid, host, now, &mut out)
        };
        self.shared.notify(out);
        r
    }

    fn join_locked(
        &self,
        g: &mut Table,
        joiner: [u8; 32],
        lid: &ListingId,
        host: &[u8; 32],
        now: u64,
        out: &mut Vec<Notice>,
    ) -> Result<(PendingId, bool), FinderError> {
        if !g.listings.get(lid).is_some_and(|l| l.host == *host && now < l.expires) {
            return Err(FinderError::NotFound);
        }
        g.prune_listing(lid, now, out);
        g.prune_joiner(&joiner, now, out);
        let Some(l) = g.listings.get(lid) else { return Err(FinderError::NotFound) };
        if let Some(id) = l.pending.iter().find(|id| g.pending.get(*id).is_some_and(|p| p.joiner == joiner)) {
            return Ok((*id, false));
        }
        if l.room.and_then(|r| g.rooms.get(&r)).is_some_and(|r| r.holds(&joiner, now)) {
            return Err(FinderError::Already);
        }
        if g.listing_free(l, now) == 0 {
            return Err(FinderError::Full);
        }
        if l.pending.len() >= self.shared.pending_per_listing {
            return Err(FinderError::Busy);
        }
        if g.joins.get(&joiner).map_or(0, Vec::len) >= self.shared.joins_per_key {
            return Err(FinderError::Limit);
        }
        if g.pending.len() >= self.shared.pending_max {
            self.shared.try_sweep(g, now, out);
            if g.pending.len() >= self.shared.pending_max {
                return Err(FinderError::Busy);
            }
        }
        let id = random16();
        g.pending.insert(id, Pending { listing: *lid, host: *host, joiner, expires: now.saturating_add(self.shared.join_ttl_ms) });
        if let Some(l) = g.listings.get_mut(lid) {
            l.pending.push(id);
        }
        g.joins.entry(joiner).or_default().push(id);
        Ok((id, true))
    }

    /// The host answers; on accept, the joiner and its ticket.
    fn answer(&self, host: &[u8; 32], pid: &PendingId, accept: bool, now: u64) -> Result<Option<([u8; 32], Ticket)>, FinderError> {
        let mut out = Vec::new();
        let r = {
            let mut g = self.shared.lock();
            self.answer_locked(&mut g, host, pid, accept, now, &mut out)
        };
        self.shared.notify(out);
        r
    }

    fn answer_locked(
        &self,
        g: &mut Table,
        host: &[u8; 32],
        pid: &PendingId,
        accept: bool,
        now: u64,
        out: &mut Vec<Notice>,
    ) -> Result<Option<([u8; 32], Ticket)>, FinderError> {
        let Some(p) = g.pending.get(pid) else { return Err(FinderError::NotFound) };
        if p.host != *host {
            return Err(FinderError::NotFound);
        }
        let (joiner, lid) = (p.joiner, p.listing);
        if now >= p.expires || self.shared.bans.banned(&joiner) {
            g.drop_pending(pid, true, out);
            return Err(FinderError::NotFound);
        }
        if !accept {
            g.drop_pending(pid, true, out);
            return Ok(None);
        }
        let Some(rid) = g.listings.get(&lid).and_then(|l| l.room).filter(|r| g.rooms.contains_key(r)) else {
            return Err(FinderError::NoRoom);
        };
        let slot = g.rooms.get(&rid).and_then(|r| r.free_slot(now)).ok_or(FinderError::Full)?;
        // Answered: the notice is retracted from the host, the joiner hears JoinAccepted instead.
        g.drop_pending(pid, false, out);
        let t = g
            .mint(&rid, joiner, slot, false, now.saturating_add(self.shared.ticket_ttl_ms))
            .ok_or(FinderError::NotFound)?;
        Ok(Some((joiner, t)))
    }

    /// Make a room (for `listing`, or an invitation room) and the host's ticket.
    fn create_room(&self, host: [u8; 32], listing: Option<&ListingId>, addr: IpAddr, now: u64) -> Result<(RoomId, Ticket), FinderError> {
        let mut out = Vec::new();
        let r = {
            let mut g = self.shared.lock();
            self.create_room_locked(&mut g, host, listing, addr, now, &mut out)
        };
        self.shared.notify(out);
        r
    }

    fn create_room_locked(
        &self,
        g: &mut Table,
        host: [u8; 32],
        listing: Option<&ListingId>,
        addr: IpAddr,
        now: u64,
        out: &mut Vec<Notice>,
    ) -> Result<(RoomId, Ticket), FinderError> {
        let addr = bucket_ip(addr);
        let mut guests = self.shared.max_guests;
        if let Some(lid) = listing {
            let l = g.listings.get(lid).filter(|l| l.host == host && now < l.expires).ok_or(FinderError::NotFound)?;
            if l.room.is_some_and(|r| g.rooms.contains_key(&r)) {
                return Err(FinderError::Exists);
            }
            guests = l.slots;
        }
        if g.rooms_by_key.get(&host).copied().unwrap_or(0) >= self.shared.rooms_per_key
            || g.rooms_by_addr.get(&addr).copied().unwrap_or(0) >= self.shared.rooms_per_addr
        {
            // Lapsed rooms may still be counted.
            self.shared.try_sweep(g, now, out);
            if g.rooms_by_key.get(&host).copied().unwrap_or(0) >= self.shared.rooms_per_key
                || g.rooms_by_addr.get(&addr).copied().unwrap_or(0) >= self.shared.rooms_per_addr
            {
                return Err(FinderError::Limit);
            }
        }
        if g.rooms.len() >= self.shared.rooms_max {
            self.shared.try_sweep(g, now, out);
            if g.rooms.len() >= self.shared.rooms_max {
                return Err(FinderError::Unavailable);
            }
        }
        let rid = random16();
        g.rooms.insert(
            rid,
            Room {
                host,
                addr,
                listing: listing.copied(),
                guests,
                members: Vec::new(),
                tickets: HashMap::new(),
                invites: HashMap::new(),
                blocked: HashSet::new(),
                kicks: Vec::new(),
                expires: now.saturating_add(self.shared.room_ttl_ms),
            },
        );
        *g.rooms_by_key.entry(host).or_insert(0) += 1;
        *g.rooms_by_addr.entry(addr).or_insert(0) += 1;
        if let Some(l) = listing.and_then(|lid| g.listings.get_mut(lid)) {
            l.room = Some(rid);
        }
        let t = g
            .mint(&rid, host, 0, true, now.saturating_add(self.shared.ticket_ttl_ms))
            .ok_or(FinderError::Unavailable)?;
        Ok((rid, t))
    }

    /// The host of a live room.
    fn room_host(&self, rid: &RoomId, now: u64) -> Option<[u8; 32]> {
        self.shared.lock().rooms.get(rid).filter(|r| now < r.expires).map(|r| r.host)
    }

    /// Invite `friend` to the host's room.
    fn invite(&self, host: &[u8; 32], rid: &RoomId, friend: [u8; 32], now: u64) -> Result<(), FinderError> {
        let mut g = self.shared.lock();
        let ttl = self.shared.invite_ttl_ms;
        let room = g.rooms.get_mut(rid).filter(|r| r.host == *host && now < r.expires).ok_or(FinderError::NotFound)?;
        if room.blocked.contains(&key_hash(&friend)) {
            return Err(FinderError::NotFound);
        }
        if room.holds(&friend, now) {
            return Err(FinderError::Already);
        }
        room.invites.retain(|_, until| now < *until);
        let open = room.invites.len();
        if !room.invites.contains_key(&friend) && open >= usize::from(room.free(now)) {
            return Err(FinderError::Full);
        }
        room.invites.insert(friend, now.saturating_add(ttl));
        Ok(())
    }

    /// The invited `friend` takes its place: a ticket.
    fn accept_invite(&self, friend: &[u8; 32], rid: &RoomId, now: u64) -> Result<(Ticket, u8), FinderError> {
        let mut g = self.shared.lock();
        let ttl = self.shared.ticket_ttl_ms;
        let room = g.rooms.get_mut(rid).filter(|r| now < r.expires).ok_or(FinderError::NotFound)?;
        let until = room.invites.remove(friend).ok_or(FinderError::NotFound)?;
        if now >= until || room.blocked.contains(&key_hash(friend)) {
            return Err(FinderError::NotFound);
        }
        let slot = room.free_slot(now).ok_or(FinderError::Full)?;
        let t = g.mint(rid, *friend, slot, false, now.saturating_add(ttl)).ok_or(FinderError::NotFound)?;
        Ok((t, slot))
    }
}

impl Tickets {
    /// Use `ticket` for the key whose [`key_hash`] is `joiner_key_hash`. Single use: the ticket
    /// becomes the room member at its slot (replacing whoever held that slot) and the room is
    /// touched. `None` for an unknown or expired ticket (an expired one is dropped), a ticket of
    /// another key (not consumed), a banned key or a key blocked in that room.
    #[must_use]
    pub fn redeem(&self, ticket: &[u8; 16], joiner_key_hash: &[u8; 32], now_ms: u64) -> Option<RoomSlot> {
        let mut g = self.shared.lock();
        let g = &mut *g;
        let rid = *g.tickets.get(ticket)?;
        let room_ttl = self.shared.room_ttl_ms;
        let Some(room) = g.rooms.get_mut(&rid) else {
            g.tickets.remove(ticket);
            return None;
        };
        let entry = room.tickets.get(ticket)?;
        if now_ms >= entry.expires || now_ms >= room.expires {
            room.tickets.remove(ticket);
            g.tickets.remove(ticket);
            return None;
        }
        let kh = key_hash(&entry.key);
        if kh != *joiner_key_hash || room.blocked.contains(&kh) || self.shared.bans.banned(&entry.key) {
            return None;
        }
        let entry = room.tickets.remove(ticket)?;
        g.tickets.remove(ticket);
        room.members.retain(|(s, k)| *s != entry.slot && *k != entry.key);
        room.members.push((entry.slot, entry.key));
        room.expires = now_ms.saturating_add(room_ttl);
        Some(RoomSlot { room: rid, slot: entry.slot, key_hash: kh, host: entry.host })
    }

    /// A new ticket for the host of `room` (slot 0), for example to reconnect. `None` unless
    /// `host_key` hosts that live room.
    #[must_use]
    pub fn mint_host_ticket(&self, room: &RoomId, host_key: &[u8; 32], now_ms: u64) -> Option<Ticket> {
        let mut g = self.shared.lock();
        if !g.rooms.get(room).is_some_and(|r| r.host == *host_key && now_ms < r.expires) {
            return None;
        }
        let ttl = self.shared.ticket_ttl_ms;
        g.mint(room, *host_key, 0, true, now_ms.saturating_add(ttl))
    }

    /// Tickets held (lapsed ones until swept).
    #[must_use]
    pub fn len(&self) -> usize {
        self.shared.lock().tickets.len()
    }

    /// True when no ticket is held.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
}

impl Rooms {
    /// The member at `slot` left: its slot is free again. The host's slot (0) closes the room.
    pub fn leave(&self, room: &RoomId, slot: u8) {
        let mut g = self.shared.lock();
        if slot == 0 {
            g.remove_room(room);
            return;
        }
        if let Some(r) = g.rooms.get_mut(room) {
            r.members.retain(|(s, _)| *s != slot);
        }
    }

    /// Close `room`: its tickets are void and its listing has no room any more.
    pub fn close(&self, room: &RoomId) {
        self.shared.lock().remove_room(room);
    }

    /// Keep `room` alive for another `room_ttl_s` (the relay calls this on traffic). False for
    /// an unknown or lapsed room.
    pub fn touch(&self, room: &RoomId, now_ms: u64) -> bool {
        let mut g = self.shared.lock();
        let ttl = self.shared.room_ttl_ms;
        match g.rooms.get_mut(room).filter(|r| now_ms < r.expires) {
            Some(r) => {
                r.expires = now_ms.saturating_add(ttl);
                true
            }
            None => false,
        }
    }

    /// `(slot, key hash)` of the members (redeemed tickets), or `None` for an unknown room.
    #[must_use]
    pub fn members(&self, room: &RoomId) -> Option<Vec<(u8, [u8; 32])>> {
        let g = self.shared.lock();
        g.rooms.get(room).map(|r| r.members.iter().map(|(s, k)| (*s, key_hash(k))).collect())
    }

    /// Was the key with this hash dropped from `room` by a block (it may not come back)?
    #[must_use]
    pub fn is_blocked(&self, room: &RoomId, key_hash: &[u8; 32]) -> bool {
        self.shared.lock().rooms.get(room).is_some_and(|r| r.blocked.contains(key_hash))
    }

    /// The `(slot, key hash)` members the relay must drop now (blocks), taken once.
    #[must_use]
    pub fn take_kicks(&self, room: &RoomId) -> Vec<(u8, [u8; 32])> {
        let mut g = self.shared.lock();
        g.rooms.get_mut(room).map(|r| std::mem::take(&mut r.kicks)).unwrap_or_default()
    }

    /// Rooms held (lapsed ones until swept).
    #[must_use]
    pub fn len(&self) -> usize {
        self.shared.lock().rooms.len()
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
    let message = format!(
        "This version of SkyPC is too old for online play. Please update to build {min} or newer."
    );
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
        FinderError::Exists => (StatusCode::CONFLICT, "exists"),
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

/// The build check and the buckets of a finder route; `Ok` is the time, `Err` the answer.
fn gate(st: &AppState, me: &[u8; 32], peer: SocketAddr, headers: &HeaderMap, kind: Gate) -> Result<(u64, IpAddr), Response> {
    let now = st.auth().now_ms();
    let l = st.finder_limits();
    let build = headers.get(HDR_BUILD).and_then(|v| v.to_str().ok()).and_then(build_number);
    if build.is_none_or(|b| b < l.min_build) {
        return Err(upgrade_required(l.min_build, now));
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
    let mut seen = HashSet::new();
    let tags_ok = b.tags.len() <= MAX_TAGS && b.tags.iter().all(|t| usize::from(*t) < TAGS.len() && seen.insert(*t));
    let max_guests = st.finder().max_guests();
    if usize::from(b.preset) >= PRESETS.len() || !tags_ok || !(1..=max_guests.min(3)).contains(&b.slots) || !rom_ok(&b.rom) {
        return invalid(now);
    }
    let min = st.finder_limits().min_build;
    match build_number(&b.build) {
        None => return invalid(now),
        Some(n) if n < min => return upgrade_required(min, now),
        Some(_) => {}
    }
    if !b.friends_only {
        let aged = st
            .store()
            .cache()
            .created_ms(&me)
            .is_some_and(|c| now >= c.saturating_add(st.new_key_wait_ms()));
        if !aged {
            return error_with(StatusCode::TOO_MANY_REQUESTS, "too_soon", now);
        }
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
    match st.finder().publish(me, spec, now) {
        Ok(id) => (
            StatusCode::CREATED,
            Json(serde_json::json!({ "id": hex(&id), "expires_s": st.finder().listing_ttl_s() })),
        )
            .into_response(),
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
    let (now, _) = match gate(&st, &me, peer, &headers, Gate::Write) {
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
    match finder.join(me, &lid, &host, now) {
        Ok((pid, new)) => {
            let id = hex(&pid);
            if new {
                st.hub().push_from(host, Some(me), Event::JoinRequest { id: id.clone(), tag });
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
    match st.finder().answer(&me, &pid, b.accept, now) {
        Ok(accepted) => {
            if let Some((joiner, ticket)) = accepted {
                st.hub().push_from(joiner, Some(me), Event::JoinAccepted { ticket });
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

/// The key of friend `tag` of `me` (unblocked, not banned, not `me`) and `me`'s own tag;
/// `Err` is the answer.
async fn friend_of(st: &AppState, me: [u8; 32], tag: &str, now: u64) -> Result<([u8; 32], String), Response> {
    let (name, number) = crate::friends::parse_tag(tag).ok_or_else(|| invalid(now))?;
    let name = name.to_string();
    let got = st
        .store()
        .call_async(move |db| -> Result<_, crate::store::FriendError> {
            let Some(other) = db.key_of_tag(&name, number)? else { return Ok(None) };
            let (friends, blocked) = db.relation(&me, &other)?;
            let mine = db.tag_of(me)?;
            Ok(Some((other, friends && !blocked, mine)))
        })
        .await;
    match got {
        Ok(Ok(Some((other, true, Some(mine))))) if other != me && !st.store().cache().banned(&other) => {
            Ok((other, mine.to_string()))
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
    let made = match (b.listing_id, b.invite_tag) {
        (Some(lid), None) => {
            let Some(lid) = parse_id(&lid) else { return not_found(now) };
            finder.create_room(me, Some(&lid), addr, now)
        }
        (None, Some(tag)) => {
            let (friend, mine) = match friend_of(&st, me, &tag, now).await {
                Ok(x) => x,
                Err(r) => return r,
            };
            let made = finder.create_room(me, None, addr, now);
            if let Ok((rid, _)) = &made {
                if let Err(e) = finder.invite(&me, rid, friend, now) {
                    return failure(e, now);
                }
                st.hub().push_from(friend, Some(me), Event::Invite { room: hex(rid), tag: mine });
            }
            made
        }
        _ => return invalid(now),
    };
    match made {
        Ok((rid, ticket)) => (
            StatusCode::CREATED,
            Json(serde_json::json!({ "room": hex(&rid), "ticket": hex(&ticket), "slot": 0 })),
        )
            .into_response(),
        Err(e) => failure(e, now),
    }
}

/// `POST /v1/rooms/{id}/invite {tag}`: invite one more friend to the caller's room.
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
    let (friend, mine) = match friend_of(&st, me, &b.tag, now).await {
        Ok(x) => x,
        Err(r) => return r,
    };
    match finder.invite(&me, &rid, friend, now) {
        Ok(()) => {
            st.hub().push_from(friend, Some(me), Event::Invite { room: hex(&rid), tag: mine });
            Json(serde_json::json!({ "ok": true })).into_response()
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
        Ok((ticket, slot)) => Json(serde_json::json!({ "room": hex(&rid), "ticket": hex(&ticket), "slot": slot })).into_response(),
        Err(e) => failure(e, now),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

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
        assert!(rom_ok("eu-c838a5ad"));
        assert!(rom_ok(&format!("jp-{}", "a".repeat(64))));
        for bad in ["eu", "eu-", "xx-c838a5ad", "eu-c838a5a", "eu-C838A5AD", "eu-c838a5ad ", &format!("us-{}", "a".repeat(65))] {
            assert!(!rom_ok(bad), "{bad:?}");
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
}
