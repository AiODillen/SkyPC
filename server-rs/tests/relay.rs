//! The UDP relay as a state machine (TestClock time, no sockets), plus loopback tests with real
//! UDP sockets.
// Test helpers outside #[test] fns are not covered by clippy.toml's allow-*-in-tests.
#![allow(clippy::unwrap_used, clippy::indexing_slicing, clippy::expect_used, clippy::panic)]

use std::collections::{HashSet, VecDeque};
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr};
use std::sync::Arc;
use std::time::{Duration, Instant};

use ed25519_dalek::{Signer, SigningKey};
use skypc_server::auth::{MemoryKeys, NoBans};
use skypc_server::events::Hub;
use skypc_server::finder::{Finder, FinderError, RoomId, Ticket, key_hash};
use skypc_server::relay::replay::MAX_JUMP;
use skypc_server::relay::room::UDP_OVERHEAD_V4;
use skypc_server::relay::serve::{Classifier, Lane, Schedule};
use skypc_server::relay::session::{Transcript, down_key, x25519, x25519_public};
use skypc_server::relay::wire::client::{Inbound, Relayed};
use skypc_server::relay::wire::{self, ConnId, client, gone, peer, ty};
use skypc_server::relay::{Out, Relay};
use skypc_server::{Clock, Config, TestClock};

const T0: u64 = 1_800_000_000_000;

/// Loose limits everywhere except where a test sets its own.
fn cfg() -> Config {
    Config {
        relay_join_per_src_per_s: 60_000,
        relay_join_per_48_per_s: 60_000,
        relay_join_global_per_s: 100_000,
        relay_join_global_burst: 100_000,
        relay_hello_per_src_per_s: 60_000,
        relay_hello_per_48_per_s: 60_000,
        relay_hello_per_32_per_s: 60_000,
        relay_join_per_32_per_s: 60_000,
        relay_hello_per_s: 1_000_000,
        relay_hello_burst: 1_000_000,
        relay_egress_bytes_per_s: 1 << 30,
        relay_conn_pkts_per_s: 1_000_000,
        relay_conn_pkts_burst: 1_000_000,
        relay_conn_bytes_per_s: 1 << 30,
        relay_conn_bytes_burst: 1 << 30,
        ..Config::default()
    }
}

fn sk(seed: u16) -> SigningKey {
    let mut s = [0u8; 32];
    s[..2].copy_from_slice(&seed.to_be_bytes());
    s[31] = 0x77;
    SigningKey::from_bytes(&s)
}

fn pk(k: &SigningKey) -> [u8; 32] {
    k.verifying_key().to_bytes()
}

fn eph_of(k: &SigningKey) -> [u8; 32] {
    let mut s = k.to_bytes();
    s[0] ^= 0xA5;
    s
}

fn v4(a: u8, b: u8, port: u16) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(203, 0, a, b)), port)
}

struct Member {
    key: SigningKey,
    addr: SocketAddr,
    conn: ConnId,
    slot: u8,
    mac: [u8; 32],
    ctr: u64,
    rx: Inbound,
}

/// The sealed messages in `out` for `m` that its client accepts (MAC and counter checked).
fn opened(out: &[Out], m: &mut Member) -> Vec<Relayed> {
    out.iter().filter(|o| o.dst == m.addr).filter_map(|o| m.rx.open(&o.bytes)).collect()
}

struct Env {
    relay: Relay,
    finder: Finder,
    config: Config,
    now: u64,
}

fn finder_for(config: &Config) -> Finder {
    let clock = Arc::new(TestClock::new(T0));
    let hub = Arc::new(Hub::new(config, clock as Arc<dyn Clock>, Arc::new(MemoryKeys::default()), Arc::new(NoBans)));
    Finder::new(config, hub, Arc::new(NoBans))
}

fn env_with(config: Config) -> Env {
    let finder = finder_for(&config);
    let relay = Relay::new(&config, &finder, T0);
    Env { relay, finder, config, now: T0 }
}

fn env() -> Env {
    env_with(cfg())
}

fn cookie_of(out: &[Out]) -> [u8; 16] {
    assert_eq!(out.len(), 1, "{out:?}");
    assert_eq!(out[0].bytes.len(), wire::COOKIE_LEN);
    assert_eq!(&out[0].bytes[..2], &[wire::VERSION, ty::COOKIE]);
    out[0].bytes[2..18].try_into().unwrap()
}

fn sign_join(key: &SigningKey, cookie: &[u8; 16], ticket: &[u8; 16], eph: &[u8; 32]) -> [u8; 64] {
    key.sign(&wire::join_signed_bytes(cookie, ticket, eph)).to_bytes()
}

fn kinds(out: &[Out]) -> Vec<(SocketAddr, u8)> {
    out.iter().map(|o| (o.dst, o.bytes[1])).collect()
}

fn lo_room(e: &Env, host: &SigningKey, guests: &[&SigningKey]) -> (RoomId, Ticket, Vec<(Ticket, u8)>) {
    let g: Vec<[u8; 32]> = guests.iter().map(|k| pk(k)).collect();
    e.finder.room_with_tickets(&pk(host), &g, IpAddr::V4(Ipv4Addr::LOCALHOST), e.now).unwrap()
}

impl Env {
    fn send(&mut self, from: SocketAddr, d: &[u8]) -> Vec<Out> {
        let mut out = Vec::new();
        self.relay.handle(self.now, from, d, &mut out);
        out
    }

    fn cookie(&mut self, addr: SocketAddr) -> [u8; 16] {
        let o = self.send(addr, &client::hello());
        cookie_of(&o)
    }

    /// HELLO and JOIN `ticket` as `key` from `addr`: the relay's answer.
    fn join_raw(&mut self, key: &SigningKey, addr: SocketAddr, ticket: &Ticket) -> Vec<Out> {
        let c = self.cookie(addr);
        let ep = x25519_public(&eph_of(key));
        self.send(addr, &client::join(&c, ticket, &pk(key), &ep, &sign_join(key, &c, ticket, &ep)))
    }

    fn join(&mut self, key: SigningKey, addr: SocketAddr, ticket: &Ticket) -> Member {
        let c = self.cookie(addr);
        let es = eph_of(&key);
        let ep = x25519_public(&es);
        let out = self.send(addr, &client::join(&c, ticket, &pk(&key), &ep, &sign_join(&key, &c, ticket, &ep)));
        let w = out.iter().find(|o| o.dst == addr && o.bytes[1] == ty::WELCOME).unwrap_or_else(|| panic!("{out:?}"));
        assert_eq!(w.bytes.len(), wire::WELCOME_LEN);
        let s = client::accept_welcome(&w.bytes, &c, ticket, &es, &ep).expect("WELCOME confirms the keys");
        Member { key, addr, conn: s.conn, slot: s.slot, mac: s.up, ctr: 0, rx: s.inbound }
    }

    /// A room (host seed `seed`, `guests` guests, addresses 203.0.`net`.x), everyone joined.
    fn room(&mut self, seed: u16, guests: usize, net: u8) -> (RoomId, Member, Vec<Member>) {
        let host = sk(seed);
        let gks: Vec<SigningKey> = (1..=guests).map(|i| sk(seed + u16::try_from(i).unwrap())).collect();
        let gpk: Vec<[u8; 32]> = gks.iter().map(pk).collect();
        let host_ip = IpAddr::V4(Ipv4Addr::new(203, 0, net, 1));
        let (rid, ht, gts) = self.finder.room_with_tickets(&pk(&host), &gpk, host_ip, self.now).unwrap();
        let h = self.join(host, v4(net, 1, 40_000), &ht);
        assert_eq!(h.slot, 0);
        let mut gs = Vec::new();
        for (i, (k, (t, slot))) in gks.into_iter().zip(gts).enumerate() {
            let m = self.join(k, v4(net, 10 + u8::try_from(i).unwrap(), 41_000), &t);
            assert_eq!(m.slot, slot);
            gs.push(m);
        }
        (rid, h, gs)
    }

    fn msg(&mut self, m: &mut Member, t: u8, fields: &[u8], body: &[u8]) -> Vec<Out> {
        m.ctr += 1;
        let d = client::member(&m.mac, t, &m.conn, m.ctr, fields, body);
        self.send(m.addr, &d)
    }

    fn data(&mut self, m: &mut Member, to: u8, body: &[u8]) -> Vec<Out> {
        self.msg(m, ty::DATA, &[to], body)
    }

    fn keep(&mut self, m: &mut Member) -> Vec<Out> {
        self.msg(m, ty::KEEP, &[], &[])
    }

    fn leave(&mut self, m: &mut Member) -> Vec<Out> {
        self.msg(m, ty::LEAVE, &[], &[])
    }

    fn kick(&mut self, m: &mut Member, slot: u8) -> Vec<Out> {
        self.msg(m, ty::KICK, &[slot], &[])
    }

    fn transfer(&mut self, m: &mut Member) -> Vec<Out> {
        self.msg(m, ty::TRANSFER, &[], &[])
    }

