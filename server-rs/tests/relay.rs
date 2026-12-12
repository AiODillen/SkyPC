//! The UDP relay as a state machine (TestClock time, no sockets), plus one loopback test with
//! real UDP sockets.
// Test helpers outside #[test] fns are not covered by clippy.toml's allow-*-in-tests.
#![allow(clippy::unwrap_used, clippy::indexing_slicing, clippy::expect_used, clippy::panic)]

use std::collections::HashSet;
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr};
use std::sync::Arc;
use std::time::Duration;

use ed25519_dalek::{Signer, SigningKey};
use skypc_server::auth::{MemoryKeys, NoBans};
use skypc_server::events::Hub;
use skypc_server::finder::{Finder, FinderError, RoomId, Ticket, key_hash};
use skypc_server::relay::room::UDP_OVERHEAD;
use skypc_server::relay::wire::{self, ConnId, client, gone, peer, ty};
use skypc_server::relay::{Out, Relay};
use skypc_server::{Clock, Config, TestClock};

const T0: u64 = 1_800_000_000_000;

fn cfg() -> Config {
    Config {
        relay_join_addr_per_s: 1000,
        relay_join_addr_burst: 1000,
        relay_join_global_per_s: 10_000,
        relay_join_global_burst: 10_000,
        relay_hello_per_s: 1_000_000,
        relay_hello_burst: 1_000_000,
        relay_egress_bytes_per_s: 1 << 30,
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

fn v4(a: u8, b: u8, port: u16) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(203, 0, a, b)), port)
}

struct Member {
    key: SigningKey,
    addr: SocketAddr,
    conn: ConnId,
    slot: u8,
    ctr: u64,
}

struct Env {
    relay: Relay,
    finder: Finder,
    config: Config,
    now: u64,
}

fn env_with(config: Config) -> Env {
    let clock = Arc::new(TestClock::new(T0));
    let hub = Arc::new(Hub::new(
        &config,
        clock.clone() as Arc<dyn Clock>,
        Arc::new(MemoryKeys::default()),
        Arc::new(NoBans),
    ));
    let finder = Finder::new(&config, hub, Arc::new(NoBans));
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

fn sign_join(key: &SigningKey, cookie: &[u8; 16], ticket: &[u8; 16]) -> [u8; 64] {
    key.sign(&wire::signed_bytes(ty::JOIN, cookie, ticket)).to_bytes()
}

fn kinds(out: &[Out]) -> Vec<(SocketAddr, u8)> {
    out.iter().map(|o| (o.dst, o.bytes[1])).collect()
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
        let sig = sign_join(key, &c, ticket);
        self.send(addr, &client::join(&c, ticket, &pk(key), &sig))
    }

    fn join(&mut self, key: SigningKey, addr: SocketAddr, ticket: &Ticket) -> Member {
        let out = self.join_raw(&key, addr, ticket);
        let w = out.iter().find(|o| o.dst == addr && o.bytes[1] == ty::WELCOME).unwrap_or_else(|| panic!("{out:?}"));
        assert_eq!(w.bytes.len(), wire::WELCOME_LEN);
        Member { key, addr, conn: w.bytes[2..18].try_into().unwrap(), slot: w.bytes[18], ctr: 0 }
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

    fn data(&mut self, m: &mut Member, to: u8, body: &[u8]) -> Vec<Out> {
        m.ctr += 1;
        let d = client::data(&m.conn, m.ctr, to, body);
        self.send(m.addr, &d)
    }

    fn keep(&mut self, m: &Member) -> Vec<Out> {
        self.send(m.addr, &client::keep(&m.conn))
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
    // HELLOs of every length (and dirty padding): only the exact, clean one is answered, smaller.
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
    let (_rid, h, gs) = e.room(10, 1, 5);
    let victim = v4(99, 99, 9999);
    let k = sk(500);
    let rnd = [0x5Au8; 16];
    let mut msgs: Vec<Vec<u8>> = vec![
        client::hello(),
        client::join(&rnd, &rnd, &pk(&k), &[1; 64]),
        client::rebind(&rnd, &h.conn, &pk(&h.key), &[1; 64]),
        client::data(&h.conn, 77, 0xFF, &[0xAB; 100]),
        client::data(&gs[0].conn, 77, 0, &[0xAB; 100]),
        client::keep(&h.conn),
        client::leave(&gs[0].conn),
        client::kick(&h.conn, 1),
        vec![wire::VERSION, ty::COOKIE],
        vec![wire::VERSION, ty::WELCOME, 0, 0],
    ];
    // An on-path attacker who saw a cookie for the victim: the answers to the victim stay
    // smaller than the requests too.
    let c = e.cookie(victim);
    msgs.push(client::join(&c, &rnd, &pk(&k), &sign_join(&k, &c, &rnd)));
    msgs.push(client::rebind(&c, &h.conn, &pk(&k), &[1; 64]));
    for (i, m) in msgs.iter().enumerate() {
        let out = e.send(victim, m);
        let to_victim: usize = out.iter().filter(|o| o.dst == victim).map(|o| o.bytes.len()).sum();
        assert!(to_victim <= m.len(), "message {i} (type {}): {to_victim} > {}", m[1], m.len());
        assert!(out.iter().all(|o| o.dst == victim), "message {i}: nothing goes to anyone else: {out:?}");
    }
    // The members' connections were not touched by any of it.
    assert_eq!(e.relay.conn_count(), 2);
}

#[test]
fn forged_address_flood_creates_no_state() {
    let mut e = env();
    let hello = client::hello();
    for i in 0..100_000u32 {
        let [a, b, c, d] = i.to_be_bytes();
        let src = SocketAddr::new(IpAddr::V4(Ipv4Addr::new(10, b, c, d)), 1024 + u16::from(a));
        let out = e.send(src, &hello);
        assert_eq!(out.len(), 1);
    }
    // JOINs with made-up cookies from forged addresses: dropped before any bucket or map.
    for i in 0..10_000u32 {
        let [_, b, c, d] = i.to_be_bytes();
        let src = SocketAddr::new(IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb8, u16::from(b), u16::from(c), 0, 0, 0, u16::from(d))), 5);
        let k = [d; 16];
        assert!(e.send(src, &client::join(&k, &k, &[d; 32], &[d; 64])).is_empty());
    }
    assert_eq!((e.relay.conn_count(), e.relay.room_count(), e.relay.join_tracked()), (0, 0, 0));
    assert_eq!(e.relay.stats().hello, 100_000);
    assert_eq!(e.relay.stats().bad_cookie, 10_000);
}

