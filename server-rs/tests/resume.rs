//! Resume credentials and the relay drain, on the relay state machine (TestClock time, no
//! sockets). A "restart" is a new finder and a new relay with the same resume secret.
// Test helpers outside #[test] fns are not covered by clippy.toml's allow-*-in-tests.
#![allow(clippy::unwrap_used, clippy::indexing_slicing, clippy::expect_used, clippy::panic)]

use std::collections::{HashMap, HashSet};
use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::sync::{Arc, Mutex};

use ed25519_dalek::{Signer, SigningKey};
use skypc_server::auth::{BanCheck, MemoryKeys};
use skypc_server::events::Hub;
use skypc_server::finder::{Finder, RoomId, Ticket, key_hash};
use skypc_server::relay::credential::{BlocksFuture, CRED_LEN, Credential, ROSTER_LEN, ResumeCheck, roster, roster_entries};
use skypc_server::relay::session::x25519_public;
use skypc_server::relay::wire::client::{Inbound, Relayed};
use skypc_server::relay::wire::{self, ConnId, client, gone, peer, ty};
use skypc_server::relay::{Out, Relay};
use skypc_server::{Clock, Config, TestClock};

const T0: u64 = 1_800_000_000_000;
const SECRET: [u8; 32] = [0x5e; 32];
const TTL: u64 = 600_000;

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
        ..Config::default()
    }
}

fn sk(seed: u16) -> SigningKey {
    let mut s = [0u8; 32];
    s[..2].copy_from_slice(&seed.to_be_bytes());
    s[31] = 0x33;
    SigningKey::from_bytes(&s)
}

fn pk(k: &SigningKey) -> [u8; 32] {
    k.verifying_key().to_bytes()
}

fn v4(a: u8, b: u8, port: u16) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(203, 0, a, b)), port)
}

/// Accounts, bans and blocks as the store would answer them.
#[derive(Default)]
struct Check {
    accounts: Mutex<HashMap<[u8; 32], u64>>,
    banned: Mutex<HashSet<[u8; 32]>>,
    blocks: Mutex<HashMap<[u8; 32], HashSet<[u8; 32]>>>,
}

impl Check {
    fn register(&self, k: &SigningKey) {
        self.accounts.lock().unwrap().insert(pk(k), 0);
    }

    fn block(&self, a: &SigningKey, b: &SigningKey) {
        let mut g = self.blocks.lock().unwrap();
        g.entry(pk(a)).or_default().insert(pk(b));
        g.entry(pk(b)).or_default().insert(pk(a));
    }

    fn blocks_of(&self, key: &[u8; 32]) -> HashSet<[u8; 32]> {
        self.blocks.lock().unwrap().get(key).cloned().unwrap_or_default()
    }
}

impl BanCheck for Check {
    fn banned(&self, key: &[u8; 32]) -> bool {
        self.banned.lock().unwrap().contains(key)
    }
}

impl ResumeCheck for Check {
    fn account(&self, key: &[u8; 32], _now: u64) -> Option<bool> {
        (self.accounts.lock().unwrap().contains_key(key) && !self.banned(key)).then_some(true)
    }

    fn blocks(&self, key: [u8; 32]) -> BlocksFuture {
        let b = self.blocks_of(&key);
        Box::pin(std::future::ready(Some(b)))
    }
}

struct Member {
    key: SigningKey,
    addr: SocketAddr,
    conn: ConnId,
    slot: u8,
    up: [u8; 32],
    ctr: u64,
    rx: Inbound,
    /// The newest credential and roster.
    cred: Option<([u8; CRED_LEN], [u8; ROSTER_LEN])>,
}

impl Member {
    /// Open what `out` has for this member; keep the newest credential.
    fn take(&mut self, out: &[Out]) -> Vec<Relayed> {
        let got: Vec<Relayed> = out.iter().filter(|o| o.dst == self.addr).filter_map(|o| self.rx.open(&o.bytes)).collect();
        for r in &got {
            if let Relayed::Credential { cred, roster } = r {
                self.cred = Some((*cred, *roster));
            }
        }
        got
    }
}

