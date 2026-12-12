//! The UDP relay: a pure state machine ([`Relay::handle`], [`Relay::tick`]) and a thin socket
//! runner ([`serve::serve`]). The wire format is in [`wire`].
//!
//! # Flow
//!
//! 1. **HELLO** (64 bytes, zero padded) gets a **COOKIE** (18 bytes): an HMAC of the source address
//!    and the time window ([`session`]). Nothing is stored per address: a fixed-size per-source
//!    sketch ([`sketch`]; three tiers: IPv6 /64, /48 and /32, IPv4 /32, /24 and /16; it runs in
//!    the worker) and then a global bucket cap the answers. A forged-address flood costs one HMAC per packet and never gets an answer larger
//!    than its request; one source cannot take the global budget.
//! 2. **JOIN** carries the cookie, a finder ticket, the joiner's Ed25519 key, an ephemeral X25519
//!    key and the identity signature over (cookie || ticket || ephemeral). Without a valid
//!    cookie for its source address it is dropped silently. Then the per-source and global JOIN
//!    limits, the signature, X25519 and [`Tickets::redeem`]. Every refusal after the cookie is
//!    the same 2-byte **REFUSED**. Success: **WELCOME** (connection id, slot, the relay's
//!    ephemeral key, a MAC under the new down key as key confirmation) and **PEER** notices both
//!    ways. Both sides derive two keys with HKDF-SHA256: the up key (label 0x01) MACs the
//!    client's messages, the down key (label 0x02) seals the relay's. A rejoin that replaces the
//!    same key's connection sends that connection's GONE only to another address.
//! 3. Member messages (DATA, KEEP, LEAVE, KICK, TRANSFER, REBIND) carry the connection id, a
//!    counter and a 16-byte MAC (up key) over the whole datagram, body included. Check order:
//!    connection known, source address
//!    (REBIND: cookie of the new address instead), **MAC (constant time) before any state
//!    changes**, the connection's packet and byte buckets (junk counts), room live, the replay
//!    window (1024, jumps of at most 2^20), then the operation.
//! 4. DATA is forwarded as a sealed **DELIVER** (sender slot, counter, ciphertext) in a star: a guest to the
//!    host, the host to one guest or all ([`wire::TO_ALL`]). Costs: global egress first, then the
//!    member's share (60 % of the room's rate unless the others are idle), then the room bucket
//!    (32 KiB/s, 64 KiB) or, for the host after a TRANSFER announce, the one-time 512 KiB
//!    reserve ([`room`]). The relay never reads the ciphertext.
//!
//! The relay touches the finder's room through a [`Toucher`] at most once a second per member,
//! checks [`Toucher::live`] on every packet (a closed room stops at once), polls
//! [`Rooms::take_kicks`] once a second per room, drops members idle for `relay_idle_s` and calls
//! [`Rooms::leave`] for every member it drops. Everything it sends a member (DELIVER, KEEP_ACK,
//! PEER, GONE, REBOUND) is sealed with that connection's down key and relay counter. Control messages carry slots and key hashes, never
//! addresses; the relay logs nothing but counters ([`Stats`]).
//!
//! # Bounds
//!
//! Connections at most `rooms_max * relay_players_per_room`, rooms at most `rooms_max` (swept
//! when the finder's room is gone); the per-source limits are fixed arrays. Before a valid
//! cookie nothing is stored at all.
pub mod replay;
pub mod room;
pub mod serve;
pub mod session;
pub mod sketch;
pub mod wire;

use std::collections::{HashMap, HashSet};
use std::net::SocketAddr;
use std::sync::{Arc, PoisonError, RwLock};

use ed25519_dalek::{Signature, VerifyingKey};

use crate::config::Config;
use crate::finder::{Finder, RoomId, Rooms, Tickets, Toucher, key_hash};
use crate::limits::TokenBucket;

use self::replay::ReplayWindow;
use self::room::{Budget, RelayRoom, overhead};
use self::session::{CookieKeys, Transcript, down_key, mac_key, mac_ok, random32, x25519, x25519_public};
use self::sketch::SourceLimit;
use self::wire::{ConnId, Member, Op, Packet, gone, peer};