    /// Advance the clock in whole seconds, ticking each second.
    fn advance(&mut self, ms: u64) -> Vec<Out> {
        let mut out = Vec::new();
        let end = self.now + ms;
        while self.now < end {
            self.now = (self.now + 1000).min(end);
            self.relay.tick(self.now, &mut out);
        }
        out
    }
}

fn delivered_to(out: &[Out], addr: SocketAddr) -> usize {
    out.iter().filter(|o| o.dst == addr && o.bytes[1] == ty::DELIVER).count()
}

// ---------------------------------------------------------------------------------------------
// Handshake and amplification.

#[test]
fn hello_reply_never_larger_than_hello() {
    let mut e = env();
    let h = client::hello();
    let out = e.send(v4(1, 1, 1), &h);
    assert_eq!(out.len(), 1);
    assert!(out[0].bytes.len() <= h.len());
    assert_eq!((h.len(), out[0].bytes.len()), (wire::HELLO_LEN, wire::COOKIE_LEN));
}

#[test]
fn hello_reply_never_larger_than_request() {
    let mut e = env();
    for len in 0..=1300usize {
        let mut d = vec![0u8; len];
        if len > 0 {
            d[0] = wire::VERSION;
        }
        if len > 1 {
            d[1] = ty::HELLO;
        }
        let out = e.send(v4(1, 2, 2), &d);
        let total: usize = out.iter().map(|o| o.bytes.len()).sum();
        assert!(total <= len, "len {len}: answered {total} bytes");
        assert_eq!(out.len(), usize::from(len == wire::HELLO_LEN), "len {len}");
    }
    let mut dirty = client::hello();
    dirty[63] = 1;
    assert!(e.send(v4(1, 2, 2), &dirty).is_empty());
}

#[test]
fn forged_source_cannot_get_cookie_reply_amplification() {
    let mut e = env();
    let (_rid, h, gs) = e.room(10, 3, 5);
    let k = sk(500);
    let rnd = [0x5Au8; 16];
    let ep = x25519_public(&eph_of(&k));
    let all_types = |conn: &ConnId, cookie: &[u8; 16]| -> Vec<Vec<u8>> {
        let wrong = [0x11u8; 32];
        vec![
            client::hello(),
            client::join(cookie, &rnd, &pk(&k), &ep, &sign_join(&k, cookie, &rnd, &ep)),
            client::rebind(&wrong, conn, 9, cookie),
            client::data(&wrong, conn, 77, 0xFF, &[0xAB; 100]),
            client::keep(&wrong, conn, 78),
            client::leave(&wrong, conn, 79),
            client::kick(&wrong, conn, 80, 1),
            client::transfer(&wrong, conn, 81),
            vec![wire::VERSION, ty::COOKIE],
            vec![wire::VERSION, ty::WELCOME, 0, 0],
        ]
    };
    // A victim that never joined, without and with a cookie (an on-path attacker saw one), and
    // the members' own addresses spoofed with their sniffed connection ids.
    let victim = v4(99, 99, 9999);
    let vc = e.cookie(victim);
    let mut cases: Vec<(SocketAddr, Vec<u8>)> = Vec::new();
    for m in all_types(&h.conn, &rnd).into_iter().chain(all_types(&h.conn, &vc)) {
        cases.push((victim, m));
    }
    for mem in std::iter::once(&h).chain(gs.iter()) {
        let c = e.cookie(mem.addr);
        for m in all_types(&mem.conn, &c) {
            cases.push((mem.addr, m));
        }
    }
    for (i, (src, m)) in cases.iter().enumerate() {
        let out = e.send(*src, m);
        let back: usize = out.iter().filter(|o| o.dst == *src).map(|o| o.bytes.len()).sum();
        assert!(back <= m.len(), "case {i} (type {}): {back} > {}", m[1], m.len());
        assert!(out.iter().all(|o| o.dst == *src), "case {i}: nothing goes to anyone else: {out:?}");
        assert!(out.iter().all(|o| matches!(o.bytes[1], ty::COOKIE | ty::REFUSED)), "case {i}: {out:?}");
    }
    assert_eq!(e.relay.conn_count(), 4, "nobody was moved, kicked or removed");
}

#[test]
fn forged_address_flood_creates_no_state() {
    let mut e = env();
    let hello = client::hello();
    for i in 0..100_000u32 {
        let [a, b, c, d] = i.to_be_bytes();
        // Spread over many /16s (each tier of the per-source sketch sees a fair spread).
        let src = SocketAddr::new(IpAddr::V4(Ipv4Addr::new(1 + d % 200, c, b, d)), 1024 + u16::from(a));
        assert_eq!(e.send(src, &hello).len(), 1);
    }
    for i in 0..10_000u32 {
        let [_, b, c, d] = i.to_be_bytes();
        let ip = Ipv6Addr::new(0x2001, 0xdb8, u16::from(b), u16::from(c), 0, 0, 0, u16::from(d));
        let k = [d; 16];
        assert!(e.send(SocketAddr::new(IpAddr::V6(ip), 5), &client::join(&k, &k, &[d; 32], &[d; 32], &[d; 64])).is_empty());
    }
    assert_eq!((e.relay.conn_count(), e.relay.room_count()), (0, 0));
    assert_eq!((e.relay.stats().hello, e.relay.stats().bad_cookie), (100_000, 10_000));
}

#[test]
fn hello_spam_from_one_address_cannot_starve_another() {
    let config = Config { relay_hello_per_s: 1000, relay_hello_burst: 1000, ..Config::default() };
    let mut e = env_with(config);
    let attacker = v4(66, 6, 6);
    // 20k HELLOs within one second from one address: its share only.
    let answered: usize = (0..20_000).map(|_| e.send(attacker, &client::hello()).len()).sum();
    assert_eq!(answered, 20, "relay_hello_per_src_per_s");
    assert_eq!(cookie_of(&e.send(v4(77, 7, 7), &client::hello())).len(), 16, "another address still gets a cookie");
    e.now += 1000;
    assert_eq!(e.send(attacker, &client::hello()).len(), 1, "a new second");
}

#[test]
fn hello_spread_over_one_48_is_bounded() {
    let mut e = env_with(Config::default());
    let mut answered = 0;
    for i in 0..10_000u16 {
        // A different /64 each time, all in 2001:db8:1::/48.
        let ip = Ipv6Addr::new(0x2001, 0xdb8, 1, i, 0, 0, 0, 1);
        answered += e.send(SocketAddr::new(IpAddr::V6(ip), 4000), &client::hello()).len();
    }
    assert!(answered <= 400, "relay_hello_per_48_per_s: {answered}");
    assert!(answered >= 390, "{answered}");
    let other = SocketAddr::new(IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb8, 2, 0, 0, 0, 0, 1)), 4000);
    assert_eq!(e.send(other, &client::hello()).len(), 1, "another /48 is not affected");
}

#[test]
fn join_spam_from_one_source_is_bounded() {
    let config = Config { relay_join_global_per_s: 1000, relay_join_global_burst: 1000, ..cfg() };
    let config = Config { relay_join_per_src_per_s: 5, relay_join_per_48_per_s: 50, ..config };
    let mut e = env_with(config);
    let k = sk(1);
    let a = v4(3, 3, 3);
    let c = e.cookie(a);
    let mut refused = 0;
    for i in 0..1000u32 {
        let t = [u8::try_from(i % 251).unwrap(); 16];
        refused += e.send(a, &client::join(&c, &t, &pk(&k), &[9; 32], &[7; 64])).len();
    }
    assert_eq!(refused, 5, "five checks per second for this source");
    let host = sk(2);
    let (_, ht, _) = lo_room(&e, &host, &[&sk(3)]);
    assert_eq!(e.join(host, v4(4, 4, 4), &ht).slot, 0, "another source joins");
}

#[test]
fn unknown_cookie_is_dropped_silently() {
    let mut e = env();
    let host = sk(1);
    let (_, ht, _) = lo_room(&e, &host, &[&sk(2)]);
    let a = v4(2, 1, 1000);
    let bogus = [0x11u8; 16];
    let ep = x25519_public(&eph_of(&host));
    let out = e.send(a, &client::join(&bogus, &ht, &pk(&host), &ep, &sign_join(&host, &bogus, &ht, &ep)));
    assert!(out.is_empty(), "no answer at all");
    assert_eq!(e.relay.stats().bad_cookie, 1);
    assert_eq!(e.relay.conn_count(), 0);
    assert_eq!(e.join(host, a, &ht).slot, 0, "the ticket was not spent");
}

#[test]
fn cookie_bound_to_source_address_and_time() {
    let mut e = env();
    let host = sk(1);
    let (_, ht, _) = lo_room(&e, &host, &[&sk(2)]);
    let a = v4(2, 1, 1000);
    let c = e.cookie(a);
    let ep = x25519_public(&eph_of(&host));
    let join = client::join(&c, &ht, &pk(&host), &ep, &sign_join(&host, &c, &ht, &ep));
    assert!(e.send(v4(2, 1, 1001), &join).is_empty(), "another port");
    assert!(e.send(v4(2, 2, 1000), &join).is_empty(), "another host");
    e.now += 120_000;
    assert!(e.send(a, &join).is_empty(), "expired");
    let c = e.cookie(a);
    e.now += 61_000;
    let host = sk(3);
    let (_, ht, _) = lo_room(&e, &host, &[&sk(4)]);
    let ep = x25519_public(&eph_of(&host));
    let out = e.send(a, &client::join(&c, &ht, &pk(&host), &ep, &sign_join(&host, &c, &ht, &ep)));
    assert_eq!(kinds(&out), vec![(a, ty::WELCOME)], "a cookie lives into the next window");
}

