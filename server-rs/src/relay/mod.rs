//! The UDP relay: a pure state machine ([`Relay::handle`], [`Relay::tick`]) and a thin socket
//! runner ([`serve::serve`]). The wire format is in [`wire`].
//!
//! # Flow
//!
//! 1. **HELLO** (64 bytes, zero padded) gets a **COOKIE** (18 bytes): an HMAC of the source address
//!    and the time window ([`session`]). Nothing is stored; a global bucket (`relay_hello_*`)
//!    caps the HMACs per second. A forged-address flood costs one HMAC per packet and never
//!    gets an answer larger than its request.
//! 2. **JOIN** carries the cookie, a finder ticket, the joiner's Ed25519 key and its signature over
//!    (cookie || ticket). A JOIN without a valid cookie for its source address is dropped without
//!    an answer. Then the per-address (IPv6 /64) and global JOIN buckets, then the signature, then
//!    [`Tickets::redeem`] with the key's hash. Every refusal after the cookie (bad signature,
//!    unknown or used ticket, ticket of another key, blocked key, full relay) is the same 2-byte
//!    **REFUSED**. Success: **WELCOME** (connection id, slot) and **PEER** notices both ways.
//! 3. Members send **DATA** (connection id, counter, destination slot, ciphertext). It is accepted
//!    only from the (connection id, source address) pair that joined; the counter passes a
//!    1024-packet replay window; the room budget (32 KiB/s plus a one-time 512 KiB reserve, fan-out
//!    counted, [`room`]) and a global egress bucket apply. Star topology: a guest sends to the host
//!    (slot 0); the host sends to one guest or to all ([`wire::TO_ALL`]). The relay forwards
//!    **DELIVER** (sender slot, counter, ciphertext) and never reads the ciphertext.
//! 4. A new source address needs a fresh cookie and a **REBIND** signed by the member's key.
//!
//! The relay touches the finder's room through a [`Toucher`] at most once a second per member,
//! checks [`Toucher::live`] on every packet (a closed room stops at once), polls
//! [`Rooms::take_kicks`] once a second per room, drops members idle for `relay_idle_s` and calls
//! [`Rooms::leave`] for every member it drops. Control messages carry slots and key hashes, never
//! addresses; the relay logs nothing but counters ([`Stats`]).
//!
//! # Bounds
//!
//! Connections at most `rooms_max * relay_players_per_room`, rooms at most `rooms_max` (swept
//! when the finder's room is gone), JOIN buckets at most `relay_join_addrs_tracked` addresses.
//! Before a valid cookie nothing is stored at all.
pub mod replay;
pub mod room;
pub mod serve;
pub mod session;
pub mod wire;

use std::collections::HashMap;
use std::net::{IpAddr, SocketAddr};

use ed25519_dalek::{Signature, VerifyingKey};
use rand::Rng;

use crate::auth::bucket_ip;
use crate::config::Config;
use crate::finder::{Finder, RoomId, Rooms, Tickets, Toucher, key_hash};
use crate::limits::{KeyedLimiter, TokenBucket};

use self::replay::ReplayWindow;
use self::room::{RelayRoom, UDP_OVERHEAD};
use self::session::CookieKeys;
use self::wire::{ConnId, Packet, gone, peer, ty};

/// A member's touch reaches the finder at most this often, milliseconds.
pub const TOUCH_EVERY_MS: u64 = 1000;
/// A room's kicks are polled this often, milliseconds.
pub const POLL_EVERY_MS: u64 = 1000;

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
    /// HELLOs over the global bucket.
    pub hello_limited: u64,
    /// Datagrams the parser refused.
    pub malformed: u64,
    /// JOIN/REBIND with a cookie that is not valid for the source address.
    pub bad_cookie: u64,
    /// JOIN/REBIND over the buckets.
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
    /// DATA with a repeated or too old counter.
    pub replayed: u64,
    /// DATA with no recipient.
    pub no_route: u64,
    /// DATA over the room budget.
    pub over_budget: u64,
    /// DATA over the global egress bucket.
    pub egress_limited: u64,
    /// DATA forwarded.
    pub forwarded: u64,
    /// Members kicked (host, block, ban).
    pub kicked: u64,
    /// Members dropped as idle.
    pub idle: u64,
    /// Rooms closed.
    pub closed_rooms: u64,
}