/// A member's touch reaches the finder at most this often, milliseconds.
pub const TOUCH_EVERY_MS: u64 = 1000;
/// A room's kicks are polled this often, milliseconds.
pub const POLL_EVERY_MS: u64 = 1000;
/// Other members count as idle (for the share rule) after this long without forwarded DATA.
pub const OTHERS_IDLE_MS: u64 = 2000;

/// The (connection, address) pairs that proved themselves: the socket reader's fast path.
pub type Known = Arc<RwLock<HashSet<(ConnId, SocketAddr)>>>;

/// A datagram to send.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Out {
    /// Destination.
    pub dst: SocketAddr,
    /// Payload.
    pub bytes: Vec<u8>,
}

/// Counters (no addresses, keys or ids): what the relay may log.
#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct Stats {
    /// Cookies sent.
    pub hello: u64,
    /// HELLOs over the per-source or global limit.
    pub hello_limited: u64,
    /// Datagrams the parser refused.
    pub malformed: u64,
    /// JOIN/REBIND with a cookie that is not valid for the source address.
    pub bad_cookie: u64,
    /// JOIN/REBIND over the per-source or global limit.
    pub join_limited: u64,
    /// REFUSED answers.
    pub refused: u64,
    /// Successful JOINs.
    pub joined: u64,
    /// Successful REBINDs.
    pub rebound: u64,
    /// Member messages with an unknown connection id.
    pub unknown_conn: u64,
    /// Member messages from another address than the connection's.
    pub wrong_addr: u64,
    /// Member messages with a wrong MAC.
    pub bad_mac: u64,
    /// Member messages over the connection's packet or byte bucket.
    pub conn_limited: u64,
    /// Member messages with a repeated, too old or too far ahead counter.
    pub replayed: u64,
    /// DATA with no recipient (or a non-host TRANSFER).
    pub no_route: u64,
    /// DATA over the room budget or the member's share.
    pub over_budget: u64,
    /// DATA over the global egress bucket.
    pub egress_limited: u64,
    /// DATA forwarded.
    pub forwarded: u64,
    /// Transfer announces taken.
    pub transfers: u64,
    /// Transfer announces refused (too soon).
    pub transfer_limited: u64,
    /// Members kicked (host, block, ban).
    pub kicked: u64,
    /// Members dropped as idle.
    pub idle: u64,
    /// Rooms closed.
    pub closed_rooms: u64,
}

impl std::fmt::Display for Stats {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let s = self;
        write!(
            f,
            "hello={} hello_limited={} malformed={} bad_cookie={} join_limited={} refused={} joined={} rebound={} \
             unknown_conn={} wrong_addr={} bad_mac={} conn_limited={} replayed={} no_route={} over_budget={} \
             egress_limited={} forwarded={} transfers={} transfer_limited={} kicked={} idle={} closed_rooms={}",
            s.hello,
            s.hello_limited,
            s.malformed,
            s.bad_cookie,
            s.join_limited,
            s.refused,
            s.joined,
            s.rebound,
            s.unknown_conn,
            s.wrong_addr,
            s.bad_mac,
            s.conn_limited,
            s.replayed,
            s.no_route,
            s.over_budget,
            s.egress_limited,
            s.forwarded,
            s.transfers,
            s.transfer_limited,
            s.kicked,
            s.idle,
            s.closed_rooms
        )
    }
}

struct Conn {
    room: RoomId,
    slot: u8,
    kh: [u8; 32],
    addr: SocketAddr,
    key: [u8; 32],
    down: [u8; 32],
    rctr: u64,
    replay: ReplayWindow,
    toucher: Toucher,
    seen: u64,
    touched: u64,
    last_data: u64,
    pkts: TokenBucket,
    bytes: TokenBucket,
    share: TokenBucket,
}

#[derive(Clone, Copy)]
struct ConnLimits {
    pkts_per_s: f64,
    pkts_burst: f64,
    bytes_per_s: f64,
    bytes_burst: f64,
    share_per_s: f64,
    share_burst: f64,
}

