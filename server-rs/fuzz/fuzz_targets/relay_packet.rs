//! Arbitrary datagrams into the whole relay state machine (a room with two joined members):
//! no panic, no answer to an unproven address larger than its request, state within its caps.
//!
//! Input: byte 0 picks the source address (low 2 bits), whether to splice a real connection id
//! into bytes 2..18 (bit 2, which one: bit 3) and whether to re-MAC a member message with that
//! connection's real key (bit 4), so the paths behind the MAC are reached too; byte 1 advances
//! the clock by (its low 4 bits) 100 ms steps and ticks; the rest is the datagram. The world is built
//! again every [`RESET_EVERY`] inputs and whenever every member is gone.
#![no_main]

use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::sync::{Arc, Mutex};

use ed25519_dalek::{Signer, SigningKey};
use libfuzzer_sys::fuzz_target;
use skypc_server::auth::{MemoryKeys, NoBans};
use skypc_server::events::Hub;
use skypc_server::finder::Finder;
use skypc_server::relay::session::{Transcript, mac, mac_key, x25519, x25519_public};
use skypc_server::relay::wire::{self, ConnId, MAC_LEN, Packet, client, ty};
use skypc_server::relay::{Out, Relay};
use skypc_server::{Clock, Config, TestClock};

const RESET_EVERY: u32 = 50_000;

struct World {
    relay: Relay,
    _finder: Finder,
    now: u64,
    addrs: [SocketAddr; 4],
    conns: [(ConnId, [u8; 32]); 2],
    runs: u32,
}

fn addr(last: u8) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(192, 0, 2, last)), 40_000)
}

fn join(relay: &mut Relay, now: u64, key: &SigningKey, from: SocketAddr, ticket: &[u8; 16]) -> (ConnId, [u8; 32]) {
    let mut out = Vec::new();
    relay.handle(now, from, &client::hello(), &mut out);
    let cookie: [u8; 16] = out[0].bytes[2..18].try_into().unwrap();
    out.clear();
    let es = [key.to_bytes()[0] ^ 0x5A; 32];
    let ep = x25519_public(&es);
    let sig = key.sign(&wire::join_signed_bytes(&cookie, ticket, &ep)).to_bytes();
    relay.handle(now, from, &client::join(&cookie, ticket, &key.verifying_key().to_bytes(), &ep, &sig), &mut out);
    let w = &out.iter().find(|o| o.bytes[1] == ty::WELCOME).unwrap().bytes;
    let conn: ConnId = w[2..18].try_into().unwrap();
    let re: [u8; 32] = w[19..51].try_into().unwrap();
    let t = Transcript { cookie: &cookie, ticket, client_eph: &ep, relay_eph: &re, conn: &conn, slot: w[18] };
    (conn, mac_key(&x25519(&es, &re).unwrap(), &t))
}

fn world() -> World {
    let now = 1_800_000_000_000;
    let config = Config::default();
    let clock = Arc::new(TestClock::new(now));
    let hub = Arc::new(Hub::new(&config, clock as Arc<dyn Clock>, Arc::new(MemoryKeys::default()), Arc::new(NoBans)));
    let finder = Finder::new(&config, hub, Arc::new(NoBans));
    let (h, g) = (SigningKey::from_bytes(&[1; 32]), SigningKey::from_bytes(&[2; 32]));
    let (_, ht, gts) = finder
        .room_with_tickets(&h.verifying_key().to_bytes(), &[g.verifying_key().to_bytes()], addr(1).ip(), now)
        .unwrap();
    let mut relay = Relay::new(&config, &finder, now);
    let addrs = [addr(1), addr(2), addr(3), SocketAddr::new(IpAddr::V6("2001:db8::7".parse().unwrap()), 9)];
    let hc = join(&mut relay, now, &h, addrs[0], &ht);
    let gc = join(&mut relay, now, &g, addrs[1], &gts[0].0);
    World { relay, _finder: finder, now, addrs, conns: [hc, gc], runs: 0 }
}

static WORLD: Mutex<Option<World>> = Mutex::new(None);

fuzz_target!(|data: &[u8]| {
    let [sel, dt, rest @ ..] = data else { return };
    let mut g = WORLD.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    if g.as_ref().is_none_or(|w| w.runs >= RESET_EVERY || w.relay.conn_count() == 0) {
        *g = Some(world());
    }
    let Some(w) = g.as_mut() else { return };
    w.runs += 1;
    let mut out: Vec<Out> = Vec::new();
    let dt = dt & 15;
    if dt > 0 {
        w.now += u64::from(dt) * 100;
        w.relay.tick(w.now, &mut out);
        out.clear();
    }
    let mut d = rest.to_vec();
    let (conn, key) = w.conns[usize::from((sel >> 3) & 1)];
    if sel & 4 != 0 && d.len() >= 18 {
        d[2..18].copy_from_slice(&conn);
    }
    if sel & 16 != 0
        && let Ok(Packet::Member(m)) = wire::parse(&d)
    {
        let at = m.authed.len();
        let tag = mac(&key, &d[..at]);
        d[at..at + MAC_LEN].copy_from_slice(&tag);
    }
    let src = w.addrs[usize::from(sel & 3)];
    w.relay.handle(w.now, src, &d, &mut out);
    // A source that never joined (index 2, 3) gets no more bytes than it sent.
    if sel & 3 >= 2 {
        let back: usize = out.iter().filter(|o| o.dst == src).map(|o| o.bytes.len()).sum();
        assert!(back <= d.len(), "{back} > {}", d.len());
    }
    assert!(w.relay.conn_count() <= 2 && w.relay.room_count() <= 1);
});