#[test]
fn restart_invalidates_cookies_and_clients_rehandshake() {
    let mut e = env();
    let host = sk(1);
    let (_, ht, _) = lo_room(&e, &host, &[&sk(2)]);
    let a = v4(2, 1, 1000);
    let c = e.cookie(a);
    e.relay = Relay::new(&e.config, &e.finder, e.now);
    let ep = x25519_public(&eph_of(&host));
    assert!(e.send(a, &client::join(&c, &ht, &pk(&host), &ep, &sign_join(&host, &c, &ht, &ep))).is_empty());
    assert_eq!(e.join(host, a, &ht).slot, 0, "HELLO again and in");
}

// ---------------------------------------------------------------------------------------------
// Tickets, signatures, MACs.

#[test]
fn ticket_wrong_joiner_and_unknown_ticket_answer_identically() {
    let mut e = env();
    let (host, g, x) = (sk(1), sk(2), sk(3));
    let (_, _, gts) = lo_room(&e, &host, &[&g]);
    let t = gts[0].0;
    let a = v4(3, 1, 1);
    let wrong_joiner = e.join_raw(&x, a, &t);
    let unknown = e.join_raw(&x, a, &[0x42; 16]);
    let bad_sig = {
        let c = e.cookie(a);
        let ep = x25519_public(&eph_of(&g));
        e.send(a, &client::join(&c, &t, &pk(&g), &ep, &sign_join(&x, &c, &t, &ep)))
    };
    let low_order = {
        let c = e.cookie(a);
        let zero = [0u8; 32];
        e.send(a, &client::join(&c, &t, &pk(&g), &zero, &sign_join(&g, &c, &t, &zero)))
    };
    assert_eq!(wrong_joiner, vec![Out { dst: a, bytes: wire::refused() }]);
    assert_eq!(wrong_joiner, unknown, "the same bytes to the same place");
    assert_eq!(wrong_joiner, bad_sig);
    assert_eq!(wrong_joiner, low_order);
    assert_eq!(e.join(g, v4(3, 2, 2), &t).slot, 1, "none of them spent the ticket");
}

#[test]
fn join_with_wrong_key_signature_rejected() {
    let mut e = env();
    let (host, g, x) = (sk(1), sk(2), sk(3));
    let (_, _, gts) = lo_room(&e, &host, &[&g]);
    let t = gts[0].0;
    let a = v4(3, 1, 1);
    let c = e.cookie(a);
    let ep = x25519_public(&eph_of(&g));
    let out = e.send(a, &client::join(&c, &t, &pk(&g), &ep, &sign_join(&x, &c, &t, &ep)));
    assert_eq!(kinds(&out), vec![(a, ty::REFUSED)], "signed by another key");
    let out = e.send(a, &client::join(&c, &t, &pk(&g), &ep, &sign_join(&g, &[9; 16], &t, &ep)));
    assert_eq!(kinds(&out), vec![(a, ty::REFUSED)], "over another cookie");
    let out = e.send(a, &client::join(&c, &t, &pk(&g), &[3; 32], &sign_join(&g, &c, &t, &ep)));
    assert_eq!(kinds(&out), vec![(a, ty::REFUSED)], "the ephemeral key was swapped");
    assert_eq!(e.relay.conn_count(), 0);
    assert_eq!(e.join(g, a, &t).slot, 1, "the ticket is still good");
}

#[test]
fn ticket_single_use() {
    let mut e = env();
    let (host, g) = (sk(1), sk(2));
    let (_, _, gts) = lo_room(&e, &host, &[&g]);
    let t = gts[0].0;
    let _m = e.join(g.clone(), v4(3, 1, 1), &t);
    assert_eq!(kinds(&e.join_raw(&g, v4(3, 1, 2), &t)), vec![(v4(3, 1, 2), ty::REFUSED)]);
    assert_eq!(e.relay.conn_count(), 1);
}

#[test]
fn fifth_player_refused() {
    let mut e = env();
    let (rid, _h, gs) = e.room(10, 3, 5);
    assert_eq!(gs.iter().map(|g| g.slot).collect::<Vec<_>>(), vec![1, 2, 3]);
    assert_eq!((e.relay.conn_count(), e.finder.rooms().members(&rid).unwrap().len()), (4, 4));
    let more = e.finder.room_with_tickets(
        &pk(&sk(10)),
        &[pk(&sk(20)), pk(&sk(21)), pk(&sk(22)), pk(&sk(23))],
        IpAddr::V4(Ipv4Addr::LOCALHOST),
        e.now,
    );
    assert_eq!(more.err(), Some(FinderError::Full));
    assert_eq!(kinds(&e.join_raw(&sk(30), v4(5, 50, 1), &[0x99; 16])), vec![(v4(5, 50, 1), ty::REFUSED)]);
    assert_eq!(e.relay.conn_count(), 4);
    let c = Config { relay_players_per_room: 5, ..Config::default() };
    assert!(c.validate().is_err(), "more than four players breaks the JOIN amplification bound");
}

#[test]
fn forged_member_messages_with_sniffed_id_change_nothing() {
    let mut e = env();
    let (rid, mut h, mut gs) = e.room(10, 2, 1);
    // An on-path attacker knows every id and address but no MAC key; it spoofs the members.
    let k = [0xEEu8; 32];
    let forged = [
        (gs[0].addr, client::data(&k, &gs[0].conn, 1_000_000, 0, b"evil")),
        (gs[0].addr, client::leave(&k, &gs[0].conn, 1)),
        (gs[0].addr, client::keep(&k, &gs[0].conn, 1)),
        (h.addr, client::kick(&k, &h.conn, 1, 1)),
        (h.addr, client::transfer(&k, &h.conn, 1)),
        (h.addr, client::data(&k, &h.conn, 2, wire::TO_ALL, b"evil")),
    ];
    for (src, d) in &forged {
        assert!(e.send(*src, d).is_empty(), "type {}", d[1]);
    }
    assert_eq!(e.relay.stats().bad_mac, 6);
    assert_eq!((e.relay.conn_count(), e.finder.rooms().members(&rid).unwrap().len()), (3, 3));
    assert_eq!(e.relay.reserve_left(&rid), Some(0), "no transfer was announced");
    // The window was not poisoned: low counters still pass.
    assert_eq!(delivered_to(&e.data(&mut gs[0], 0, b"ok"), h.addr), 1);
    assert_eq!(delivered_to(&e.data(&mut h, 1, b"ok"), gs[0].addr), 1);
    assert_eq!(kinds(&e.keep(&mut gs[1])), vec![(gs[1].addr, ty::KEEP_ACK)]);
}

#[test]
fn wrong_mac_dropped_silently() {
    let mut e = env();
    let (_rid, h, g) = e.room(10, 1, 1);
    let mut d = client::data(&g[0].mac, &g[0].conn, 1, 0, b"x");
    let n = d.len();
    d[n - 1] ^= 1;
    assert!(e.send(g[0].addr, &d).is_empty());
    // A message MAC'd with another member's key is just as wrong.
    let other = client::keep(&h.mac, &g[0].conn, 2);
    assert!(e.send(g[0].addr, &other).is_empty());
    assert_eq!(e.relay.stats().bad_mac, 2);
    let ok = client::data(&g[0].mac, &g[0].conn, 1, 0, b"x");
    assert_eq!(delivered_to(&e.send(g[0].addr, &ok), h.addr), 1, "counter 1 was not used up");
}

#[test]
fn mac_bound_to_counter() {
    let mut e = env();
    let (_rid, h, g) = e.room(10, 1, 1);
    let d = client::data(&g[0].mac, &g[0].conn, 5, 0, b"x");
    assert_eq!(delivered_to(&e.send(g[0].addr, &d), h.addr), 1);
    // Replayed with a new counter (the MAC no longer fits) and with the same one (replay).
    let mut moved = d.clone();
    moved[18..26].copy_from_slice(&6u64.to_be_bytes());
    assert!(e.send(g[0].addr, &moved).is_empty());
    assert!(e.send(g[0].addr, &d).is_empty());
    let s = e.relay.stats();
    assert_eq!((s.bad_mac, s.replayed), (1, 1));
    // The destination slot is covered too.
    let mut to = client::data(&g[0].mac, &g[0].conn, 7, 0, b"x");
    to[wire::MEMBER_PREFIX] = 2;
    assert!(e.send(g[0].addr, &to).is_empty());
}