/// The relay's state. Single-threaded: the runner owns it.
pub struct Relay {
    tickets: Tickets,
    dir: Rooms,
    cookies: CookieKeys,
    conns: HashMap<ConnId, Conn>,
    rooms: HashMap<RoomId, RelayRoom>,
    known: Known,
    hello_src: SourceLimit,
    hello_global: TokenBucket,
    join_src: SourceLimit,
    join_global: TokenBucket,
    egress: TokenBucket,
    players: u8,
    idle_ms: u64,
    replay_window: u32,
    budget: Budget,
    conn_limits: ConnLimits,
    max_conns: usize,
    max_rooms: usize,
    stats: Stats,
    #[cfg(feature = "testing")]
    panic_next: bool,
}

impl Conn {
    /// The next relay counter for a sealed message to this connection.
    fn next(&mut self) -> u64 {
        self.rctr = self.rctr.saturating_add(1);
        self.rctr
    }

    fn gone(&mut self, reason: u8) -> Out {
        let n = self.next();
        Out { dst: self.addr, bytes: wire::gone(&self.down, n, reason) }
    }

    fn peer(&mut self, slot: u8, event: u8, kh: &[u8; 32]) -> Out {
        let n = self.next();
        Out { dst: self.addr, bytes: wire::peer(&self.down, n, slot, event, kh) }
    }
}

fn random16() -> [u8; 16] {
    let mut b = [0u8; 16];
    for (o, i) in b.iter_mut().zip(random32().iter()) {
        *o = *i;
    }
    b
}

fn verify(key: &[u8; 32], msg: &[u8], sig: &[u8; 64]) -> bool {
    VerifyingKey::from_bytes(key).is_ok_and(|vk| vk.verify_strict(msg, &Signature::from_bytes(sig)).is_ok())
}

#[allow(clippy::cast_precision_loss)]
fn f(n: usize) -> f64 {
    n as f64
}

impl Relay {
    /// A relay over `finder`'s tickets and rooms with the limits of `config`; cookie secrets are
    /// random and made now (a new process invalidates every cookie).
    #[must_use]
    pub fn new(config: &Config, finder: &Finder, now_ms: u64) -> Self {
        let players = u8::try_from(config.relay_players_per_room).unwrap_or(u8::MAX).clamp(2, 4);
        let max_rooms = config.rooms_max.max(1);
        let share = f64::from(config.relay_member_share_pct.clamp(1, 100)) / 100.0;
        Self {
            tickets: finder.tickets(),
            dir: finder.rooms(),
            cookies: CookieKeys::new(now_ms),
            conns: HashMap::new(),
            rooms: HashMap::new(),
            known: Arc::new(RwLock::new(HashSet::new())),
            hello_src: SourceLimit::new(
                config.relay_hello_per_src_per_s,
                config.relay_hello_per_48_per_s,
                config.relay_hello_per_32_per_s,
            ),
            hello_global: TokenBucket::new(f64::from(config.relay_hello_per_s), f64::from(config.relay_hello_burst)),
            join_src: SourceLimit::new(
                config.relay_join_per_src_per_s,
                config.relay_join_per_48_per_s,
                config.relay_join_per_32_per_s,
            ),
            join_global: TokenBucket::new(
                f64::from(config.relay_join_global_per_s),
                f64::from(config.relay_join_global_burst),
            ),
            egress: TokenBucket::new(
                f64::from(config.relay_egress_bytes_per_s),
                f64::from(config.relay_egress_bytes_per_s),
            ),
            players,
            idle_ms: config.relay_idle_s.saturating_mul(1000),
            replay_window: config.relay_replay_window,
            budget: Budget {
                rate: config.relay_room_bytes_per_s,
                bucket: config.relay_room_bucket_bytes,
                reserve: config.relay_room_burst_bytes,
                announce_every_ms: config.relay_transfer_interval_s.saturating_mul(1000),
            },
            conn_limits: ConnLimits {
                pkts_per_s: f64::from(config.relay_conn_pkts_per_s),
                pkts_burst: f64::from(config.relay_conn_pkts_burst),
                bytes_per_s: f64::from(config.relay_conn_bytes_per_s),
                bytes_burst: f64::from(config.relay_conn_bytes_burst),
                share_per_s: f64::from(config.relay_room_bytes_per_s) * share,
                share_burst: f64::from(config.relay_room_bucket_bytes) * share,
            },
            max_conns: max_rooms.saturating_mul(usize::from(players)),
            max_rooms,
            stats: Stats::default(),
            #[cfg(feature = "testing")]
            panic_next: false,
        }
    }