struct Env {
    relay: Relay,
    finder: Finder,
    check: Arc<Check>,
    config: Config,
    now: u64,
}

fn boot(config: &Config, check: &Arc<Check>, now: u64, secret: [u8; 32]) -> (Finder, Relay) {
    let clock = Arc::new(TestClock::new(now));
    let hub = Arc::new(Hub::new(config, clock as Arc<dyn Clock>, Arc::new(MemoryKeys::default()), check.clone()));
    let finder = Finder::new(config, hub, check.clone());
    let mut relay = Relay::new(config, &finder, now);
    relay.enable_resume(secret, TTL, check.clone());
    (finder, relay)
}

fn env_with(config: Config) -> Env {
    let check = Arc::new(Check::default());
    let (finder, relay) = boot(&config, &check, T0, SECRET);
    Env { relay, finder, check, config, now: T0 }
}

fn env() -> Env {
    env_with(cfg())
}

fn kinds(out: &[Out]) -> Vec<u8> {
    out.iter().map(|o| o.bytes[1]).collect()
}

fn refused(out: &[Out]) -> bool {
    out.len() == 1 && out[0].bytes == wire::refused()
}

impl Env {
    fn send(&mut self, from: SocketAddr, d: &[u8]) -> Vec<Out> {
        let mut out = Vec::new();
        self.relay.handle(self.now, from, d, &mut out);
        out
    }

    fn cookie(&mut self, addr: SocketAddr) -> [u8; 16] {
        let o = self.send(addr, &client::hello());
        assert_eq!(o.len(), 1);
        o[0].bytes[2..18].try_into().unwrap()
    }

    fn join(&mut self, key: SigningKey, addr: SocketAddr, ticket: &Ticket) -> Member {
        let c = self.cookie(addr);
        let es = [key.to_bytes()[0] ^ 0x5A; 32];
        let ep = x25519_public(&es);
        let sig = key.sign(&wire::join_signed_bytes(&c, ticket, &ep)).to_bytes();
        let out = self.send(addr, &client::join(&c, ticket, &pk(&key), &ep, &sig));
        let w = out.iter().find(|o| o.dst == addr && o.bytes[1] == ty::WELCOME).unwrap_or_else(|| panic!("{out:?}"));
        let s = client::accept_welcome(&w.bytes, &c, ticket, &es, &ep).unwrap();
        Member { key, addr, conn: s.conn, slot: s.slot, up: s.up, ctr: 0, rx: s.inbound, cred: None }
    }

    /// Host `seed` and `guests` guests, joined from 203.0.`net`.x; every member then sends one
    /// KEEP and so holds a credential.
    fn room(&mut self, seed: u16, guests: usize, net: u8) -> (RoomId, Member, Vec<Member>) {
        let host = sk(seed);
        let gks: Vec<SigningKey> = (1..=guests).map(|i| sk(seed + u16::try_from(i).unwrap())).collect();
        self.check.register(&host);
        gks.iter().for_each(|g| self.check.register(g));
        let gpk: Vec<[u8; 32]> = gks.iter().map(pk).collect();
        let ip = IpAddr::V4(Ipv4Addr::new(203, 0, net, 1));
        let (rid, ht, gts) = self.finder.room_with_tickets(&pk(&host), &gpk, ip, self.now).unwrap();
        let mut h = self.join(host, v4(net, 1, 40_000), &ht);
        let mut gs = Vec::new();
        for (i, (k, (t, _))) in gks.into_iter().zip(gts).enumerate() {
            gs.push(self.join(k, v4(net, 10 + u8::try_from(i).unwrap(), 41_000), &t));
        }
        self.keep(&mut h);
        for g in &mut gs {
            self.keep(g);
        }
        assert!(h.cred.is_some() && gs.iter().all(|g| g.cred.is_some()));
        (rid, h, gs)
    }

