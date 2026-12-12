//! Arbitrary bytes into the client's checks of relay messages ([`Inbound::open`] and
//! [`client::accept_welcome`]): never panic. Byte 0 bit 0 re-seals the rest with the real down
//! key under its own counter, so the parse paths behind the MAC are reached too; a sealed message
//! that opens must open only once.
#![no_main]

use std::sync::Mutex;

use libfuzzer_sys::fuzz_target;
use skypc_server::relay::session::mac;
use skypc_server::relay::wire::client::{self, Inbound};
use skypc_server::relay::wire::{MAC_LEN, MAX_DATAGRAM};

const KEY: [u8; 32] = [0x5A; 32];

static RX: Mutex<Option<Inbound>> = Mutex::new(None);

fuzz_target!(|data: &[u8]| {
    let [sel, rest @ ..] = data else { return };
    let mut d = rest.to_vec();
    if sel & 1 != 0 && d.len() >= 2 + 8 + MAC_LEN && d.len() <= MAX_DATAGRAM {
        let at = d.len() - MAC_LEN;
        let tag = mac(&KEY, &d[..at]);
        d[at..].copy_from_slice(&tag);
    }
    let mut g = RX.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    let rx = g.get_or_insert_with(|| Inbound::new(KEY));
    if rx.open(&d).is_some() {
        assert!(rx.open(&d).is_none(), "accepted twice");
    }
    let _ = client::accept_welcome(&d, &[1; 16], &[2; 16], &[3; 32], &[4; 32]);
});
