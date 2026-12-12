//! Arbitrary bytes into the relay's wire parser: it must never panic, and whatever it accepts
//! must re-encode to the same bytes (member messages: same fields, MAC bytes kept as sent).
#![no_main]

use libfuzzer_sys::fuzz_target;
use skypc_server::relay::wire::{self, MAC_LEN, Op, Packet, client};

fuzz_target!(|data: &[u8]| {
    let Ok(p) = wire::parse(data) else { return };
    let again = match p {
        Packet::Hello { pad } => {
            assert_eq!(pad, wire::HELLO_LEN - 2);
            client::hello()
        }
        Packet::Join { cookie, ticket, key, eph, sig } => client::join(&cookie, &ticket, &key, &eph, &sig),
        Packet::Resume { cookie, cred, key, eph, sig, roster } => client::resume(&cookie, &cred, &key, &eph, &sig, &roster),
        Packet::Member(m) => {
            assert!(m.authed.len() >= wire::MEMBER_PREFIX && m.authed.len() + MAC_LEN <= data.len());
            assert_eq!(&data[..m.authed.len()], m.authed);
            assert_eq!(&data[m.authed.len()..m.authed.len() + MAC_LEN], &m.mac[..]);
            let k = [0u8; 32];
            let mut b = match m.op {
                Op::Data { to, body } => client::data(&k, &m.conn, m.counter, to, body),
                Op::Keep => client::keep(&k, &m.conn, m.counter),
                Op::Leave => client::leave(&k, &m.conn, m.counter),
                Op::Kick { slot } => client::kick(&k, &m.conn, m.counter, slot),
                Op::Transfer => client::transfer(&k, &m.conn, m.counter),
                Op::Rebind { cookie } => client::rebind(&k, &m.conn, m.counter, &cookie),
            };
            b[m.authed.len()..m.authed.len() + MAC_LEN].copy_from_slice(&m.mac);
            b
        }
    };
    assert_eq!(again, data);
});