#[test]
fn unknown_cookie_is_dropped_silently() {
    let mut e = env();
    let host = sk(1);
    let (_, ht, _) = e.finder.room_with_tickets(&pk(&host), &[pk(&sk(2))], IpAddr::V4(Ipv4Addr::LOCALHOST), e.now).unwrap();
    let a = v4(2, 1, 1000);
    let bogus = [0x11u8; 16];
    let out = e.send(a, &client::join(&bogus, &ht, &pk(&host), &sign_join(&host, &bogus, &ht)));
    assert!(out.is_empty(), "no answer at all");
    assert_eq!(e.relay.stats().bad_cookie, 1);
    assert_eq!((e.relay.conn_count(), e.relay.join_tracked()), (0, 0));
    // The ticket was not spent: with a real cookie it works.
    let m = e.join(host, a, &ht);
    assert_eq!(m.slot, 0);
}

#[test]
fn cookie_bound_to_source_address_and_time() {
    let mut e = env();
    let host = sk(1);
    let (_, ht, _) = e.finder.room_with_tickets(&pk(&host), &[pk(&sk(2))], IpAddr::V4(Ipv4Addr::LOCALHOST), e.now).unwrap();
    let a = v4(2, 1, 1000);
    let c = e.cookie(a);
    let join = client::join(&c, &ht, &pk(&host), &sign_join(&host, &c, &ht));
    assert!(e.send(v4(2, 1, 1001), &join).is_empty(), "another port");
    assert!(e.send(v4(2, 2, 1000), &join).is_empty(), "another host");
    // Two windows later the cookie is dead.
    e.now += 120_000;
    assert!(e.send(a, &join).is_empty(), "expired");
    // Within one window and the next it lives: a fresh one, used 61 s later.
    let c = e.cookie(a);
    e.now += 61_000;
    let host = sk(3);
    let (_, ht, _) = e.finder.room_with_tickets(&pk(&host), &[pk(&sk(4))], IpAddr::V4(Ipv4Addr::LOCALHOST), e.now).unwrap();
    let join = client::join(&c, &ht, &pk(&host), &sign_join(&host, &c, &ht));
    let out = e.send(a, &join);
    assert_eq!(kinds(&out), vec![(a, ty::WELCOME)]);
}