#[test]
fn rebind_with_valid_cookie_but_wrong_mac_refused() {
    let mut e = env();
    let (_rid, h, g) = e.room(10, 1, 1);
    let new = v4(1, 77, 50_000);
    let c = e.cookie(new);
    let out = e.send(new, &client::rebind(&h.mac, &g[0].conn, 1, &c));
    assert_eq!(out, vec![Out { dst: new, bytes: wire::refused() }]);
    assert!(e.send(new, &client::data(&g[0].mac, &g[0].conn, 2, 0, b"x")).is_empty(), "not moved");
    assert_eq!(delivered_to(&e.send(g[0].addr, &client::data(&g[0].mac, &g[0].conn, 3, 0, b"x")), h.addr), 1);
}

// ---------------------------------------------------------------------------------------------
// Forwarding.

#[test]
fn packets_only_forwarded_within_room() {
    let mut e = env();
    let (_r1, mut h1, mut g1) = e.room(10, 2, 1);
    let (_r2, mut h2, g2) = e.room(20, 2, 2);
    let room1: HashSet<SocketAddr> = g1.iter().map(|g| g.addr).collect();
    let out = e.data(&mut h1, wire::TO_ALL, b"ciphertext-1");
    assert_eq!(out.iter().map(|o| o.dst).collect::<HashSet<_>>(), room1);
    let got = opened(&out, &mut g1[0]);
    assert_eq!(got, vec![Relayed::Deliver { from: 0, counter: 1, body: b"ciphertext-1".to_vec() }], "forwarded untouched");
    let out = e.data(&mut g1[0], 0, b"to-host");
    assert_eq!(kinds(&out), vec![(h1.addr, ty::DELIVER)]);
    assert!(matches!(opened(&out, &mut h1)[..], [Relayed::Deliver { from: 1, .. }]), "from slot 1");
    assert!(e.data(&mut g1[0], 2, b"x").is_empty());
    assert!(e.data(&mut g1[0], wire::TO_ALL, b"x").is_empty());
    let out = e.data(&mut h2, wire::TO_ALL, b"ciphertext-2");
    assert!(out.iter().all(|o| g2.iter().any(|g| g.addr == o.dst)));
    let stolen = client::data(&h1.mac, &h1.conn, 999, wire::TO_ALL, b"x");
    assert!(e.send(g2[0].addr, &stolen).is_empty());
    assert!(e.data(&mut h1, 3, b"x").is_empty());
}

#[test]
fn data_from_other_address_dropped() {
    let mut e = env();
    let (_rid, h, g) = e.room(10, 1, 1);
    let d = client::data(&g[0].mac, &g[0].conn, 1, 0, b"x");
    assert!(e.send(v4(1, 200, 41_000), &d).is_empty(), "another host");
    assert!(e.send(v4(1, 10, 41_001), &d).is_empty(), "another port");
    assert_eq!(e.relay.stats().wrong_addr, 2);
    assert_eq!(kinds(&e.send(g[0].addr, &d)), vec![(h.addr, ty::DELIVER)]);
}

#[test]
fn replayed_packet_dropped() {
    let mut e = env();
    let (_rid, mut h, g) = e.room(10, 1, 1);
    let p = client::data(&h.mac, &h.conn, 5, 1, b"once");
    assert_eq!(delivered_to(&e.send(h.addr, &p), g[0].addr), 1);
    assert!(e.send(h.addr, &p).is_empty(), "replay");
    let p3 = client::data(&h.mac, &h.conn, 3, 1, b"late");
    assert_eq!(delivered_to(&e.send(h.addr, &p3), g[0].addr), 1);
    assert!(e.send(h.addr, &p3).is_empty());
    h.ctr = 5000;
    assert_eq!(delivered_to(&e.data(&mut h, 1, b"x"), g[0].addr), 1);
    assert!(e.send(h.addr, &client::data(&h.mac, &h.conn, 5001 - 1025, 1, b"old")).is_empty());
    assert_eq!(e.relay.stats().replayed, 3);
}

#[test]
fn address_change_requires_new_cookie() {
    let mut e = env();
    let (_rid, mut h, mut g) = e.room(10, 1, 1);
    let new = v4(1, 77, 50_000);
    let old = g[0].addr;
    assert!(e.send(new, &client::data(&g[0].mac, &g[0].conn, 1, 0, b"x")).is_empty());
    // The old address's cookie: silent drop.
    let old_cookie = e.cookie(old);
    assert!(e.send(new, &client::rebind(&g[0].mac, &g[0].conn, 2, &old_cookie)).is_empty());
    // A fresh cookie and the connection's MAC: moved.
    let c = e.cookie(new);
    let out = e.send(new, &client::rebind(&g[0].mac, &g[0].conn, 3, &c));
    assert_eq!(kinds(&out), vec![(new, ty::REBOUND)]);
    assert_eq!(g[0].rx.open(&out[0].bytes), Some(Relayed::Rebound(g[0].conn)));
    assert!(e.send(new, &client::rebind(&g[0].mac, &g[0].conn, 3, &c)).is_empty(), "a replayed REBIND");
    g[0].addr = new;
    g[0].ctr = 3;
    assert_eq!(kinds(&e.data(&mut g[0], 0, b"y")), vec![(h.addr, ty::DELIVER)]);
    assert!(e.send(old, &client::data(&g[0].mac, &g[0].conn, 100, 0, b"z")).is_empty(), "the old address is out");
    assert_eq!(delivered_to(&e.data(&mut h, 1, b"w"), new), 1);
    let known = e.relay.known();
    let k = known.read().unwrap();
    assert!(k.contains(&(g[0].conn, new)) && !k.contains(&(g[0].conn, old)));
}

// ---------------------------------------------------------------------------------------------
// Budgets.

/// `n` 1000-byte DATA from `m` to `to` at one instant: how many pass.
fn burst_count(e: &mut Env, m: &mut Member, to: u8, n: usize) -> usize {
    (0..n).filter(|_| !e.data(m, to, &[0u8; 1000]).is_empty()).count()
}

const PKT_COST: usize = wire::DELIVER_OVERHEAD + 1000 + UDP_OVERHEAD_V4;
const BUCKET: usize = 64 * 1024;
const RESERVE: usize = 512 * 1024;

#[test]
fn room_rate_limit_32kib_sustained_512kib_burst() {
    let mut e = env();
    let (_rid, mut h, _g) = e.room(10, 1, 1);
    assert!(e.transfer(&mut h).is_empty());
    let first = burst_count(&mut e, &mut h, 1, 2000);
    let expect = BUCKET / PKT_COST + RESERVE / PKT_COST;
    assert!(first.abs_diff(expect) <= 1, "{first} vs {expect}");
    let mut sustained = 0;
    for _ in 0..100 {
        e.now += 100;
        sustained += burst_count(&mut e, &mut h, 1, 10);
    }
    let per_s = sustained * PKT_COST / 10;
    assert!((30 * 1024..=33 * 1024).contains(&per_s), "{per_s} B/s");
}

#[test]
fn room_rate_limit_32kib_s_with_save_burst() {
    let mut e = env();
    let (rid, mut h, _g) = e.room(10, 1, 1);
    let save = 500 * 1024 / 1000;
    assert_eq!(e.relay.reserve_left(&rid), Some(0));
    e.transfer(&mut h);
    assert_eq!(burst_count(&mut e, &mut h, 1, save), save, "a 500 KiB save in one go");
    // A second announce within 30 s is refused; the reserve does not come back.
    e.transfer(&mut h);
    assert_eq!(e.relay.stats().transfer_limited, 1);
    e.now += 2000;
    assert!(burst_count(&mut e, &mut h, 1, save) < save / 4);
    e.now += 30_000;
    e.transfer(&mut h);
    assert_eq!(e.relay.reserve_left(&rid), Some(RESERVE as u64), "set to 512 KiB, not added");
    assert_eq!(burst_count(&mut e, &mut h, 1, save), save);
}

#[test]
fn ordinary_overrun_does_not_consume_the_reserve() {
    let mut e = env();
    let (rid, mut h, _g) = e.room(10, 1, 1);
    let n = burst_count(&mut e, &mut h, 1, 500);
    assert_eq!(n, BUCKET / PKT_COST, "the 64 KiB bucket only");
    assert_eq!(e.relay.reserve_left(&rid), Some(0));
    e.transfer(&mut h);
    assert_eq!(e.relay.reserve_left(&rid), Some(RESERVE as u64), "untouched by the overrun");
}

#[test]
fn guest_flood_cannot_burn_the_reserve() {
    let mut e = env();
    let (rid, mut h, mut g) = e.room(10, 1, 1);
    e.transfer(&mut h);
    let n = burst_count(&mut e, &mut g[0], 0, 2000);
    assert!(n <= BUCKET / PKT_COST, "{n}");
    assert_eq!(e.relay.reserve_left(&rid), Some(RESERVE as u64));
}

#[test]
fn non_host_transfer_dropped() {
    let mut e = env();
    let (rid, _h, mut g) = e.room(10, 1, 1);
    assert!(e.transfer(&mut g[0]).is_empty());
    assert_eq!(e.relay.reserve_left(&rid), Some(0));
    assert_eq!(e.relay.stats().transfers, 0);
}