    /// Connections held.
    #[must_use]
    pub fn conn_count(&self) -> usize {
        self.conns.len()
    }

    /// Rooms held.
    #[must_use]
    pub fn room_count(&self) -> usize {
        self.rooms.len()
    }

    /// The counters.
    #[must_use]
    pub fn stats(&self) -> &Stats {
        &self.stats
    }

    /// The proven (connection, address) pairs, shared with the socket reader.
    #[must_use]
    pub fn known(&self) -> Known {
        self.known.clone()
    }

    /// Room budget reserve left (tests and metrics).
    #[must_use]
    pub fn reserve_left(&self, room: &RoomId) -> Option<u64> {
        self.rooms.get(room).map(RelayRoom::reserve_left)
    }

    /// The next [`Relay::handle`] panics (supervision tests).
    #[cfg(feature = "testing")]
    pub fn inject_panic(&mut self) {
        self.panic_next = true;
    }

    #[cfg(feature = "testing")]
    #[allow(clippy::panic)]
    fn maybe_panic(&self) {
        if self.panic_next {
            panic!("injected relay panic");
        }
    }

    fn known_set(&self, conn: ConnId, addr: SocketAddr, on: bool) {
        let mut g = self.known.write().unwrap_or_else(PoisonError::into_inner);
        if on {
            g.insert((conn, addr));
        } else {
            g.remove(&(conn, addr));
        }
    }

    /// Handle one datagram from `src` at `now_ms`; answers and forwards go to `out`.
    pub fn handle(&mut self, now_ms: u64, src: SocketAddr, datagram: &[u8], out: &mut Vec<Out>) {
        #[cfg(feature = "testing")]
        self.maybe_panic();
        let Ok(p) = wire::parse(datagram) else {
            self.stats.malformed += 1;
            return;
        };
        match p {
            Packet::Hello { .. } => self.hello(now_ms, src, datagram.len(), out),
            Packet::Join { cookie, ticket, key, eph, sig } => {
                self.join(now_ms, src, &cookie, &ticket, &key, &eph, &sig, out);
            }
            Packet::Member(m) => self.member(now_ms, src, datagram.len(), &m, out),
        }
    }

    /// Housekeeping, about once a second: cookie rotation, idle members, kicks and closed rooms.
    pub fn tick(&mut self, now_ms: u64, out: &mut Vec<Out>) {
        self.cookies.rotate(now_ms);
        let idle: Vec<ConnId> = self
            .conns
            .iter()
            .filter(|(_, c)| now_ms.saturating_sub(c.seen) >= self.idle_ms)
            .map(|(id, _)| *id)
            .collect();
        for id in idle {
            if let Some(c) = self.drop_member(&id, gone::IDLE, peer::IDLE, out) {
                self.stats.idle += 1;
                self.dir.leave(&c.room, c.slot, &c.kh);
                if c.slot == 0 {
                    self.close_room(&c.room, out);
                }
            }
        }
        let due: Vec<RoomId> = self
            .rooms
            .iter()
            .filter(|(_, r)| now_ms.saturating_sub(r.last_poll) >= POLL_EVERY_MS)
            .map(|(id, _)| *id)
            .collect();
        for rid in due {
            if let Some(r) = self.rooms.get_mut(&rid) {
                r.last_poll = now_ms;
            }
            match self.dir.take_kicks(&rid) {
                None => self.close_room(&rid, out),
                Some(kicks) => {
                    for (slot, kh) in kicks {
                        let target = self
                            .rooms
                            .get(&rid)
                            .and_then(|r| r.at(slot))
                            .filter(|c| self.conns.get(c).is_some_and(|x| x.kh == kh));
                        if let Some(t) = target
                            && self.drop_member(&t, gone::KICKED, peer::KICKED, out).is_some()
                        {
                            self.stats.kicked += 1;
                        }
                        self.dir.leave(&rid, slot, &kh);
                    }
                }
            }
        }
    }

    fn hello(&mut self, now: u64, src: SocketAddr, req_len: usize, out: &mut Vec<Out>) {
        // Per source first, so one source cannot drain the global budget.
        if !self.hello_src.allow(src.ip(), now) || !self.hello_global.take(now, 1.0) {
            self.stats.hello_limited += 1;
            return;
        }
        let c = self.cookies.issue(&src, now);
        let bytes = wire::cookie(&c);
        // No amplification: an unproven address never gets more bytes than it sent.
        if bytes.len() <= req_len {
            self.stats.hello += 1;
            out.push(Out { dst: src, bytes });
        }
    }