#[test]
fn restart_invalidates_cookies_and_clients_rehandshake() {
    let mut e = env();
    let host = sk(1);
    let (_, ht, _) = e.finder.room_with_tickets(&pk(&host), &[pk(&sk(2))], IpAddr::V4(Ipv4Addr::LOCALHOST), e.now).unwrap();
    let a = v4(2, 1, 1000);
    let c = e.cookie(a);
    // The process restarts: new random cookie secrets.
    e.relay = Relay::new(&e.config, &e.finder, e.now);
    let join = client::join(&c, &ht, &pk(&host), &sign_join(&host, &c, &ht));
    assert!(e.send(a, &join).is_empty(), "the old cookie is refused silently");
    // The client says HELLO again and gets in.
    let m = e.join(host, a, &ht);
    assert_eq!(m.slot, 0);
}

// ---------------------------------------------------------------------------------------------
// Tickets and signatures.

#[test]
fn ticket_wrong_joiner_and_unknown_ticket_answer_identically() {
    let mut e = env();
    let (host, g, x) = (sk(1), sk(2), sk(3));
    let (_, _, gts) = e.finder.room_with_tickets(&pk(&host), &[pk(&g)], IpAddr::V4(Ipv4Addr::LOCALHOST), e.now).unwrap();
    let t = gts[0].0;
    let wrong_joiner = e.join_raw(&x, v4(3, 1, 1), &t);
    let unknown = e.join_raw(&x, v4(3, 1, 1), &[0x42; 16]);
    let bad_sig = {
        let c = e.cookie(v4(3, 1, 1));
        e.send(v4(3, 1, 1), &client::join(&c, &t, &pk(&g), &sign_join(&x, &c, &t)))
    };
    assert_eq!(wrong_joiner.len(), 1);
    assert_eq!(wrong_joiner[0].bytes, wire::refused());
    assert_eq!(wrong_joiner, unknown, "the same bytes to the same place");
    assert_eq!(wrong_joiner, bad_sig);
    // Neither spent the ticket.
    let m = e.join(g, v4(3, 2, 2), &t);
    assert_eq!(m.slot, 1);
}

#[test]
fn join_with_wrong_key_signature_rejected() {
    let mut e = env();
    let (host, g, x) = (sk(1), sk(2), sk(3));
    let (_, _, gts) = e.finder.room_with_tickets(&pk(&host), &[pk(&g)], IpAddr::V4(Ipv4Addr::LOCALHOST), e.now).unwrap();
    let t = gts[0].0;
    let a = v4(3, 1, 1);
    let c = e.cookie(a);
    // Signed by another key, claiming the ticket's key.
    let out = e.send(a, &client::join(&c, &t, &pk(&g), &sign_join(&x, &c, &t)));
    assert_eq!(kinds(&out), vec![(a, ty::REFUSED)]);
    // Signed by the right key over another cookie.
    let other = [9u8; 16];
    let out = e.send(a, &client::join(&c, &t, &pk(&g), &sign_join(&g, &other, &t)));
    assert_eq!(kinds(&out), vec![(a, ty::REFUSED)]);
    // Signed as a REBIND instead of a JOIN.
    let rb = g.sign(&wire::signed_bytes(ty::REBIND, &c, &t)).to_bytes();
    let out = e.send(a, &client::join(&c, &t, &pk(&g), &rb));
    assert_eq!(kinds(&out), vec![(a, ty::REFUSED)]);
    assert_eq!(e.relay.conn_count(), 0);
    assert_eq!(e.join(g, a, &t).slot, 1, "the ticket is still good");
}

#[test]
fn ticket_single_use() {
    let mut e = env();
    let (host, g) = (sk(1), sk(2));
    let (_, _, gts) = e.finder.room_with_tickets(&pk(&host), &[pk(&g)], IpAddr::V4(Ipv4Addr::LOCALHOST), e.now).unwrap();
    let t = gts[0].0;
    let _m = e.join(g.clone(), v4(3, 1, 1), &t);
    let again = e.join_raw(&g, v4(3, 1, 2), &t);
    assert_eq!(kinds(&again), vec![(v4(3, 1, 2), ty::REFUSED)]);
    assert_eq!(e.relay.conn_count(), 1);
}