impl std::fmt::Display for Stats {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(
            f,
            "relay: hello={} hello_limited={} malformed={} bad_cookie={} join_limited={} refused={} joined={} \
             rebound={} unknown_conn={} wrong_addr={} replayed={} no_route={} over_budget={} egress_limited={} \
             forwarded={} kicked={} idle={} closed_rooms={}",
            self.hello,
            self.hello_limited,
            self.malformed,
            self.bad_cookie,
            self.join_limited,
            self.refused,
            self.joined,
            self.rebound,
            self.unknown_conn,
            self.wrong_addr,
            self.replayed,
            self.no_route,
            self.over_budget,
            self.egress_limited,
            self.forwarded,
            self.kicked,
            self.idle,
            self.closed_rooms
        )
    }
}

struct Conn {
    room: RoomId,
    slot: u8,
    kh: [u8; 32],
    addr: SocketAddr,
    replay: ReplayWindow,
    toucher: Toucher,
    seen: u64,
    touched: u64,
}

/// The relay's state. Single-threaded: the runner owns it.
pub struct Relay {
    tickets: Tickets,
    dir: Rooms,
    cookies: CookieKeys,
    conns: HashMap<ConnId, Conn>,
    rooms: HashMap<RoomId, RelayRoom>,
    join_addr: KeyedLimiter<IpAddr>,
    join_global: TokenBucket,
    hello_global: TokenBucket,
    egress: TokenBucket,
    players: u8,
    idle_ms: u64,
    replay_window: u32,
    room_rate: u32,
    room_reserve: u32,
    max_conns: usize,
    max_rooms: usize,
    stats: Stats,
}

fn random16() -> [u8; 16] {
    let mut b = [0u8; 16];
    rand::rng().fill_bytes(&mut b);
    b
}

fn verify(key: &[u8; 32], msg: &[u8], sig: &[u8; 64]) -> bool {
    VerifyingKey::from_bytes(key).is_ok_and(|vk| vk.verify_strict(msg, &Signature::from_bytes(sig)).is_ok())
}