    fn msg(&mut self, m: &mut Member, t: u8, fields: &[u8], body: &[u8]) -> Vec<Out> {
        m.ctr += 1;
        let d = client::member(&m.up, t, &m.conn, m.ctr, fields, body);
        let out = self.send(m.addr, &d);
        m.take(&out);
        out
    }

    fn keep(&mut self, m: &mut Member) -> Vec<Out> {
        self.msg(m, ty::KEEP, &[], &[])
    }

    /// The process restarts: new finder and relay, the same secret (or `secret`).
    fn restart_with(&mut self, secret: [u8; 32]) {
        let (finder, relay) = boot(&self.config, &self.check, self.now, secret);
        self.finder = finder;
        self.relay = relay;
    }

    fn restart(&mut self) {
        self.restart_with(SECRET);
    }

    /// HELLO and RESUME as `key` from `addr` with `cred` and `roster`; a host's block lookup is
    /// answered at once. The relay's answers, and the client session if WELCOME came.
    fn resume_raw(
        &mut self,
        key: &SigningKey,
        addr: SocketAddr,
        cred: &[u8; CRED_LEN],
        ros: &[u8; ROSTER_LEN],
    ) -> (Vec<Out>, Option<client::Session>) {
        let c = self.cookie(addr);
        let es = [key.to_bytes()[1] ^ 0x3C; 32];
        let ep = x25519_public(&es);
        let sig = key.sign(&wire::resume_signed_bytes(&c, cred, &ep, ros)).to_bytes();
        let mut out = self.send(addr, &client::resume(&c, cred, &pk(key), &ep, &sig, ros));
        for job in self.relay.take_resume_jobs() {
            let b = self.check.blocks_of(&job.host);
            self.relay.finish_resume(self.now, job, Some(b), &mut out);
        }
        let w = out.iter().find(|o| o.dst == addr && o.bytes[1] == ty::WELCOME);
        let s = w.and_then(|w| client::accept_welcome(&w.bytes, &c, &client::resume_ticket(cred), &es, &ep));
        (out, s)
    }

    /// Resume member `m` (moving it to its new session); panics on a refusal.
    fn resume(&mut self, m: &mut Member) -> Vec<Out> {
        let (cred, ros) = m.cred.unwrap();
        let key = m.key.clone();
        let (out, s) = self.resume_raw(&key, m.addr, &cred, &ros);
        let s = s.unwrap_or_else(|| panic!("resume refused: {:?}", kinds(&out)));
        assert_eq!(s.slot, m.slot, "same slot");
        (m.conn, m.up, m.rx, m.ctr) = (s.conn, s.up, s.inbound, 0);
        m.take(&out);
        out
    }

    fn resume_refused(&mut self, key: &SigningKey, addr: SocketAddr, cred: &[u8; CRED_LEN], ros: &[u8; ROSTER_LEN]) -> bool {
        let (out, s) = self.resume_raw(key, addr, cred, ros);
        s.is_none() && refused(&out)
    }
}

#[test]
fn room_survives_restart_via_credentials() {
    let mut e = env();
    let (rid, mut h, mut gs) = e.room(10, 2, 1);
    let out = e.msg(&mut h, ty::DATA, &[wire::TO_ALL], b"ct-before");
    assert_eq!(gs[0].take(&out), vec![Relayed::Deliver { from: 0, counter: 2, body: b"ct-before".to_vec() }]);
    e.now += 5_000;
    e.restart();
    assert_eq!((e.relay.room_count(), e.finder.rooms().len()), (0, 0), "nothing survived in memory");
    // The host first: the room is made again with the same id and the guests' slots kept.
    e.resume(&mut h);
    assert_eq!(e.finder.rooms().members(&rid).unwrap(), vec![(0, key_hash(&pk(&h.key)))]);
    let o1 = e.resume(&mut gs[0]);
    assert!(h.take(&o1).contains(&Relayed::Peer { slot: 1, event: peer::JOINED, key_hash: key_hash(&pk(&gs[0].key)) }));
    e.resume(&mut gs[1]);
    let out = e.msg(&mut h, ty::DATA, &[wire::TO_ALL], b"ct-after");
    for g in &mut gs {
        assert!(g.take(&out).contains(&Relayed::Deliver { from: 0, counter: 1, body: b"ct-after".to_vec() }));
    }
    let out = e.msg(&mut gs[1], ty::DATA, &[0], b"ct-up");
    assert!(h.take(&out).contains(&Relayed::Deliver { from: 2, counter: 1, body: b"ct-up".to_vec() }));
    assert_eq!(e.relay.stats().resumed, 3);
}