#[test]
fn fifth_player_refused() {
    let mut e = env();
    let (rid, _h, gs) = e.room(10, 3, 5);
    assert_eq!(gs.iter().map(|g| g.slot).collect::<Vec<_>>(), vec![1, 2, 3]);
    assert_eq!(e.relay.conn_count(), 4);
    assert_eq!(e.finder.rooms().members(&rid).unwrap().len(), 4);
    // The finder makes no fifth ticket for a four-player room.
    let more = e.finder.room_with_tickets(&pk(&sk(10)), &[pk(&sk(20)), pk(&sk(21)), pk(&sk(22)), pk(&sk(23))], IpAddr::V4(Ipv4Addr::LOCALHOST), e.now);
    assert_eq!(more.err(), Some(FinderError::Full));
    // A fifth client with any ticket it can make up is refused and holds nothing.
    let out = e.join_raw(&sk(30), v4(5, 50, 1), &[0x99; 16]);
    assert_eq!(kinds(&out), vec![(v4(5, 50, 1), ty::REFUSED)]);
    assert_eq!(e.relay.conn_count(), 4);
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
    let d = &out[0].bytes;
    assert_eq!(&d[..3], &[wire::VERSION, ty::DELIVER, 0]);
    assert_eq!(u64::from_be_bytes(d[3..11].try_into().unwrap()), 1);
    assert_eq!(&d[11..], b"ciphertext-1", "forwarded untouched");
    // A guest reaches its own host only.
    let out = e.data(&mut g1[0], 0, b"to-host");
    assert_eq!(kinds(&out), vec![(h1.addr, ty::DELIVER)]);
    assert_eq!(out[0].bytes[2], 1, "from slot 1");
    // Guests cannot talk to each other or broadcast.
    assert!(e.data(&mut g1[0], 2, b"x").is_empty());
    assert!(e.data(&mut g1[0], wire::TO_ALL, b"x").is_empty());
    // Room 2's members never see room 1's traffic, and room 1's ids are useless from room 2.
    let out = e.data(&mut h2, wire::TO_ALL, b"ciphertext-2");
    assert!(out.iter().all(|o| g2.iter().any(|g| g.addr == o.dst)));
    let stolen = client::data(&h1.conn, 999, wire::TO_ALL, b"x");
    assert!(e.send(g2[0].addr, &stolen).is_empty());
    // To an empty or unknown slot: nothing.
    assert!(e.data(&mut h1, 3, b"x").is_empty());
}

#[test]
fn data_from_other_address_dropped() {
    let mut e = env();
    let (_rid, h, g) = e.room(10, 1, 1);
    let d = client::data(&g[0].conn, 1, 0, b"x");
    assert!(e.send(v4(1, 200, 41_000), &d).is_empty(), "another host");
    assert!(e.send(v4(1, 10, 41_001), &d).is_empty(), "another port");
    assert_eq!(e.relay.stats().wrong_addr, 2);
    let out = e.send(g[0].addr, &d);
    assert_eq!(kinds(&out), vec![(h.addr, ty::DELIVER)], "the counter was not spent by the forgeries");
}

#[test]
fn replayed_packet_dropped() {
    let mut e = env();
    let (_rid, mut h, g) = e.room(10, 1, 1);
    let p = client::data(&h.conn, 5, 1, b"once");
    assert_eq!(delivered_to(&e.send(h.addr, &p), g[0].addr), 1);
    assert!(e.send(h.addr, &p).is_empty(), "replay");
    assert_eq!(e.relay.stats().replayed, 1);
    // Older but within the window, once.
    let p3 = client::data(&h.conn, 3, 1, b"late");
    assert_eq!(delivered_to(&e.send(h.addr, &p3), g[0].addr), 1);
    assert!(e.send(h.addr, &p3).is_empty());
    // Far below the window.
    h.ctr = 5000;
    assert_eq!(delivered_to(&e.data(&mut h, 1, b"x"), g[0].addr), 1);
    assert!(e.send(h.addr, &client::data(&h.conn, 5001 - 1025, 1, b"old")).is_empty());
}

#[test]
fn address_change_requires_new_cookie() {
    let mut e = env();
    let (_rid, h, mut g) = e.room(10, 1, 1);
    let new = v4(1, 77, 50_000);
    let old = g[0].addr;
    // NAT rebinding: the old connection id from the new address is not accepted.
    assert!(e.send(new, &client::data(&g[0].conn, 1, 0, b"x")).is_empty());
    // REBIND with the old address's cookie: silent drop.
    let old_cookie = e.cookie(old);
    let sig = g[0].key.sign(&wire::signed_bytes(ty::REBIND, &old_cookie, &g[0].conn)).to_bytes();
    assert!(e.send(new, &client::rebind(&old_cookie, &g[0].conn, &pk(&g[0].key), &sig)).is_empty());
    // A fresh cookie but another key's signature: refused.
    let c = e.cookie(new);
    let x = sk(999);
    let bad = x.sign(&wire::signed_bytes(ty::REBIND, &c, &g[0].conn)).to_bytes();
    let out = e.send(new, &client::rebind(&c, &g[0].conn, &pk(&x), &bad));
    assert_eq!(kinds(&out), vec![(new, ty::REFUSED)]);
    // Fresh cookie and the member's signature: moved.
    let sig = g[0].key.sign(&wire::signed_bytes(ty::REBIND, &c, &g[0].conn)).to_bytes();
    let out = e.send(new, &client::rebind(&c, &g[0].conn, &pk(&g[0].key), &sig));
    assert_eq!(kinds(&out), vec![(new, ty::WELCOME)]);
    assert_eq!(&out[0].bytes[2..18], &g[0].conn);
    g[0].addr = new;
    assert_eq!(kinds(&e.data(&mut g[0], 0, b"y")), vec![(h.addr, ty::DELIVER)]);
    assert!(e.send(old, &client::data(&g[0].conn, 100, 0, b"z")).is_empty(), "the old address is out");
    let mut h = h;
    assert_eq!(delivered_to(&e.data(&mut h, 1, b"w"), new), 1);
}

