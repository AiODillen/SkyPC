//! Arbitrary bytes into the relay's wire parser: it must never panic, and whatever it accepts
//! must re-encode to the same bytes.
#![no_main]

use libfuzzer_sys::fuzz_target;
use skypc_server::relay::wire::{self, Packet, client};

fuzz_target!(|data: &[u8]| {
    let Ok(p) = wire::parse(data) else { return };
    let again = match p {
        Packet::Hello { pad } => {
            assert_eq!(pad, wire::HELLO_LEN - 2);
            client::hello()
        }
        Packet::Join { cookie, ticket, key, sig } => client::join(&cookie, &ticket, &key, &sig),
        Packet::Rebind { cookie, conn, key, sig } => client::rebind(&cookie, &conn, &key, &sig),
        Packet::Data { conn, counter, to, body } => client::data(&conn, counter, to, body),
        Packet::Keep { conn } => client::keep(&conn),
        Packet::Leave { conn } => client::leave(&conn),
        Packet::Kick { conn, slot } => client::kick(&conn, slot),
    };
    assert_eq!(again, data);
});