    /// The cookie and the JOIN limits; false: drop without an answer.
    fn admit(&mut self, now: u64, src: SocketAddr, cookie: &[u8; 16]) -> bool {
        if !self.cookies.valid(&src, cookie, now) {
            self.stats.bad_cookie += 1;
            return false;
        }
        if !self.join_src.allow(src.ip(), now) || !self.join_global.take(now, 1.0) {
            self.stats.join_limited += 1;
            return false;
        }
        true
    }

    fn refuse(&mut self, src: SocketAddr, out: &mut Vec<Out>) {
        self.stats.refused += 1;
        out.push(Out { dst: src, bytes: wire::refused() });
    }

    #[allow(clippy::too_many_arguments)]
    fn join(
        &mut self,
        now: u64,
        src: SocketAddr,
        cookie: &[u8; 16],
        ticket: &[u8; 16],
        key: &[u8; 32],
        eph: &[u8; 32],
        sig: &[u8; 64],
        out: &mut Vec<Out>,
    ) {
        if !self.admit(now, src, cookie) {
            return;
        }
        if self.conns.len() >= self.max_conns || !verify(key, &wire::join_signed_bytes(cookie, ticket, eph), sig) {
            return self.refuse(src, out);
        }
        let relay_secret = random32();
        let Some(shared) = x25519(&relay_secret, eph) else {
            return self.refuse(src, out);
        };
        let kh = key_hash(key);
        let Some(rs) = self.tickets.redeem(ticket, &kh, now) else {
            return self.refuse(src, out);
        };
        // A relay-side refusal leaves the finder as it is (the member lapses there by itself;
        // a host's refused attempt must not close its room).
        let toucher = self.dir.toucher(&rs.room, &kh);
        let fits = rs.slot < self.players;
        let room_ok = self.rooms.contains_key(&rs.room) || self.rooms.len() < self.max_rooms;
        let (Some(toucher), true, true) = (toucher, fits, room_ok) else {
            return self.refuse(src, out);
        };
        // Whoever held this slot, and this key's older connection, are replaced.
        let stale: Vec<ConnId> = self
            .rooms
            .get(&rs.room)
            .map(|r| {
                r.members()
                    .into_iter()
                    .filter(|(s, c)| *s == rs.slot || self.conns.get(c).is_some_and(|x| x.kh == kh))
                    .map(|(_, c)| c)
                    .collect()
            })
            .unwrap_or_default();
        // The replaced connection's GONE is not sent to the joining address itself (a rejoin
        // from the same address knows): the reply burst to `src` stays WELCOME + PEERs <= JOIN.
        let mut dropped = Vec::new();
        for s in stale {
            self.drop_member(&s, gone::REPLACED, peer::REPLACED, &mut dropped);
        }
        out.extend(dropped.into_iter().filter(|o| o.dst != src));
        let id = random16();
        let relay_eph = x25519_public(&relay_secret);
        let t = Transcript { cookie, ticket, client_eph: eph, relay_eph: &relay_eph, conn: &id, slot: rs.slot };
        let (key, down) = (mac_key(&shared, &t), down_key(&shared, &t));
        let (budget, players) = (self.budget, self.players);
        let room = self.rooms.entry(rs.room).or_insert_with(|| RelayRoom::new(players, budget, now));
        room.put(rs.slot, id);
        let existing: Vec<ConnId> = room.members().into_iter().map(|(_, c)| c).filter(|c| *c != id).collect();
        let l = self.conn_limits;
        self.conns.insert(
            id,
            Conn {
                room: rs.room,
                slot: rs.slot,
                kh,
                addr: src,
                key,
                down,
                rctr: 0,
                replay: ReplayWindow::new(self.replay_window),
                toucher,
                seen: now,
                touched: now,
                last_data: 0,
                pkts: TokenBucket::new(l.pkts_per_s, l.pkts_burst),
                bytes: TokenBucket::new(l.bytes_per_s, l.bytes_burst),
                share: TokenBucket::new(l.share_per_s, l.share_burst),
            },
        );
        self.known_set(id, src, true);
        self.stats.joined += 1;
        out.push(Out { dst: src, bytes: wire::welcome(&id, rs.slot, &relay_eph, &down) });
        for c in existing {
            let Some((slot, okh)) = self.conns.get_mut(&c).map(|oc| {
                out.push(oc.peer(rs.slot, peer::JOINED, &kh));
                (oc.slot, oc.kh)
            }) else {
                continue;
            };
            if let Some(me) = self.conns.get_mut(&id) {
                out.push(me.peer(slot, peer::JOINED, &okh));
            }
        }
    }