// ---------------------------------------------------------------------------------------------
// Budgets.

/// Host to one guest, 1000-byte bodies, as fast as possible at one instant: how many pass.
fn burst_count(e: &mut Env, h: &mut Member, to: u8, n: usize) -> usize {
    (0..n).filter(|_| !e.data(h, to, &[0u8; 1000]).is_empty()).count()
}

const PKT_COST: usize = wire::DELIVER_HDR + 1000 + UDP_OVERHEAD;

#[test]
fn room_rate_limit_32kib_sustained_512kib_burst() {
    let mut e = env();
    let (_rid, mut h, _g) = e.room(10, 1, 1);
    // At once: one second of the bucket plus the 512 KiB reserve.
    let first = burst_count(&mut e, &mut h, 1, 2000);
    let expect = (32 * 1024) / PKT_COST + (512 * 1024) / PKT_COST;
    assert!(first.abs_diff(expect) <= 1, "{first} vs {expect}");
    // Then 32 KiB/s: 10 s of trying 100 packets per 100 ms.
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
    let (_rid, mut h, _g) = e.room(10, 1, 1);
    // A 400 KiB save goes through in one go.
    let save = 400 * 1024 / 1000;
    assert_eq!(burst_count(&mut e, &mut h, 1, save), save);
    // The reserve is one-time: an hour of quiet refills the bucket (1 s worth) but not the reserve.
    for _ in 0..3600 / 25 {
        let _ = e.keep(&h);
        e.now += 25_000;
    }
    let again = burst_count(&mut e, &mut h, 1, save);
    let from_bucket = 32 * 1024 / PKT_COST;
    let reserve_left = 512 * 1024 - (save - from_bucket) * PKT_COST;
    let left = from_bucket + reserve_left / PKT_COST;
    assert!(again < save / 2, "the reserve did not come back: {again}");
    assert!(again.abs_diff(left) <= 1, "{again} vs {left}");
}

#[test]
fn fan_out_counts_against_budget() {
    let mut e = env();
    let (_rid, mut h, gs) = e.room(10, 3, 1);
    let all = burst_count(&mut e, &mut h, wire::TO_ALL, 2000);
    let budget = 32 * 1024 + 512 * 1024;
    let expect = budget / (3 * PKT_COST);
    assert!(all.abs_diff(expect) <= 1, "{all} vs {expect}: three recipients cost three times");
    assert_eq!(e.relay.stats().over_budget, u64::try_from(2000 - all).unwrap());
    let _ = gs;
}

// ---------------------------------------------------------------------------------------------
// Membership.

#[test]
fn kick_removes_member_and_blocks_rejoin() {
    let mut e = env();
    let (rid, mut h, mut gs) = e.room(10, 2, 1);
    // A guest cannot kick.
    let g2 = gs.pop().unwrap();
    assert!(e.send(g2.addr, &client::kick(&g2.conn, 1)).is_empty());
    let mut g1 = gs.pop().unwrap();
    let out = e.send(h.addr, &client::kick(&h.conn, 1));
    assert!(out.contains(&Out { dst: g1.addr, bytes: wire::gone(gone::KICKED) }), "{out:?}");
    assert!(out.contains(&Out { dst: g2.addr, bytes: wire::peer(1, peer::KICKED, &key_hash(&pk(&g1.key))) }));
    assert!(e.data(&mut g1, 0, b"x").is_empty(), "cannot send");
    assert_eq!(delivered_to(&e.data(&mut h, wire::TO_ALL, b"y"), g1.addr), 0, "cannot receive");
    assert!(e.finder.rooms().is_blocked(&rid, &key_hash(&pk(&g1.key))));
    assert!(!e.finder.rooms().members(&rid).unwrap().iter().any(|(s, _)| *s == 1));
    // Kicking the host's own slot or an empty one does nothing.
    assert!(e.send(h.addr, &client::kick(&h.conn, 0)).is_empty());
    assert!(e.send(h.addr, &client::kick(&h.conn, 3)).is_empty());
    assert_eq!(e.relay.conn_count(), 2);
}