#[test]
fn transfer_announce_rate_limited() {
    let mut e = env();
    let (_rid, mut h, _g) = e.room(10, 1, 1);
    e.transfer(&mut h);
    for _ in 0..29 {
        e.now += 1000;
        let _ = e.keep(&mut h);
        e.transfer(&mut h);
    }
    let s = e.relay.stats();
    assert_eq!((s.transfers, s.transfer_limited), (1, 29));
    e.now += 1000;
    e.transfer(&mut h);
    assert_eq!(e.relay.stats().transfers, 2);
}

#[test]
fn fan_out_counts_against_budget() {
    let mut e = env();
    let (_rid, mut h, _gs) = e.room(10, 3, 1);
    let all = burst_count(&mut e, &mut h, wire::TO_ALL, 2000);
    let expect = BUCKET / (3 * PKT_COST);
    assert_eq!(all, expect, "three recipients cost three times");
    assert_eq!(e.relay.stats().over_budget, u64::try_from(2000 - all).unwrap());
}

#[test]
fn ipv6_recipients_cost_their_larger_headers() {
    let mut e = env();
    let host = sk(1);
    let g = sk(2);
    let (_, ht, gts) = lo_room(&e, &host, &[&g]);
    let mut h = e.join(host, v4(1, 1, 1), &ht);
    let six = SocketAddr::new(IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb8, 0, 0, 0, 0, 0, 2)), 5);
    let _gm = e.join(g, six, &gts[0].0);
    let n = burst_count(&mut e, &mut h, 1, 500);
    assert_eq!(n, BUCKET / (wire::DELIVER_OVERHEAD + 1000 + 48));
}

// ---------------------------------------------------------------------------------------------
// Ingress fairness.

#[test]
fn member_flood_leaves_other_members_throughput_intact() {
    let config = Config { relay_egress_bytes_per_s: 1 << 30, ..Config::default() };
    let config = Config { relay_join_per_src_per_s: 1000, relay_join_per_48_per_s: 1000, ..config };
    let mut e = env_with(config);
    let (_rid, _h, mut gs) = e.room(10, 2, 1);
    let mut g2 = gs.pop().unwrap();
    let mut g1 = gs.pop().unwrap();
    let (mut flood_ok, mut quiet_ok) = (0usize, 0usize);
    for _ in 0..100 {
        e.now += 100;
        flood_ok += burst_count(&mut e, &mut g1, 0, 50);
        quiet_ok += burst_count(&mut e, &mut g2, 0, 1);
        if e.now % 10_000 < 100 {
            let _ = e.advance(0);
        }
    }
    assert!(quiet_ok >= 98, "the quiet member got {quiet_ok}/100 through");
    // The flooder stays near its 60 % share of 32 KiB/s, plus the bucket it took at the start
    // while the others were still idle.
    let flood_rate = flood_ok * PKT_COST / 10;
    assert!(flood_rate <= 32 * 1024 * 6 / 10 + BUCKET / 10 + PKT_COST, "{flood_rate} B/s");
    assert!(e.relay.stats().over_budget > 0);
    assert!(e.relay.stats().conn_limited > 0, "200 packets/s per connection");
}

#[test]
fn junk_only_member_is_rate_limited() {
    let config = Config { relay_join_per_src_per_s: 1000, relay_join_per_48_per_s: 1000, ..Config::default() };
    let mut e = env_with(config);
    let (_rid, _h, mut g) = e.room(10, 2, 1);
    // No route (a guest to another guest) and replays: all charged to the connection.
    let mut passed = 0;
    for i in 0..1000 {
        let d = if i % 2 == 0 {
            g[0].ctr += 1;
            client::data(&g[0].mac, &g[0].conn, g[0].ctr, 2, b"x")
        } else {
            client::data(&g[0].mac, &g[0].conn, 1, 0, b"x")
        };
        let before = e.relay.stats().conn_limited;
        let _ = e.send(g[0].addr, &d);
        if e.relay.stats().conn_limited == before {
            passed += 1;
        }
    }
    assert_eq!(passed, 400, "the packet bucket's burst");
    e.now += 1000;
    let before = e.relay.stats().conn_limited;
    let _ = e.data(&mut g[1], 0, b"y");
    assert_eq!(e.relay.stats().conn_limited, before, "another member is not affected");
}

#[test]
fn counter_jump_packet_is_cheap_and_ignored() {
    let mut e = env();
    let (_rid, h, g) = e.room(10, 1, 1);
    let start = Instant::now();
    for i in 0..10_000u64 {
        let d = client::data(&g[0].mac, &g[0].conn, MAX_JUMP + 2 + i, 0, b"x");
        assert!(e.send(g[0].addr, &d).is_empty());
    }
    assert!(start.elapsed() < Duration::from_secs(10), "{:?}", start.elapsed());
    assert_eq!(e.relay.stats().replayed, 10_000);
    let ok = client::data(&g[0].mac, &g[0].conn, 1, 0, b"x");
    assert_eq!(delivered_to(&e.send(g[0].addr, &ok), h.addr), 1, "the window did not move");
    // Unknown connection ids cost one map lookup.
    let start = Instant::now();
    for i in 0..100_000u32 {
        let mut c = [0u8; 16];
        c[..4].copy_from_slice(&i.to_be_bytes());
        let _ = e.send(g[0].addr, &client::data(&[0; 32], &c, 1, 0, b"x"));
    }
    assert!(start.elapsed() < Duration::from_secs(20), "{:?}", start.elapsed());
}

// ---------------------------------------------------------------------------------------------
// Membership.

#[test]
fn kick_removes_member_and_blocks_rejoin() {
    let mut e = env();
    let (rid, mut h, mut gs) = e.room(10, 2, 1);
    let mut g2 = gs.pop().unwrap();
    assert!(e.kick(&mut g2, 1).is_empty(), "a guest cannot kick");
    let mut g1 = gs.pop().unwrap();
    let out = e.kick(&mut h, 1);
    assert!(opened(&out, &mut g1).contains(&Relayed::Gone(gone::KICKED)), "{out:?}");
    let kh = key_hash(&pk(&g1.key));
    assert!(opened(&out, &mut g2).contains(&Relayed::Peer { slot: 1, event: peer::KICKED, key_hash: kh }));
    assert!(e.data(&mut g1, 0, b"x").is_empty(), "cannot send");
    assert_eq!(delivered_to(&e.data(&mut h, wire::TO_ALL, b"y"), g1.addr), 0, "cannot receive");
    assert!(e.finder.rooms().is_blocked(&rid, &key_hash(&pk(&g1.key))));
    assert!(e.kick(&mut h, 0).is_empty());
    assert!(e.kick(&mut h, 3).is_empty());
    assert_eq!(e.relay.conn_count(), 2);
}

#[test]
fn kicked_member_stops_receiving_and_cannot_send() {
    let mut e = env();
    let (_rid, mut h, mut gs) = e.room(10, 2, 1);
    e.finder.on_block(&pk(&h.key), &pk(&gs[0].key), e.now);
    let out = e.advance(1000);
    assert!(opened(&out, &mut gs[0]).contains(&Relayed::Gone(gone::KICKED)), "{out:?}");
    let kh = key_hash(&pk(&gs[0].key));
    assert!(opened(&out, &mut gs[1]).contains(&Relayed::Peer { slot: 1, event: peer::KICKED, key_hash: kh }));
    let out = e.data(&mut h, wire::TO_ALL, b"z");
    assert_eq!((delivered_to(&out, gs[0].addr), delivered_to(&out, gs[1].addr)), (0, 1));
    assert!(e.data(&mut gs[0], 0, b"x").is_empty());
    assert_eq!(e.relay.stats().kicked, 1);
}

#[test]
fn closed_room_stops_relaying_immediately() {
    let mut e = env();
    let (rid, mut h, mut gs) = e.room(10, 2, 1);
    assert_eq!(delivered_to(&e.data(&mut h, wire::TO_ALL, b"a"), gs[0].addr), 1);
    e.finder.rooms().close(&rid);
    let out = e.data(&mut h, wire::TO_ALL, b"b");
    assert_eq!(out.len(), 3);
    for m in std::iter::once(&mut h).chain(gs.iter_mut()) {
        assert_eq!(opened(&out, m), vec![Relayed::Gone(gone::CLOSED)]);
    }
    assert_eq!((e.relay.conn_count(), e.relay.room_count()), (0, 0));
    assert!(e.relay.known().read().unwrap().is_empty());
}

#[test]
fn host_leave_closes_room_and_guest_leave_frees_slot() {
    let mut e = env();
    let (rid, mut h, mut gs) = e.room(10, 2, 1);
    let mut g2 = gs.pop().unwrap();
    let out = e.leave(&mut g2);
    assert!(opened(&out, &mut g2).contains(&Relayed::Gone(gone::LEFT)));
    assert_eq!(e.finder.rooms().members(&rid).unwrap().len(), 2);
    let out = e.leave(&mut h);
    assert!(opened(&out, &mut gs[0]).contains(&Relayed::Gone(gone::CLOSED)), "{out:?}");
    assert!(e.finder.rooms().members(&rid).is_none());
    assert_eq!(e.relay.conn_count(), 0);
}