    /// Touch the finder at most once per [`TOUCH_EVERY_MS`]; false: the room is gone.
    fn touch(c: &mut Conn, now: u64) -> bool {
        if now.saturating_sub(c.touched) < TOUCH_EVERY_MS {
            return true;
        }
        c.touched = now;
        c.toucher.touch(now)
    }

    fn member(&mut self, now: u64, src: SocketAddr, len: usize, m: &Member<'_>, out: &mut Vec<Out>) {
        if let Op::Rebind { cookie } = m.op {
            return self.rebind(now, src, len, m, &cookie, out);
        }
        let Some(c) = self.conns.get_mut(&m.conn) else {
            self.stats.unknown_conn += 1;
            return;
        };
        if c.addr != src {
            self.stats.wrong_addr += 1;
            return;
        }
        // Authenticity before any state changes (buckets, window, idle, touch).
        if !mac_ok(&c.key, m.authed, &m.mac) {
            self.stats.bad_mac += 1;
            return;
        }
        if !c.pkts.take(now, 1.0) || !c.bytes.take(now, f(len)) {
            self.stats.conn_limited += 1;
            return;
        }
        let rid = c.room;
        if !c.toucher.live(now) {
            return self.close_room(&rid, out);
        }
        if !c.replay.accept(m.counter) {
            self.stats.replayed += 1;
            return;
        }
        c.seen = now;
        if !Self::touch(c, now) {
            return self.close_room(&rid, out);
        }
        let from = c.slot;
        match m.op {
            Op::Data { to, body } => self.forward(now, &m.conn, &rid, from, m.counter, to, body, out),
            Op::Keep => {
                if let Some(c) = self.conns.get_mut(&m.conn) {
                    let n = c.next();
                    out.push(Out { dst: src, bytes: wire::keep_ack(&c.down, n) });
                }
            }
            Op::Leave => self.leave(&m.conn, out),
            Op::Kick { slot } => self.kick(&rid, from, slot, out),
            Op::Transfer => self.transfer(now, &rid, from),
            Op::Rebind { .. } => {}
        }
    }

    fn rebind(&mut self, now: u64, src: SocketAddr, len: usize, m: &Member<'_>, cookie: &[u8; 16], out: &mut Vec<Out>) {
        if !self.admit(now, src, cookie) {
            return;
        }
        let Some(c) = self.conns.get_mut(&m.conn).filter(|c| mac_ok(&c.key, m.authed, &m.mac) && c.toucher.live(now))
        else {
            return self.refuse(src, out);
        };
        if !c.pkts.take(now, 1.0) || !c.bytes.take(now, f(len)) {
            self.stats.conn_limited += 1;
            return;
        }
        if !c.replay.accept(m.counter) {
            self.stats.replayed += 1;
            return;
        }
        let old = c.addr;
        c.addr = src;
        c.seen = now;
        let n = c.next();
        let bytes = wire::rebound(&c.down, n, &m.conn);
        self.known_set(m.conn, old, false);
        self.known_set(m.conn, src, true);
        self.stats.rebound += 1;
        out.push(Out { dst: src, bytes });
    }