#[test]
fn resume_credential_forged_is_refused() {
    let mut e = env();
    let (rid, h, gs) = e.room(20, 1, 2);
    let (hc, hr) = h.cred.unwrap();
    let (gc, gr) = gs[0].cred.unwrap();
    e.now += 1_000;
    e.restart();
    // A guest's credential alone never makes a room.
    assert!(e.resume_refused(&gs[0].key, gs[0].addr, &gc, &gr));
    assert_eq!(e.finder.rooms().len(), 0);
    // Each altered byte of the host's credential is refused.
    for i in [0, 1, 2, 9, 15, 20, 40, 47] {
        let mut f = hc;
        f[i] ^= 1;
        assert!(e.resume_refused(&h.key, h.addr, &f, &hr), "byte {i}");
    }
    // The guest's credential with the slot turned into the host's.
    let mut f = gc;
    f[1] = 0;
    assert!(e.resume_refused(&gs[0].key, gs[0].addr, &f, &gr));
    // A roster with an extra guest the host never had.
    let mut more = roster_entries(&hr).unwrap();
    more.push((2, key_hash(&pk(&sk(999)))));
    assert!(e.resume_refused(&h.key, h.addr, &hc, &roster(&more).unwrap()));
    // A valid credential presented by another key (it signs RESUME with its own key).
    let thief = sk(998);
    e.check.register(&thief);
    assert!(e.resume_refused(&thief, v4(9, 9, 1), &hc, &hr));
    // A credential minted with another secret.
    let other = Credential::mint(&[1; 32], &rid, 0, 3, &key_hash(&pk(&h.key)), &hr, e.now + 60_000);
    assert!(e.resume_refused(&h.key, h.addr, &other, &hr));
    assert_eq!(e.finder.rooms().len(), 0, "no refusal made a room");
    // A new secret (revocation) voids every old credential.
    e.restart_with([0x11; 32]);
    assert!(e.resume_refused(&h.key, h.addr, &hc, &hr));
    e.restart();
    let (out, s) = e.resume_raw(&h.key, h.addr, &hc, &hr);
    assert!(s.is_some(), "{:?}", kinds(&out));
}

#[test]
fn resume_credential_expires() {
    let mut e = env();
    let (_rid, h, _gs) = e.room(30, 1, 3);
    let (hc, hr) = h.cred.unwrap();
    e.now += TTL;
    e.restart();
    assert!(e.resume_refused(&h.key, h.addr, &hc, &hr), "expired at the TTL");
    // One from the far future (minted with a longer TTL than the relay allows) is refused too.
    let far = Credential::mint(&SECRET, &[7; 16], 0, 3, &key_hash(&pk(&h.key)), &hr, e.now + TTL + 1);
    assert!(e.resume_refused(&h.key, h.addr, &far, &hr));
}