#[test]
fn kicked_member_stops_receiving_and_cannot_send() {
    let mut e = env();
    let (_rid, mut h, mut gs) = e.room(10, 2, 1);
    // The host blocks guest 1 (HTTP side); the relay hears it within a second.
    e.finder.on_block(&pk(&h.key), &pk(&gs[0].key), e.now);
    let out = e.advance(1000);
    assert!(out.contains(&Out { dst: gs[0].addr, bytes: wire::gone(gone::KICKED) }), "{out:?}");
    assert!(out.contains(&Out { dst: gs[1].addr, bytes: wire::peer(1, peer::KICKED, &key_hash(&pk(&gs[0].key))) }));
    let out = e.data(&mut h, wire::TO_ALL, b"z");
    assert_eq!(delivered_to(&out, gs[0].addr), 0);
    assert_eq!(delivered_to(&out, gs[1].addr), 1);
    assert!(e.data(&mut gs[0], 0, b"x").is_empty());
    assert_eq!(e.relay.stats().kicked, 1);
}

#[test]
fn closed_room_stops_relaying_immediately() {
    let mut e = env();
    let (rid, mut h, gs) = e.room(10, 2, 1);
    assert_eq!(delivered_to(&e.data(&mut h, wire::TO_ALL, b"a"), gs[0].addr), 1);
    e.finder.rooms().close(&rid);
    // The very next packet, in the same millisecond: no forwarding, everyone is told.
    let out = e.data(&mut h, wire::TO_ALL, b"b");
    assert!(out.iter().all(|o| o.bytes == wire::gone(gone::CLOSED)), "{out:?}");
    assert_eq!(out.len(), 3);
    assert_eq!((e.relay.conn_count(), e.relay.room_count()), (0, 0));
}

#[test]
fn host_leave_closes_room_and_guest_leave_frees_slot() {
    let mut e = env();
    let (rid, h, mut gs) = e.room(10, 2, 1);
    let g2 = gs.pop().unwrap();
    let out = e.send(g2.addr, &client::leave(&g2.conn));
    assert!(out.contains(&Out { dst: g2.addr, bytes: wire::gone(gone::LEFT) }));
    assert_eq!(e.finder.rooms().members(&rid).unwrap().len(), 2);
    let out = e.send(h.addr, &client::leave(&h.conn));
    assert!(out.contains(&Out { dst: gs[0].addr, bytes: wire::gone(gone::CLOSED) }), "{out:?}");
    assert!(e.finder.rooms().members(&rid).is_none(), "the finder's room is gone");
    assert_eq!(e.relay.conn_count(), 0);
}

#[test]
fn idle_member_removed_after_30s() {
    let mut e = env();
    let (rid, h, gs) = e.room(10, 1, 1);
    // The host keeps alive; the guest goes quiet.
    let mut out = Vec::new();
    for _ in 0..29 {
        out.extend(e.advance(1000));
        assert_eq!(kinds(&e.keep(&h)), vec![(h.addr, ty::KEEP_ACK)]);
    }
    assert!(out.is_empty(), "{out:?}");
    assert_eq!(e.relay.conn_count(), 2);
    let out = e.advance(1000);
    assert!(out.contains(&Out { dst: gs[0].addr, bytes: wire::gone(gone::IDLE) }), "{out:?}");
    assert!(out.contains(&Out { dst: h.addr, bytes: wire::peer(1, peer::IDLE, &key_hash(&pk(&gs[0].key))) }));
    assert_eq!(e.relay.conn_count(), 1);
    assert_eq!(e.finder.rooms().members(&rid).unwrap().len(), 1, "the finder released the slot");
}

#[test]
fn idle_member_dropped_after_30s() {
    let mut e = env();
    let (rid, _h, gs) = e.room(10, 1, 1);
    // Everybody goes quiet: at 30 s the host is idle too, which closes the room.
    let out = e.advance(29_000);
    assert!(out.is_empty());
    let out = e.advance(1000);
    assert!(out.contains(&Out { dst: gs[0].addr, bytes: wire::gone(gone::IDLE) }) || out.contains(&Out { dst: gs[0].addr, bytes: wire::gone(gone::CLOSED) }));
    assert_eq!((e.relay.conn_count(), e.relay.room_count()), (0, 0));
    assert!(e.finder.rooms().members(&rid).is_none(), "the host's idle leave closed the finder's room");
}

// ---------------------------------------------------------------------------------------------
// Bounds, privacy, robustness.