    #[allow(clippy::too_many_arguments)]
    fn forward(&mut self, now: u64, conn: &ConnId, rid: &RoomId, from: u8, counter: u64, to: u8, body: &[u8], out: &mut Vec<Out>) {
        let Some(room) = self.rooms.get(rid) else {
            self.stats.no_route += 1;
            return;
        };
        let members = room.members();
        let targets: Vec<ConnId> = match (from, to) {
            (0, wire::TO_ALL) => members.iter().filter(|(s, _)| *s != 0).map(|(_, c)| *c).collect(),
            (0, 0) => Vec::new(),
            (0, t) => room.at(t).into_iter().collect(),
            (_, 0) => room.at(0).into_iter().collect(),
            _ => Vec::new(),
        };
        let addrs: Vec<SocketAddr> = targets.iter().filter_map(|t| self.conns.get(t).map(|x| x.addr)).collect();
        if addrs.is_empty() {
            self.stats.no_route += 1;
            return;
        }
        let len = wire::DELIVER_OVERHEAD + body.len();
        let cost: usize = addrs.iter().map(|a| len.saturating_add(overhead(a))).sum();
        // Global egress first; refunded if the room says no.
        if !self.egress.take(now, f(cost)) {
            self.stats.egress_limited += 1;
            return;
        }
        let others_idle = members
            .iter()
            .filter(|(_, c)| c != conn)
            .all(|(_, c)| self.conns.get(c).is_none_or(|x| now.saturating_sub(x.last_data) >= OTHERS_IDLE_MS));
        let took_share = self.conns.get_mut(conn).is_some_and(|c| c.share.take(now, f(cost)));
        let ok = self
            .rooms
            .get_mut(rid)
            .is_some_and(|r| r.charge(now, cost, took_share || others_idle, from == 0));
        if !ok {
            self.egress.refund(f(cost));
            if took_share && let Some(c) = self.conns.get_mut(conn) {
                c.share.refund(f(cost));
            }
            self.stats.over_budget += 1;
            return;
        }
        if let Some(c) = self.conns.get_mut(conn) {
            c.last_data = now;
        }
        self.stats.forwarded += 1;
        for t in targets {
            if let Some(c) = self.conns.get_mut(&t) {
                let n = c.next();
                out.push(Out { dst: c.addr, bytes: wire::deliver(&c.down, n, from, counter, body) });
            }
        }
    }

    fn transfer(&mut self, now: u64, rid: &RoomId, from: u8) {
        if from != 0 {
            self.stats.no_route += 1;
            return;
        }
        if self.rooms.get_mut(rid).is_some_and(|r| r.announce(now)) {
            self.stats.transfers += 1;
        } else {
            self.stats.transfer_limited += 1;
        }
    }

    fn leave(&mut self, conn: &ConnId, out: &mut Vec<Out>) {
        if let Some(c) = self.drop_member(conn, gone::LEFT, peer::LEFT, out) {
            self.dir.leave(&c.room, c.slot, &c.kh);
            if c.slot == 0 {
                self.close_room(&c.room, out);
            }
        }
    }

    fn kick(&mut self, rid: &RoomId, from: u8, slot: u8, out: &mut Vec<Out>) {
        if from != 0 || slot == 0 {
            return;
        }
        let Some(target) = self.rooms.get(rid).and_then(|r| r.at(slot)) else { return };
        if let Some(t) = self.drop_member(&target, gone::KICKED, peer::KICKED, out) {
            self.stats.kicked += 1;
            // Blocks the key from this room in the finder (no new ticket, no rejoin).
            if !self.dir.kick(rid, t.slot, &t.kh) {
                self.dir.leave(rid, t.slot, &t.kh);
            }
        }
    }

    /// Remove member `id`: GONE to it, PEER to the others. The room stays (its budget too)
    /// until the finder's room is gone.
    fn drop_member(&mut self, id: &ConnId, reason: u8, event: u8, out: &mut Vec<Out>) -> Option<Conn> {
        let mut c = self.conns.remove(id)?;
        self.known_set(*id, c.addr, false);
        out.push(c.gone(reason));
        if let Some(room) = self.rooms.get_mut(&c.room) {
            room.clear(c.slot, id);
            for (_, o) in room.members() {
                if let Some(oc) = self.conns.get_mut(&o) {
                    out.push(oc.peer(c.slot, event, &c.kh));
                }
            }
        }
        Some(c)
    }

    /// Drop every member of `rid` (GONE closed) and forget the room.
    fn close_room(&mut self, rid: &RoomId, out: &mut Vec<Out>) {
        let Some(room) = self.rooms.remove(rid) else { return };
        self.stats.closed_rooms += 1;
        for (_, id) in room.members() {
            if let Some(mut c) = self.conns.remove(&id) {
                self.known_set(id, c.addr, false);
                out.push(c.gone(gone::CLOSED));
            }
        }
    }
}