#[test]
fn expired_credential_rejected() {
    // Long idle and room lifetimes: this test jumps minutes ahead between two packets.
    let mut e = env_with(Config { relay_idle_s: 100_000, room_ttl_s: 100_000, ..cfg() });
    let (_rid, mut h, _gs) = e.room(35, 1, 4);
    let (hc, hr) = h.cred.unwrap();
    // A connected member's credential is refreshed: the old one still dies at its own expiry.
    e.now += TTL / 2;
    let mut out = Vec::new();
    e.relay.tick(e.now, &mut out);
    e.keep(&mut h);
    let (nc, _) = h.cred.unwrap();
    assert_ne!(nc, hc, "refreshed after half the TTL");
    e.now += TTL / 2;
    e.restart();
    assert!(e.resume_refused(&h.key, h.addr, &hc, &hr));
    e.resume(&mut h);
}

#[test]
fn resume_does_not_unblock_or_unban() {
    // A guest the host kicked is not in the host's newer credential.
    let mut e = env();
    let (_rid, mut h, mut gs) = e.room(40, 2, 5);
    let out = e.msg(&mut h, ty::KICK, &[1], &[]);
    assert!(gs[0].take(&out).contains(&Relayed::Gone(gone::KICKED)));
    e.keep(&mut h);
    let (_, fresh_roster) = h.cred.unwrap();
    assert_eq!(roster_entries(&fresh_roster).unwrap(), vec![(2, key_hash(&pk(&gs[1].key)))]);
    e.restart();
    e.resume(&mut h);
    let (kc, kr) = gs[0].cred.unwrap();
    let kicked = gs[0].key.clone();
    assert!(e.resume_refused(&kicked, gs[0].addr, &kc, &kr), "kicked guest");
    e.resume(&mut gs[1]);

    // A block in the store is re-checked even when the host resumes with an older roster.
    let mut e = env();
    let (_rid, h, gs) = e.room(50, 1, 6);
    e.check.block(&h.key, &gs[0].key);
    let (hc, hr) = h.cred.unwrap();
    e.restart();
    let (_, s) = e.resume_raw(&h.key, h.addr, &hc, &hr);
    assert!(s.is_some());
    let (gc, gr) = gs[0].cred.unwrap();
    assert!(e.resume_refused(&gs[0].key, gs[0].addr, &gc, &gr), "blocked guest");

    // Banned or deleted keys: refused, host and guest alike.
    let mut e = env();
    let (_rid, h, gs) = e.room(60, 1, 7);
    let (hc, hr) = h.cred.unwrap();
    let (gc, gr) = gs[0].cred.unwrap();
    e.restart();
    e.check.banned.lock().unwrap().insert(pk(&h.key));
    assert!(e.resume_refused(&h.key, h.addr, &hc, &hr), "banned host");
    e.check.banned.lock().unwrap().clear();
    e.check.accounts.lock().unwrap().remove(&pk(&h.key));
    assert!(e.resume_refused(&h.key, h.addr, &hc, &hr), "deleted host");
    e.check.register(&h.key);
    let (_, s) = e.resume_raw(&h.key, h.addr, &hc, &hr);
    assert!(s.is_some());
    e.check.banned.lock().unwrap().insert(pk(&gs[0].key));
    assert!(e.resume_refused(&gs[0].key, gs[0].addr, &gc, &gr), "banned guest");
    e.check.banned.lock().unwrap().clear();
    e.check.accounts.lock().unwrap().remove(&pk(&gs[0].key));
    assert!(e.resume_refused(&gs[0].key, gs[0].addr, &gc, &gr), "deleted guest");
}