#[test]
fn host_refused_at_relay_room_cap_keeps_finder_room() {
    let config = Config { rooms_max: 1, ..cfg() };
    let mut e = env_with(config);
    let (r1, _h1, _g1) = e.room(10, 1, 1);
    // The finder closes room 1, the relay has not polled yet: its room table is full.
    e.finder.rooms().close(&r1);
    let host = sk(20);
    let (r2, ht, _) = lo_room(&e, &host, &[&sk(21)]);
    assert_eq!(kinds(&e.join_raw(&host, v4(2, 1, 1), &ht)), vec![(v4(2, 1, 1), ty::REFUSED)]);
    assert!(e.finder.rooms().members(&r2).is_some(), "the finder's room is still there");
    let _ = e.advance(1000);
    let t = e.finder.tickets().mint_host_ticket(&r2, &pk(&host), e.now).unwrap();
    assert_eq!(e.join(host, v4(2, 1, 1), &t).slot, 0, "the host gets in once the relay caught up");
}

#[test]
fn idle_member_removed_after_30s() {
    let mut e = env();
    let (rid, mut h, mut gs) = e.room(10, 1, 1);
    let mut out = Vec::new();
    for _ in 0..29 {
        out.extend(e.advance(1000));
        assert_eq!(kinds(&e.keep(&mut h)), vec![(h.addr, ty::KEEP_ACK)]);
    }
    assert!(out.is_empty(), "{out:?}");
    assert_eq!(e.relay.conn_count(), 2);
    let out = e.advance(1000);
    assert!(opened(&out, &mut gs[0]).contains(&Relayed::Gone(gone::IDLE)), "{out:?}");
    let kh = key_hash(&pk(&gs[0].key));
    let got = opened(&out, &mut h);
    assert!(got.contains(&Relayed::Peer { slot: 1, event: peer::IDLE, key_hash: kh }), "{got:?}");
    assert_eq!(e.relay.conn_count(), 1);
    assert_eq!(e.finder.rooms().members(&rid).unwrap().len(), 1, "the finder released the slot");
}

#[test]
fn idle_member_dropped_after_30s() {
    let mut e = env();
    let (rid, _h, mut gs) = e.room(10, 1, 1);
    assert!(e.advance(29_000).is_empty());
    let out = e.advance(1000);
    let got = opened(&out, &mut gs[0]);
    assert!(got.contains(&Relayed::Gone(gone::IDLE)) || got.contains(&Relayed::Gone(gone::CLOSED)), "{got:?}");
    assert_eq!((e.relay.conn_count(), e.relay.room_count()), (0, 0));
    assert!(e.finder.rooms().members(&rid).is_none(), "the host's idle leave closed the finder's room");
}

// ---------------------------------------------------------------------------------------------
// Bounds, privacy, robustness.

#[test]
fn relay_state_bounded_under_address_flood() {
    let config = Config { relay_join_global_per_s: 1, relay_join_global_burst: 20, ..cfg() };
    let mut e = env_with(config);
    let k = sk(1);
    for i in 0..20_000u32 {
        let [_, b, c, d] = i.to_be_bytes();
        let src = SocketAddr::new(IpAddr::V4(Ipv4Addr::new(100, b, c, d)), 7000);
        let cookie = e.cookie(src);
        let out = e.send(src, &client::join(&cookie, &[d; 16], &pk(&k), &[9; 32], &[7; 64]));
        assert!(out.iter().all(|o| o.dst == src && o.bytes == wire::refused()));
    }
    assert_eq!((e.relay.conn_count(), e.relay.room_count()), (0, 0));
    assert!(e.relay.known().read().unwrap().is_empty());
    assert!(e.relay.stats().refused <= 20, "the global bucket caps signature checks");
}

fn ip_bytes(a: &SocketAddr) -> Vec<u8> {
    match a.ip() {
        IpAddr::V4(v) => v.octets().to_vec(),
        IpAddr::V6(v) => v.octets().to_vec(),
    }
}

fn contains(hay: &[u8], needle: &[u8]) -> bool {
    hay.windows(needle.len()).any(|w| w == needle)
}

/// A full session with recognisable addresses; every non-DELIVER message and the stats checked
/// for address bytes and text.
fn address_scan(e: &mut Env) {
    let mut all = Vec::new();
    let (_rid, mut h, mut gs) = e.room(10, 3, 171);
    let mut addrs: Vec<SocketAddr> = gs.iter().map(|g| g.addr).collect();
    addrs.push(h.addr);
    all.extend(e.data(&mut h, wire::TO_ALL, b"x"));
    all.extend(e.data(&mut gs[0], 0, b"y"));
    all.extend(e.keep(&mut h));
    all.extend(e.kick(&mut h, 3));
    let new = SocketAddr::new(IpAddr::V6("2001:db8:abcd:1234::99".parse().unwrap()), 55_555);
    addrs.push(new);
    let c = e.cookie(new);
    gs[1].ctr += 1;
    all.extend(e.send(new, &client::rebind(&gs[1].mac, &gs[1].conn, gs[1].ctr, &c)));
    gs[1].addr = new;
    all.extend(e.leave(&mut gs[0]));
    all.extend(e.advance(31_000));
    assert!(all.iter().any(|o| o.bytes[1] == ty::PEER) && all.iter().any(|o| o.bytes[1] == ty::GONE));
    for o in all.iter().filter(|o| o.bytes[1] != ty::DELIVER) {
        for a in &addrs {
            assert!(!contains(&o.bytes, &ip_bytes(a)), "{:?} carries an address", o.bytes);
        }
        let want = match o.bytes[1] {
            ty::COOKIE => wire::COOKIE_LEN,
            ty::WELCOME => wire::WELCOME_LEN,
            ty::REBOUND => wire::REBOUND_LEN,
            ty::PEER => wire::PEER_LEN,
            ty::GONE => wire::GONE_LEN,
            ty::KEEP_ACK => wire::KEEP_ACK_LEN,
            ty::REFUSED => 2,
            t => panic!("unexpected type {t}"),
        };
        assert_eq!(o.bytes.len(), want);
    }
    let logs = format!("{}\n{:?}", e.relay.stats(), e.relay.stats());
    for a in &addrs {
        assert!(!logs.contains(&a.ip().to_string()) && !logs.contains(&a.to_string()), "{logs}");
    }
}

#[test]
fn control_messages_contain_no_addresses() {
    let mut e = env();
    address_scan(&mut e);
}

#[test]
fn no_address_in_control_messages_or_logs() {
    let mut e = env();
    address_scan(&mut e);
    // The real log output of the socket runner, captured while two clients talk through it.
    let (logger, buf) = skypc_server::logging::LineLogger::capture();
    let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
    let ports = tracing::subscriber::with_default(logger, || rt.block_on(loopback_session(Duration::from_millis(50))));
    let text = buf.lock().unwrap().clone();
    assert!(text.contains("skypc::relay") && text.contains("forwarded=2"), "{text}");
    assert!(!text.contains("127.0.0.1") && !text.contains("::1"), "{text}");
    for p in ports {
        assert!(!text.contains(&p.to_string()), "port {p} in {text}");
    }
}

#[test]
fn oversized_and_truncated_datagrams_dropped() {
    let mut e = env();
    let (_rid, h, g) = e.room(10, 1, 1);
    let c = e.cookie(v4(9, 9, 9));
    let msgs = [
        client::hello(),
        client::join(&c, &[1; 16], &[2; 32], &[5; 32], &[3; 64]),
        client::rebind(&g[0].mac, &g[0].conn, 1, &c),
        client::data(&h.mac, &h.conn, 1, 1, b"abc"),
        client::keep(&h.mac, &h.conn, 2),
        client::leave(&g[0].mac, &g[0].conn, 3),
        client::kick(&h.mac, &h.conn, 4, 1),
        client::transfer(&h.mac, &h.conn, 5),
    ];
    let before = e.relay.stats().malformed;
    let mut dropped = 0u64;
    for m in &msgs {
        for cut in 0..m.len() {
            if m[1] == ty::DATA && cut >= wire::DATA_OVERHEAD {
                continue;
            }
            assert!(e.send(h.addr, &m[..cut]).is_empty(), "type {} cut at {cut}", m[1]);
            dropped += 1;
        }
        if m[1] != ty::DATA {
            let mut long = m.clone();
            long.push(0);
            assert!(e.send(h.addr, &long).is_empty(), "type {} one byte long", m[1]);
            dropped += 1;
        }
    }
    let huge = client::data(&h.mac, &h.conn, 2, 1, &[0u8; wire::MAX_BODY + 1]);
    assert_eq!(huge.len(), wire::MAX_DATAGRAM + 1);
    assert!(e.send(h.addr, &huge).is_empty());
    assert!(e.send(h.addr, &vec![0u8; 65_507]).is_empty());
    dropped += 2;
    assert_eq!(e.relay.stats().malformed - before, dropped);
    assert_eq!(e.relay.conn_count(), 2, "nobody left on a truncated LEAVE");
}

/// xorshift64*: a fixed, dependency-free byte source for the corpus.
struct Rng(u64);