#[test]
fn relay_state_bounded_under_address_flood() {
    let config = Config { relay_join_addrs_tracked: 1000, relay_join_global_per_s: 1, relay_join_global_burst: 20, ..cfg() };
    let mut e = env_with(config);
    let k = sk(1);
    for i in 0..20_000u32 {
        let [_, b, c, d] = i.to_be_bytes();
        let src = SocketAddr::new(IpAddr::V4(Ipv4Addr::new(100, b, c, d)), 7000);
        let cookie = e.cookie(src);
        let t = [d; 16];
        let out = e.send(src, &client::join(&cookie, &t, &pk(&k), &[7; 64]));
        assert!(out.iter().all(|o| o.dst == src && o.bytes == wire::refused()));
        assert!(e.relay.join_tracked() <= 1000);
    }
    assert_eq!((e.relay.conn_count(), e.relay.room_count()), (0, 0));
    assert!(e.relay.join_tracked() <= 1000);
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

/// A full session (join, data, keep, kick, rebind, idle, leave) with recognisable addresses;
/// every non-DELIVER message and the stats checked for address bytes and text.
fn address_scan(e: &mut Env) {
    let mut all = Vec::new();
    let (rid, mut h, mut gs) = e.room(10, 3, 171);
    let _ = rid;
    let mut addrs: Vec<SocketAddr> = gs.iter().map(|g| g.addr).collect();
    addrs.push(h.addr);
    all.extend(e.data(&mut h, wire::TO_ALL, b"x"));
    all.extend(e.data(&mut gs[0], 0, b"y"));
    all.extend(e.keep(&h));
    all.extend(e.send(h.addr, &client::kick(&h.conn, 3)));
    let new = SocketAddr::new(IpAddr::V6("2001:db8:abcd:1234::99".parse().unwrap()), 55_555);
    addrs.push(new);
    let c = e.cookie(new);
    let sig = gs[1].key.sign(&wire::signed_bytes(ty::REBIND, &c, &gs[1].conn)).to_bytes();
    all.extend(e.send(new, &client::rebind(&c, &gs[1].conn, &pk(&gs[1].key), &sig)));
    gs[1].addr = new;
    all.extend(e.send(gs[0].addr, &client::leave(&gs[0].conn)));
    all.extend(e.advance(31_000));
    assert!(all.iter().any(|o| o.bytes[1] == ty::PEER) && all.iter().any(|o| o.bytes[1] == ty::GONE));
    for o in all.iter().filter(|o| o.bytes[1] != ty::DELIVER) {
        for a in &addrs {
            assert!(!contains(&o.bytes, &ip_bytes(a)), "{:?} carries an address", o.bytes);
        }
        // Every control message has its fixed size: no room for anything else.
        let want = match o.bytes[1] {
            ty::COOKIE => wire::COOKIE_LEN,
            ty::WELCOME => wire::WELCOME_LEN,
            ty::PEER => wire::PEER_LEN,
            ty::GONE => 3,
            ty::REFUSED | ty::KEEP_ACK => 2,
            t => panic!("unexpected type {t}"),
        };
        assert_eq!(o.bytes.len(), want);
    }
    let logs = format!("{}\n{:?}", e.relay.stats(), e.relay.stats());
    for a in &addrs {
        assert!(!logs.contains(&a.ip().to_string()), "{logs}");
        assert!(!logs.contains(&a.to_string()));
    }
    assert!(logs.contains("forwarded="));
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
    // The shed counter of the socket runner is a number only.
    let shed = skypc_server::relay::serve::Shed::default();
    assert_eq!(format!("{shed:?}"), "Shed(0)");
}

#[test]
fn oversized_and_truncated_datagrams_dropped() {
    let mut e = env();
    let (_rid, h, g) = e.room(10, 1, 1);
    let c = e.cookie(v4(9, 9, 9));
    let msgs = [
        client::hello(),
        client::join(&c, &[1; 16], &[2; 32], &[3; 64]),
        client::rebind(&c, &g[0].conn, &[2; 32], &[3; 64]),
        client::data(&h.conn, 1, 1, b"abc"),
        client::keep(&h.conn),
        client::leave(&g[0].conn),
        client::kick(&h.conn, 1),
    ];
    let before = e.relay.stats().malformed;
    let mut dropped = 0u64;
    for m in &msgs {
        for cut in 0..m.len() {
            // DATA is variable length: only cuts inside its header are malformed.
            if m[1] == ty::DATA && cut >= wire::DATA_HDR {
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
    let huge = client::data(&h.conn, 2, 1, &[0u8; wire::MAX_BODY + 1]);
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
    let conns = [h.conn, g[0].conn, g[1].conn];
    let addrs = [h.addr, g[0].addr, g[1].addr, v4(8, 8, 8)];
    let mut r = Rng(0x9E37_79B9_7F4A_7C15);
    for i in 0..200_000u32 {
        let len = usize::try_from(r.next() % 1300).unwrap();
        let mut d: Vec<u8> = (0..len).map(|_| u8::try_from(r.next() & 0xFF).unwrap()).collect();
        // Most datagrams look plausible: right version, a real type, sometimes a real conn id.
        if len >= 2 && i % 4 != 0 {
            d[0] = wire::VERSION;
            d[1] = [1u8, 3, 6, 8, 10, 11, 15][usize::try_from(r.next() % 7).unwrap()];
        }
        if len >= 18 && i % 3 == 0 {
            d[2..18].copy_from_slice(&conns[usize::try_from(r.next() % 3).unwrap()]);
        }
        let _ = wire::parse(&d);
        let src = addrs[usize::try_from(r.next() % 4).unwrap()];
        let _ = e.send(src, &d);
        if i % 10_000 == 0 {
            let _ = e.advance(1000);
        }
    }
    // Fixed corpus: edge lengths of every type.
    for t in 0..=255u8 {
        for len in [0usize, 1, 2, 3, 17, 18, 19, 26, 27, 28, 63, 64, 65, 129, 130, 131, 1199, 1200, 1201] {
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

// ---------------------------------------------------------------------------------------------
// Real sockets.

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn relay_loopback_two_clients_exchange_packets() {
    use skypc_server::relay::serve::{Shed, serve};
    use tokio::net::UdpSocket;

    let config = cfg();
    let clock = Arc::new(TestClock::new(T0));
    let hub = Arc::new(Hub::new(&config, clock.clone() as Arc<dyn Clock>, Arc::new(MemoryKeys::default()), Arc::new(NoBans)));
    let finder = Finder::new(&config, hub, Arc::new(NoBans));
    let (host, guest) = (sk(1), sk(2));
    let (_rid, ht, gts) = finder.room_with_tickets(&pk(&host), &[pk(&guest)], IpAddr::V4(Ipv4Addr::LOCALHOST), T0).unwrap();
    let relay = Relay::new(&config, &finder, T0);
    let sock = UdpSocket::bind("127.0.0.1:0").await.unwrap();
    let server = sock.local_addr().unwrap();
    let (stop_tx, stop_rx) = tokio::sync::watch::channel(false);
    let task = tokio::spawn(serve(sock, relay, clock.clone() as Arc<dyn Clock>, 64, Arc::new(Shed::default()), stop_rx));

    async fn ask(s: &UdpSocket, server: SocketAddr, d: &[u8], want: u8) -> Vec<u8> {
        s.send_to(d, server).await.unwrap();
        recv(s, want).await
    }
    async fn recv(s: &UdpSocket, want: u8) -> Vec<u8> {
        let mut buf = [0u8; 2048];
        loop {
            let (n, _) = tokio::time::timeout(Duration::from_secs(5), s.recv_from(&mut buf)).await.expect("answer").unwrap();
            if buf[1] == want {
                return buf[..n].to_vec();
            }
        }
    }
    async fn join(s: &UdpSocket, server: SocketAddr, key: &SigningKey, t: &Ticket) -> ConnId {
        let c = ask(s, server, &client::hello(), ty::COOKIE).await;
        let c: [u8; 16] = c[2..18].try_into().unwrap();
        let w = ask(s, server, &client::join(&c, t, &pk(key), &sign_join(key, &c, t)), ty::WELCOME).await;
        w[2..18].try_into().unwrap()
    }

    let hs = UdpSocket::bind("127.0.0.1:0").await.unwrap();
    let gs = UdpSocket::bind("127.0.0.1:0").await.unwrap();
    let hc = join(&hs, server, &host, &ht).await;
    let gc = join(&gs, server, &guest, &gts[0].0).await;
    let p = recv(&hs, ty::PEER).await;
    assert_eq!((p[2], p[3]), (1, peer::JOINED));
    hs.send_to(&client::data(&hc, 1, 1, b"hello guest"), server).await.unwrap();
    let d = recv(&gs, ty::DELIVER).await;
    assert_eq!((d[2], &d[11..]), (0, &b"hello guest"[..]));
    gs.send_to(&client::data(&gc, 1, 0, b"hello host"), server).await.unwrap();
    let d = recv(&hs, ty::DELIVER).await;
    assert_eq!((d[2], &d[11..]), (1, &b"hello host"[..]));
    stop_tx.send(true).unwrap();
    tokio::time::timeout(Duration::from_secs(5), task).await.unwrap().unwrap().unwrap();
}