#[test]
fn resume_reapplies_room_caps() {
    // Two hosts made their rooms from different addresses; after the restart both resume from
    // one address, which may hold one room.
    let mut e = env_with(Config { relay_rooms_per_addr: 1, ..cfg() });
    let (_r1, h1, _) = e.room(70, 1, 8);
    let (_r2, h2, _) = e.room(80, 1, 9);
    let (c1, r1) = h1.cred.unwrap();
    let (c2, r2) = h2.cred.unwrap();
    e.restart();
    let shared_ip = v4(200, 1, 5000);
    let (_, s) = e.resume_raw(&h1.key, shared_ip, &c1, &r1);
    assert!(s.is_some());
    assert!(e.resume_refused(&h2.key, SocketAddr::new(shared_ip.ip(), 5001), &c2, &r2), "per-address cap");
    // rooms_max holds as well.
    let mut e = env_with(Config { rooms_max: 1, ..cfg() });
    let (_r1, h1, _) = e.room(90, 1, 10);
    let (c1, r1) = h1.cred.unwrap();
    e.restart();
    let other = sk(95);
    e.check.register(&other);
    e.finder.room_with_tickets(&pk(&other), &[pk(&sk(96))], IpAddr::V4(Ipv4Addr::new(198, 51, 100, 1)), e.now).unwrap();
    assert!(e.resume_refused(&h1.key, h1.addr, &c1, &r1), "rooms_max");
}

#[test]
fn drain_refuses_new_rooms_but_keeps_existing() {
    let mut e = env();
    let (_rid, mut h, mut gs) = e.room(100, 1, 11);
    let mut out = Vec::new();
    e.relay.begin_drain(e.now, 20, &mut out);
    let got = h.take(&out);
    assert!(got.contains(&Relayed::Drain(20)), "{got:?}");
    assert!(got.iter().any(|r| matches!(r, Relayed::Credential { .. })), "a fresh credential for the resume");
    assert!(gs[0].take(&out).contains(&Relayed::Drain(20)));
    // New members: refused.
    let late = sk(150);
    let (_r, t, _) = e.finder.room_with_tickets(&pk(&late), &[pk(&sk(151))], IpAddr::V4(Ipv4Addr::new(203, 0, 12, 1)), e.now).unwrap();
    let c = e.cookie(v4(12, 1, 1));
    let ep = x25519_public(&[9; 32]);
    let sig = late.sign(&wire::join_signed_bytes(&c, &t, &ep)).to_bytes();
    assert!(refused(&e.send(v4(12, 1, 1), &client::join(&c, &t, &pk(&late), &ep, &sig))));
    let (hc, hr) = h.cred.unwrap();
    assert!(e.resume_refused(&h.key, v4(12, 2, 1), &hc, &hr), "no RESUME while draining");
    // Existing rooms keep relaying.
    let out = e.msg(&mut h, ty::DATA, &[1], b"ct");
    assert!(gs[0].take(&out).iter().any(|r| matches!(r, Relayed::Deliver { .. })));
    // The stop: GONE(restart) to everyone.
    let mut out = Vec::new();
    e.relay.stop(&mut out);
    assert!(h.take(&out).contains(&Relayed::Gone(gone::RESTART)));
    assert!(gs[0].take(&out).contains(&Relayed::Gone(gone::RESTART)));
    assert_eq!(e.relay.conn_count(), 0);
}

#[test]
fn credentials_bind_the_roster_and_follow_its_changes() {
    let mut e = env();
    let (_rid, mut h, mut gs) = e.room(110, 2, 13);
    let (_, r0) = h.cred.unwrap();
    let mut want: Vec<(u8, [u8; 32])> = gs.iter().map(|g| (g.slot, key_hash(&pk(&g.key)))).collect();
    want.sort_unstable();
    assert_eq!(roster_entries(&r0).unwrap(), want);
    assert_eq!(roster_entries(&gs[0].cred.unwrap().1).unwrap(), vec![], "a guest's binds no roster");
    // A guest leaves: the host's next answer carries the new roster.
    let out = e.msg(&mut gs[1], ty::LEAVE, &[], &[]);
    h.take(&out);
    let out = e.keep(&mut h);
    assert!(kinds(&out).contains(&ty::CREDENTIAL));
    assert_eq!(roster_entries(&h.cred.unwrap().1).unwrap(), vec![want[0]]);
    // No credential with every answer: only when due.
    let out = e.keep(&mut h);
    assert_eq!(kinds(&out), vec![ty::KEEP_ACK]);
}