impl Relay {
    /// A relay over `finder`'s tickets and rooms with the limits of `config`; cookie secrets are
    /// random and made now (a new process invalidates every cookie).
    #[must_use]
    pub fn new(config: &Config, finder: &Finder, now_ms: u64) -> Self {
        let players = u8::try_from(config.relay_players_per_room).unwrap_or(u8::MAX).max(2);
        let max_rooms = config.rooms_max.max(1);
        Self {
            tickets: finder.tickets(),
            dir: finder.rooms(),
            cookies: CookieKeys::new(now_ms),
            conns: HashMap::new(),
            rooms: HashMap::new(),
            join_addr: KeyedLimiter::new(
                f64::from(config.relay_join_addr_per_s),
                f64::from(config.relay_join_addr_burst),
                config.relay_join_addrs_tracked,
            ),
            join_global: TokenBucket::new(
                f64::from(config.relay_join_global_per_s),
                f64::from(config.relay_join_global_burst),
            ),
            hello_global: TokenBucket::new(f64::from(config.relay_hello_per_s), f64::from(config.relay_hello_burst)),
            egress: TokenBucket::new(
                f64::from(config.relay_egress_bytes_per_s),
                f64::from(config.relay_egress_bytes_per_s),
            ),
            players,
            idle_ms: config.relay_idle_s.saturating_mul(1000),
            replay_window: config.relay_replay_window,
            room_rate: config.relay_room_bytes_per_s,
            room_reserve: config.relay_room_burst_bytes,
            max_conns: max_rooms.saturating_mul(usize::from(players)),
            max_rooms,
            stats: Stats::default(),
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

    /// Addresses the JOIN bucket tracks.
    #[must_use]
    pub fn join_tracked(&self) -> usize {
        self.join_addr.len()
    }

    /// The counters.
    #[must_use]
    pub fn stats(&self) -> &Stats {
        &self.stats
    }

    /// Handle one datagram from `src` at `now_ms`; answers and forwards go to `out`.
    pub fn handle(&mut self, now_ms: u64, src: SocketAddr, datagram: &[u8], out: &mut Vec<Out>) {
        let Ok(p) = wire::parse(datagram) else {
            self.stats.malformed += 1;
            return;
        };
        match p {
            Packet::Hello { .. } => self.hello(now_ms, src, datagram.len(), out),
            Packet::Join { cookie, ticket, key, sig } => self.join(now_ms, src, &cookie, &ticket, &key, &sig, out),
            Packet::Rebind { cookie, conn, key, sig } => self.rebind(now_ms, src, &cookie, &conn, &key, &sig, out),
            Packet::Data { conn, counter, to, body } => self.data(now_ms, src, &conn, counter, to, body, out),
            Packet::Keep { conn } => self.keep(now_ms, src, &conn, out),
            Packet::Leave { conn } => self.leave(src, &conn, out),
            Packet::Kick { conn, slot } => self.kick(now_ms, src, &conn, slot, out),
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
        if !self.hello_global.take(now, 1.0) {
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

    /// The cookie and the JOIN buckets; false: drop without an answer.
    fn admit(&mut self, now: u64, src: SocketAddr, cookie: &[u8; 16]) -> bool {
        if !self.cookies.valid(&src, cookie, now) {
            self.stats.bad_cookie += 1;
            return false;
        }
        if !self.join_addr.allow(&bucket_ip(src.ip()), now, 1.0) || !self.join_global.take(now, 1.0) {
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
        sig: &[u8; 64],
        out: &mut Vec<Out>,
    ) {
        if !self.admit(now, src, cookie) {
            return;
        }
        if self.conns.len() >= self.max_conns || !verify(key, &wire::signed_bytes(ty::JOIN, cookie, ticket), sig) {
            return self.refuse(src, out);
        }
        let kh = key_hash(key);
        let Some(rs) = self.tickets.redeem(ticket, &kh, now) else {
            return self.refuse(src, out);
        };
        // The finder holds the member now: every refusal from here on releases it.
        let toucher = self.dir.toucher(&rs.room, &kh);
        let fits = rs.slot < self.players;
        let room_ok = self.rooms.contains_key(&rs.room) || self.rooms.len() < self.max_rooms;
        let (Some(toucher), true, true) = (toucher, fits, room_ok) else {
            self.dir.leave(&rs.room, rs.slot, &kh);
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
        for s in stale {
            self.drop_member(&s, gone::REPLACED, peer::REPLACED, out);
        }
        let id = random16();
        let (rate, reserve, players) = (self.room_rate, self.room_reserve, self.players);
        let room = self.rooms.entry(rs.room).or_insert_with(|| RelayRoom::new(players, rate, reserve, now));
        room.put(rs.slot, id);
        let existing: Vec<ConnId> = room.members().into_iter().map(|(_, c)| c).filter(|c| *c != id).collect();
        self.conns.insert(
            id,
            Conn {
                room: rs.room,
                slot: rs.slot,
                kh,
                addr: src,
                replay: ReplayWindow::new(self.replay_window),
                toucher,
                seen: now,
                touched: now,
            },
        );
        self.stats.joined += 1;
        out.push(Out { dst: src, bytes: wire::welcome(&id, rs.slot) });
        for c in existing {
            if let Some(oc) = self.conns.get(&c) {
                out.push(Out { dst: oc.addr, bytes: wire::peer(rs.slot, peer::JOINED, &kh) });
                out.push(Out { dst: src, bytes: wire::peer(oc.slot, peer::JOINED, &oc.kh) });
            }
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn rebind(
        &mut self,
        now: u64,
        src: SocketAddr,
        cookie: &[u8; 16],
        conn: &ConnId,
        key: &[u8; 32],
        sig: &[u8; 64],
        out: &mut Vec<Out>,
    ) {
        if !self.admit(now, src, cookie) {
            return;
        }
        let sig_ok = verify(key, &wire::signed_bytes(ty::REBIND, cookie, conn), sig);
        let kh = key_hash(key);
        let Some(c) = self.conns.get_mut(conn).filter(|c| sig_ok && c.kh == kh && c.toucher.live(now)) else {
            return self.refuse(src, out);
        };
        c.addr = src;
        c.seen = now;
        let slot = c.slot;
        self.stats.rebound += 1;
        out.push(Out { dst: src, bytes: wire::welcome(conn, slot) });
    }

    /// The member `conn` if `src` is its proven address.
    fn member(&mut self, conn: &ConnId, src: SocketAddr) -> Option<&mut Conn> {
        let Some(c) = self.conns.get_mut(conn) else {
            self.stats.unknown_conn += 1;
            return None;
        };
        if c.addr != src {
            self.stats.wrong_addr += 1;
            return None;
        }
        Some(c)
    }

    /// Touch the finder at most once per [`TOUCH_EVERY_MS`]; false: the room is gone.
    fn touch(c: &mut Conn, now: u64) -> bool {
        if now.saturating_sub(c.touched) < TOUCH_EVERY_MS {
            return true;
        }
        c.touched = now;
        c.toucher.touch(now)
    }

    #[allow(clippy::too_many_arguments)]
    fn data(&mut self, now: u64, src: SocketAddr, conn: &ConnId, counter: u64, to: u8, body: &[u8], out: &mut Vec<Out>) {
        let Some(c) = self.member(conn, src) else { return };
        let rid = c.room;
        if !c.toucher.live(now) {
            return self.close_room(&rid, out);
        }
        if !c.replay.accept(counter) {
            self.stats.replayed += 1;
            return;
        }
        c.seen = now;
        let from = c.slot;
        if !Self::touch(c, now) {
            return self.close_room(&rid, out);
        }
        let Some(room) = self.rooms.get_mut(&rid) else {
            self.stats.no_route += 1;
            return;
        };
        let targets: Vec<ConnId> = match (from, to) {
            (0, wire::TO_ALL) => room.members().into_iter().filter(|(s, _)| *s != 0).map(|(_, c)| c).collect(),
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
        let pkt = wire::deliver(from, counter, body);
        let cost = pkt.len().saturating_add(UDP_OVERHEAD).saturating_mul(addrs.len());
        if !room.charge(now, cost) {
            self.stats.over_budget += 1;
            return;
        }
        #[allow(clippy::cast_precision_loss)]
        if !self.egress.take(now, cost as f64) {
            self.stats.egress_limited += 1;
            return;
        }
        self.stats.forwarded += 1;
        for a in addrs {
            out.push(Out { dst: a, bytes: pkt.clone() });
        }
    }

    fn keep(&mut self, now: u64, src: SocketAddr, conn: &ConnId, out: &mut Vec<Out>) {
        let Some(c) = self.member(conn, src) else { return };
        let rid = c.room;
        if !c.toucher.live(now) {
            return self.close_room(&rid, out);
        }
        c.seen = now;
        if !Self::touch(c, now) {
            return self.close_room(&rid, out);
        }
        out.push(Out { dst: src, bytes: wire::keep_ack() });
    }

    fn leave(&mut self, src: SocketAddr, conn: &ConnId, out: &mut Vec<Out>) {
        if self.member(conn, src).is_none() {
            return;
        }
        if let Some(c) = self.drop_member(conn, gone::LEFT, peer::LEFT, out) {
            self.dir.leave(&c.room, c.slot, &c.kh);
            if c.slot == 0 {
                self.close_room(&c.room, out);
            }
        }
    }

    fn kick(&mut self, now: u64, src: SocketAddr, conn: &ConnId, slot: u8, out: &mut Vec<Out>) {
        let Some(c) = self.member(conn, src) else { return };
        let rid = c.room;
        if !c.toucher.live(now) {
            return self.close_room(&rid, out);
        }
        if c.slot != 0 || slot == 0 {
            return;
        }
        let Some(target) = self.rooms.get(&rid).and_then(|r| r.at(slot)) else { return };
        if let Some(t) = self.drop_member(&target, gone::KICKED, peer::KICKED, out) {
            self.stats.kicked += 1;
            // Blocks the key from this room in the finder (no new ticket, no rejoin).
            if !self.dir.kick(&rid, t.slot, &t.kh) {
                self.dir.leave(&rid, t.slot, &t.kh);
            }
        }
    }

    /// Remove member `id`: GONE to it, PEER to the others. The room stays (its budget too)
    /// until the finder's room is gone.
    fn drop_member(&mut self, id: &ConnId, reason: u8, event: u8, out: &mut Vec<Out>) -> Option<Conn> {
        let c = self.conns.remove(id)?;
        out.push(Out { dst: c.addr, bytes: wire::gone(reason) });
        if let Some(room) = self.rooms.get_mut(&c.room) {
            room.clear(c.slot, id);
            for (_, o) in room.members() {
                if let Some(oc) = self.conns.get(&o) {
                    out.push(Out { dst: oc.addr, bytes: wire::peer(c.slot, event, &c.kh) });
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
            if let Some(c) = self.conns.remove(&id) {
                out.push(Out { dst: c.addr, bytes: wire::gone(gone::CLOSED) });
            }
        }
    }
}