impl Rng {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 >> 12;
        self.0 ^= self.0 << 25;
        self.0 ^= self.0 >> 27;
        self.0.wrapping_mul(0x2545_F491_4F6C_DD1D)
    }
}

#[test]
fn arbitrary_bytes_never_panic_the_parser_or_relay() {
    let mut e = env();
    let (_rid, h, g) = e.room(10, 2, 1);
    let members = [(h.conn, h.mac), (g[0].conn, g[0].mac), (g[1].conn, g[1].mac)];
    let addrs = [h.addr, g[0].addr, g[1].addr, v4(8, 8, 8)];
    let mut r = Rng(0x9E37_79B9_7F4A_7C15);
    for i in 0..200_000u32 {
        let len = usize::try_from(r.next() % 1300).unwrap();
        let mut d: Vec<u8> = (0..len).map(|_| u8::try_from(r.next() & 0xFF).unwrap()).collect();
        if len >= 2 && i % 4 != 0 {
            d[0] = wire::VERSION;
            d[1] = [1u8, 3, 6, 8, 10, 11, 15, 16][usize::try_from(r.next() % 8).unwrap()];
        }
        if len >= 18 && i % 3 == 0 {
            let (conn, mac) = members[usize::try_from(r.next() % 3).unwrap()];
            d[2..18].copy_from_slice(&conn);
            // Half of those get a valid MAC, so the deep paths run too.
            if i % 2 == 0
                && let Ok(wire::Packet::Member(m)) = wire::parse(&d)
            {
                let at = m.authed.len();
                let tag = skypc_server::relay::session::mac(&mac, &d[..at]);
                d[at..at + 16].copy_from_slice(&tag);
            }
        }
        let _ = wire::parse(&d);
        let src = addrs[usize::try_from(r.next() % 4).unwrap()];
        let _ = e.send(src, &d);
        if i % 10_000 == 0 {
            let _ = e.advance(1000);
        }
    }
    for t in 0..=255u8 {
        for len in [0usize, 1, 2, 3, 17, 18, 19, 26, 27, 41, 42, 43, 44, 57, 58, 59, 63, 64, 65, 161, 162, 163, 231, 232, 233, 1199, 1200, 1201] {
            let mut d = vec![0xFFu8; len];
            if len > 1 {
                d[0] = wire::VERSION;
                d[1] = t;
            }
            let _ = wire::parse(&d);
            let _ = e.send(h.addr, &d);
        }
    }
}

#[test]
fn captured_header_with_junk_body_is_dropped_and_charges_nothing() {
    let config = Config { relay_conn_pkts_per_s: 1, relay_conn_pkts_burst: 3, ..cfg() };
    let mut e = env_with(config);
    let (_rid, h, mut g) = e.room(10, 1, 1);
    let real = client::data(&g[0].mac, &g[0].conn, 1, 0, b"real body");
    // An on-path attacker keeps the header and the MAC, swaps the body, and sends from the
    // member's own address.
    for i in 0..50u8 {
        let mut fake = real[..wire::DATA_BODY_AT].to_vec();
        fake.extend_from_slice(&[i; 9]);
        fake.extend_from_slice(&real[real.len() - wire::MAC_LEN..]);
        assert!(e.send(g[0].addr, &fake).is_empty());
    }
    let s = e.relay.stats();
    assert_eq!((s.bad_mac, s.conn_limited, s.replayed), (50, 0, 0));
    // The member's bucket (burst 3) is untouched and counter 1 is still fresh.
    let got: usize = (0..3).map(|_| delivered_to(&e.data(&mut g[0], 0, b"x"), h.addr)).sum();
    assert_eq!(got, 3);
}

#[test]
fn forged_relay_messages_are_rejected_by_the_client() {
    let mut e = env();
    let (_rid, mut h, mut g) = e.room(10, 1, 1);
    // A third party that saw the traffic but not the handshake has no down key.
    let wrong = [0x33u8; 32];
    for d in [
        wire::gone(&wrong, 100, gone::KICKED),
        wire::gone(&wrong, 101, gone::CLOSED),
        wire::peer(&wrong, 102, 0, peer::LEFT, &[0; 32]),
        wire::deliver(&wrong, 103, 0, 5, b"x"),
        wire::keep_ack(&wrong, 104),
        wire::rebound(&wrong, 105, &g[0].conn),
    ] {
        assert_eq!(g[0].rx.open(&d), None, "type {}", d[1]);
    }
    // Another member's real sealed message does not open with this member's key.
    let hosts = e.keep(&mut h);
    assert_eq!(g[0].rx.open(&hosts[0].bytes), None);
    assert_eq!(h.rx.open(&hosts[0].bytes), Some(Relayed::KeepAck));
    // A real one opens once; a replay of it does not.
    let out = e.data(&mut h, 1, b"ok");
    assert_eq!(opened(&out, &mut g[0]).len(), 1);
    assert_eq!(g[0].rx.open(&out[0].bytes), None, "replayed");
    // Every relay message to a member is sealed: a whole session opens cleanly.
    let mut all = e.keep(&mut g[0]);
    all.extend(e.leave(&mut g[0]));
    let got = opened(&all, &mut g[0]);
    assert_eq!(got, vec![Relayed::KeepAck, Relayed::Gone(gone::LEFT)]);
}

#[test]
fn join_spread_over_many_48s_of_one_32_is_bounded() {
    let config = Config { relay_join_global_per_s: 1000, relay_join_global_burst: 2000, ..cfg() };
    let config = Config { relay_join_per_src_per_s: 5, relay_join_per_48_per_s: 50, relay_join_per_32_per_s: 200, ..config };
    let mut e = env_with(config);
    let k = sk(1);
    let mut refused = 0;
    for i in 0..1000u16 {
        // A different /48 each time, all in 2001:db8::/32.
        let src = SocketAddr::new(IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb8, i, 0, 0, 0, 0, 1)), 5000);
        let c = e.cookie(src);
        refused += e.send(src, &client::join(&c, &[7; 16], &pk(&k), &[9; 32], &[7; 64])).len();
    }
    assert_eq!(refused, 200, "relay_join_per_32_per_s");
    let host = sk(2);
    let (_, ht, _) = lo_room(&e, &host, &[&sk(3)]);
    let other = SocketAddr::new(IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb9, 0, 0, 0, 0, 0, 1)), 5000);
    assert_eq!(e.join(host, other, &ht).slot, 0, "another /32 gets in");
}

#[test]
fn forged_or_blind_welcome_is_rejected_by_the_client() {
    let mut e = env();
    let host = sk(1);
    let (_, ht, _) = lo_room(&e, &host, &[&sk(2)]);
    let a = v4(4, 4, 4);
    let c = e.cookie(a);
    let es = eph_of(&host);
    let ep = x25519_public(&es);
    // A blind off-path attacker: its own ephemeral key, a guessed transcript (it never saw the
    // cookie or the ticket), any MAC.
    let attacker = [0x42u8; 32];
    let ae = x25519_public(&attacker);
    let shared = x25519(&attacker, &ep).unwrap();
    let guess = Transcript { cookie: &[0; 16], ticket: &[0; 16], client_eph: &ep, relay_eph: &ae, conn: &[9; 16], slot: 0 };
    let blind = wire::welcome(&[9; 16], 0, &ae, &down_key(&shared, &guess));
    assert!(client::accept_welcome(&blind, &c, &ht, &es, &ep).is_none(), "blind WELCOME");
    let mut junk = blind.clone();
    junk[60] ^= 1;
    assert!(client::accept_welcome(&junk, &c, &ht, &es, &ep).is_none());
    assert!(client::accept_welcome(&blind[..wire::WELCOME_MAC_AT], &c, &ht, &es, &ep).is_none(), "old 51-byte form");
    // The real one is accepted; a slot or conn changed in transit is not.
    let out = e.send(a, &client::join(&c, &ht, &pk(&host), &ep, &sign_join(&host, &c, &ht, &ep)));
    let w = &out[0].bytes;
    let mut moved = w.clone();
    moved[18] = 3;
    assert!(client::accept_welcome(&moved, &c, &ht, &es, &ep).is_none());
    let sess = client::accept_welcome(w, &c, &ht, &es, &ep).unwrap();
    assert_eq!(sess.slot, 0);
}

#[test]
fn rejoin_reply_burst_fits_in_the_join() {
    let mut e = env();
    let (rid, h, _gs) = e.room(10, 3, 1);
    // The host's game restarts: a new ticket, same key, same slot, same address.
    let t = e.finder.tickets().mint_host_ticket(&rid, &pk(&h.key), e.now).unwrap();
    let c = e.cookie(h.addr);
    let es = eph_of(&h.key);
    let ep = x25519_public(&es);
    let join = client::join(&c, &t, &pk(&h.key), &ep, &sign_join(&h.key, &c, &t, &ep));
    let out = e.send(h.addr, &join);
    let to_src: Vec<&Out> = out.iter().filter(|o| o.dst == h.addr).collect();
    let bytes: usize = to_src.iter().map(|o| o.bytes.len()).sum();
    assert_eq!(
        to_src.iter().map(|o| o.bytes[1]).collect::<Vec<_>>(),
        vec![ty::WELCOME, ty::PEER, ty::PEER, ty::PEER],
        "no GONE for the replaced connection to the same address"
    );
    assert!(bytes <= join.len(), "{bytes} > {}", join.len());
    assert_eq!((bytes, join.len()), (wire::WELCOME_LEN + 3 * wire::PEER_LEN, wire::JOIN_LEN));
    assert!(client::accept_welcome(&to_src[0].bytes, &c, &t, &es, &ep).is_some());
    assert_eq!(e.relay.conn_count(), 4, "replaced, not added");
}

