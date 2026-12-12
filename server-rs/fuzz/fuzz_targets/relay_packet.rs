//! Arbitrary datagrams into the whole relay state machine (a room with two joined members):
//! no panic, no answer to an unproven address larger than its request, state within its caps.
//!
//! Input: byte 0 picks the source address (low 2 bits) and whether to splice a real
//! connection id into bytes 2..18 (bit 2, which one: bit 3); byte 1 advances the clock by
//! that many 100 ms steps and ticks; the rest is the datagram.
#![no_main]

use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::sync::{Arc, Mutex};

use ed25519_dalek::{Signer, SigningKey};
use libfuzzer_sys::fuzz_target;
use skypc_server::auth::{MemoryKeys, NoBans};
use skypc_server::events::Hub;
use skypc_server::finder::Finder;
use skypc_server::relay::wire::{self, ConnId, client, ty};
use skypc_server::relay::{Out, Relay};
use skypc_server::{Clock, Config, TestClock};

struct World {
    relay: Relay,
    _finder: Finder,
    now: u64,
    addrs: [SocketAddr; 4],
    conns: [ConnId; 2],
}

fn addr(last: u8) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(192, 0, 2, last)), 40_000)
}

fn join(relay: &mut Relay, now: u64, key: &SigningKey, from: SocketAddr, ticket: &[u8; 16]) -> ConnId {
    let mut out = Vec::new();
    relay.handle(now, from, &client::hello(), &mut out);
    let cookie: [u8; 16] = out[0].bytes[2..18].try_into().unwrap();
    out.clear();
    let sig = key.sign(&wire::signed_bytes(ty::JOIN, &cookie, ticket)).to_bytes();
    relay.handle(now, from, &client::join(&cookie, ticket, &key.verifying_key().to_bytes(), &sig), &mut out);
    out.iter().find(|o| o.bytes[1] == ty::WELCOME).unwrap().bytes[2..18].try_into().unwrap()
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
    World { relay, _finder: finder, now, addrs, conns: [hc, gc] }
}

static WORLD: Mutex<Option<World>> = Mutex::new(None);

fuzz_target!(|data: &[u8]| {
    let [sel, dt, rest @ ..] = data else { return };
    let mut g = WORLD.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    let w = g.get_or_insert_with(world);
    let mut out: Vec<Out> = Vec::new();
    if *dt > 0 {
        w.now += u64::from(*dt) * 100;
        w.relay.tick(w.now, &mut out);
        out.clear();
    }
    let mut d = rest.to_vec();
    if sel & 4 != 0 && d.len() >= 18 {
        d[2..18].copy_from_slice(&w.conns[usize::from((sel >> 3) & 1)]);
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