fn lane_index(l: Lane) -> usize {
    match l {
        Lane::Fast => 0,
        Lane::Slow => 1,
        Lane::Demoted => 2,
    }
}

/// One member floods (bad-MAC and valid DATA, 30000/s from its own address), another sends 100
/// DATA/s and a newcomer does HELLO and JOIN, through bounded lanes (256 each) and a worker that
/// handles 10000 datagrams/s, for one second of fake time. `fair`: the serve runner's
/// [`Classifier`] and [`Schedule`]; otherwise round 1's fast-first lanes by membership alone.
/// Returns (the newcomer got WELCOME, the quiet member's packets the host received).
fn queue_flood(fair: bool) -> (bool, usize) {
    let config = Config { relay_join_per_src_per_s: 1000, relay_join_per_48_per_s: 1000, ..Config::default() };
    let mut e = env_with(config.clone());
    let (_rid, mut h, mut gs) = e.room(10, 2, 1);
    let mut quiet = gs.pop().unwrap();
    let mut flood = gs.pop().unwrap();
    let newcomer = sk(40);
    let (_, nt, _) = lo_room(&e, &newcomer, &[&sk(41)]);
    let new_addr = v4(9, 9, 9);
    let mut cls = Classifier::new(e.relay.known(), config.relay_conn_pkts_per_s, config.relay_conn_pkts_burst);
    let mut sched = Schedule::default();
    let mut lanes: [VecDeque<(SocketAddr, Vec<u8>)>; 3] = Default::default();
    let (mut cookie, mut welcomed, mut quiet_got) = (None::<[u8; 16]>, false, 0usize);
    for step in 0..100u32 {
        e.now += 10;
        let mut arrivals: Vec<(SocketAddr, Vec<u8>)> = Vec::new();
        for i in 0..300u64 {
            let d = if i % 2 == 0 {
                client::data(&[0xEE; 32], &flood.conn, 1_000_000 + u64::from(step) * 300 + i, 0, b"junk")
            } else {
                flood.ctr += 1;
                client::data(&flood.mac, &flood.conn, flood.ctr, 0, b"f")
            };
            arrivals.push((flood.addr, d));
        }
        quiet.ctr += 1;
        arrivals.push((quiet.addr, client::data(&quiet.mac, &quiet.conn, quiet.ctr, 0, b"q")));
        if !welcomed && step % 5 == 0 {
            let d = match cookie {
                None => client::hello(),
                Some(c) => {
                    let ep = x25519_public(&eph_of(&newcomer));
                    client::join(&c, &nt, &pk(&newcomer), &ep, &sign_join(&newcomer, &c, &nt, &ep))
                }
            };
            arrivals.push((new_addr, d));
        }
        for (src, d) in arrivals {
            let lane = if fair {
                cls.classify(e.now, src, &d)
            } else {
                let conn: ConnId = d[2..18].try_into().unwrap_or([0; 16]);
                if ty::member(d[1]) && e.relay.known().read().unwrap().contains(&(conn, src)) { Lane::Fast } else { Lane::Slow }
            };
            let q = &mut lanes[lane_index(lane)];
            if q.len() < 256 {
                q.push_back((src, d));
            }
        }
        for _ in 0..100 {
            let item = if fair {
                sched.pick(|l| lanes[lane_index(l)].pop_front())
            } else {
                lanes[0].pop_front().or_else(|| lanes[1].pop_front()).or_else(|| lanes[2].pop_front())
            };
            let Some((src, d)) = item else { break };
            let out = e.send(src, &d);
            for o in &out {
                if o.dst == new_addr && o.bytes[1] == ty::COOKIE {
                    cookie = Some(o.bytes[2..18].try_into().unwrap());
                }
                welcomed |= o.dst == new_addr && o.bytes[1] == ty::WELCOME;
            }
            quiet_got += opened(&out, &mut h)
                .iter()
                .filter(|r| matches!(r, Relayed::Deliver { from, .. } if *from == quiet.slot))
                .count();
        }
    }
    (welcomed, quiet_got)
}

#[test]
fn member_flood_cannot_starve_handshakes_or_other_members() {
    let (welcomed, quiet) = queue_flood(true);
    assert!(welcomed, "the newcomer completed HELLO and JOIN");
    assert!(quiet >= 90, "{quiet}/100 of the quiet member's packets got through");
    // The same traffic through fast-first lanes by membership alone starves both.
    let (welcomed, quiet) = queue_flood(false);
    assert!(!welcomed && quiet < 50, "unfair lanes: welcomed {welcomed}, quiet {quiet}");
}

// ---------------------------------------------------------------------------------------------
// Real sockets.

/// Two clients join a relay on loopback and exchange one packet each way; returns the ports
/// used (the relay's and the clients').
async fn loopback_session(log_every: Duration) -> Vec<u16> {
    use skypc_server::relay::serve::{ServeOpts, Shed, serve};
    use tokio::net::UdpSocket;

    async fn recv(s: &UdpSocket, want: u8) -> Vec<u8> {
        let mut buf = [0u8; 2048];
        loop {
            let (n, _) = tokio::time::timeout(Duration::from_secs(5), s.recv_from(&mut buf)).await.expect("answer").unwrap();
            if buf[1] == want {
                return buf[..n].to_vec();
            }
        }
    }
    async fn join(s: &UdpSocket, server: SocketAddr, key: &SigningKey, t: &Ticket) -> (ConnId, [u8; 32], Inbound) {
        s.send_to(&client::hello(), server).await.unwrap();
        let c: [u8; 16] = recv(s, ty::COOKIE).await[2..18].try_into().unwrap();
        let es = eph_of(key);
        let ep = x25519_public(&es);
        s.send_to(&client::join(&c, t, &pk(key), &ep, &sign_join(key, &c, t, &ep)), server).await.unwrap();
        let w = recv(s, ty::WELCOME).await;
        let sess = client::accept_welcome(&w, &c, t, &es, &ep).expect("confirmed WELCOME");
        (sess.conn, sess.up, sess.inbound)
    }

    let config = cfg();
    let finder = finder_for(&config);
    let (host, guest) = (sk(1), sk(2));
    let (_rid, ht, gts) = finder.room_with_tickets(&pk(&host), &[pk(&guest)], IpAddr::V4(Ipv4Addr::LOCALHOST), T0).unwrap();
    let relay = Relay::new(&config, &finder, T0);
    let sock = UdpSocket::bind("127.0.0.1:0").await.unwrap();
    let server = sock.local_addr().unwrap();
    let (stop_tx, stop_rx) = tokio::sync::watch::channel(false);
    let clock = Arc::new(TestClock::new(T0)) as Arc<dyn Clock>;
    let opts = ServeOpts { queue: 64, log_every, ..ServeOpts::from_config(&config) };
    let task = tokio::spawn(serve(sock, relay, clock, opts, Arc::new(Shed::default()), stop_rx));
    let hs = UdpSocket::bind("127.0.0.1:0").await.unwrap();
    let gs = UdpSocket::bind("127.0.0.1:0").await.unwrap();
    let (hc, hk, mut hrx) = join(&hs, server, &host, &ht).await;
    let (gc, gk, mut grx) = join(&gs, server, &guest, &gts[0].0).await;
    let p = hrx.open(&recv(&hs, ty::PEER).await);
    assert!(matches!(p, Some(Relayed::Peer { slot: 1, event: peer::JOINED, .. })), "{p:?}");
    hs.send_to(&client::data(&hk, &hc, 1, 1, b"hello guest"), server).await.unwrap();
    let d = grx.open(&recv(&gs, ty::DELIVER).await);
    assert_eq!(d, Some(Relayed::Deliver { from: 0, counter: 1, body: b"hello guest".to_vec() }));
    gs.send_to(&client::data(&gk, &gc, 1, 0, b"hello host"), server).await.unwrap();
    let d = hrx.open(&recv(&hs, ty::DELIVER).await);
    assert_eq!(d, Some(Relayed::Deliver { from: 1, counter: 1, body: b"hello host".to_vec() }));
    // Long enough for a few counter lines when the interval is short.
    tokio::time::sleep(log_every.min(Duration::from_millis(100)) * 3).await;
    stop_tx.send(true).unwrap();
    tokio::time::timeout(Duration::from_secs(5), task).await.unwrap().unwrap().unwrap();
    vec![server.port(), hs.local_addr().unwrap().port(), gs.local_addr().unwrap().port()]
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn relay_loopback_two_clients_exchange_packets() {
    let ports = loopback_session(Duration::from_secs(60)).await;
    assert_eq!(ports.len(), 3);
}
