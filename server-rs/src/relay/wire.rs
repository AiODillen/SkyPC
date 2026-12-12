//! The relay's UDP wire format: exact-length parsing (no panics on any input) and encoders.
//!
//! Every datagram starts with `version` (1 byte, [`VERSION`]) and `type` (1 byte, [`ty`]).
//! Integers are big-endian. A datagram longer than [`MAX_DATAGRAM`], shorter or longer than its
//! type's length, with an unknown version or type, non-zero HELLO padding or a counter at or
//! above [`MAX_COUNTER`] is dropped without an answer.
//!
//! Client to relay:
//!
//! | Type | Name | Layout after `version, type` | Length |
//! | --- | --- | --- | --- |
//! | 0x01 | HELLO | zero padding | exactly [`HELLO_LEN`] (64) |
//! | 0x03 | JOIN | cookie 16, ticket 16, Ed25519 key 32, X25519 ephemeral 32, signature 64 | exactly [`JOIN_LEN`] (162) |
//!
//! Member messages share one authenticated header: `conn 16, counter u64, <fields>, mac 16`.
//! The MAC covers every byte before it (version through the last field); a DATA body follows
//! the MAC and is not covered (it is the clients' end-to-end AEAD ciphertext).
//!
//! | Type | Name | Fields between counter and mac | Length |
//! | --- | --- | --- | --- |
//! | 0x06 | DATA | to u8 | [`DATA_HDR`] (43) + body, at most [`MAX_DATAGRAM`] |
//! | 0x08 | KEEP | - | [`MEMBER_LEN`] (42) |
//! | 0x0A | LEAVE | - | [`MEMBER_LEN`] (42) |
//! | 0x0B | KICK | slot u8 | [`KICK_LEN`] (43) |
//! | 0x10 | TRANSFER | - | [`MEMBER_LEN`] (42) |
//! | 0x0F | REBIND | cookie 16 (for the new address) | [`REBIND_LEN`] (58) |
//!
//! Relay to client (never carries an address):
//!
//! | Type | Name | Layout after `version, type` | Length |
//! | --- | --- | --- | --- |
//! | 0x02 | COOKIE | cookie 16 | 18 |
//! | 0x04 | WELCOME | conn 16, slot u8, X25519 ephemeral 32 | 51 |
//! | 0x11 | REBOUND | conn 16 | 18 |
//! | 0x05 | REFUSED | - | 2 |
//! | 0x07 | DELIVER | from slot u8, counter u64, body | [`DELIVER_HDR`] (11) + body |
//! | 0x09 | KEEP_ACK | - | 2 |
//! | 0x0C | PEER | slot u8, event u8 ([`peer`]), key hash 32 | 36 |
//! | 0x0E | GONE | reason u8 ([`gone`]) | 3 |
//!
//! JOIN signs `SIGN_DOMAIN || version || 0x03 || cookie || ticket || ephemeral` with Ed25519
//! (`verify_strict`) under the key the ticket is bound to. The MAC key comes from X25519 of the
//! two ephemeral keys and the transcript ([`super::session::mac_key`]).
//!
//! Deviation from the design spec: PEER carries the member's key hash (SHA-256 of its Ed25519
//! key, the finder's [`crate::finder::key_hash`]) instead of the key. Clients match it against
//! the keys they already know from the finder; the relay hands out no keys.

/// Protocol version.
pub const VERSION: u8 = 1;
/// Largest datagram either side sends or accepts, bytes (fits the IPv6 minimum MTU).
pub const MAX_DATAGRAM: usize = 1200;
/// Most players in a room the format allows (the no-amplification bound of JOIN assumes it).
pub const MAX_PLAYERS: usize = 4;
/// HELLO length: larger than every answer the relay gives an unproven address.
pub const HELLO_LEN: usize = 64;
/// JOIN length.
pub const JOIN_LEN: usize = 2 + 16 + 16 + 32 + 32 + 64;
/// MAC length (HMAC-SHA-256 truncated).
pub const MAC_LEN: usize = 16;
/// The common member prefix: version, type, conn, counter.
pub const MEMBER_PREFIX: usize = 2 + 16 + 8;
/// KEEP, LEAVE and TRANSFER length.
pub const MEMBER_LEN: usize = MEMBER_PREFIX + MAC_LEN;
/// KICK length.
pub const KICK_LEN: usize = MEMBER_PREFIX + 1 + MAC_LEN;
/// DATA header length (the body follows).
pub const DATA_HDR: usize = MEMBER_PREFIX + 1 + MAC_LEN;
/// REBIND length.
pub const REBIND_LEN: usize = MEMBER_PREFIX + 16 + MAC_LEN;
/// Largest DATA body.
pub const MAX_BODY: usize = MAX_DATAGRAM - DATA_HDR;
/// DELIVER header length.
pub const DELIVER_HDR: usize = 2 + 1 + 8;
/// COOKIE length.
pub const COOKIE_LEN: usize = 2 + 16;
/// WELCOME length.
pub const WELCOME_LEN: usize = 2 + 16 + 1 + 32;
/// REBOUND length.
pub const REBOUND_LEN: usize = 2 + 16;
/// PEER length.
pub const PEER_LEN: usize = 2 + 1 + 1 + 32;
/// Counters at or above this are refused: a session must switch keys before 2^40 packets.
pub const MAX_COUNTER: u64 = 1 << 40;
/// DATA `to` of the host: every other member.
pub const TO_ALL: u8 = 0xFF;
/// Domain prefix of the JOIN signature.
pub const SIGN_DOMAIN: &[u8] = b"SKYPC-RELAY\0";

// No amplification by construction: the most a JOIN can bring back to its sender (WELCOME and a
// PEER for every other member) is smaller than the JOIN; COOKIE is smaller than HELLO, REBOUND
// smaller than REBIND.
const _: () = assert!(COOKIE_LEN <= HELLO_LEN);
const _: () = assert!(WELCOME_LEN + (MAX_PLAYERS - 1) * PEER_LEN <= JOIN_LEN);
const _: () = assert!(REBOUND_LEN <= REBIND_LEN && DELIVER_HDR < DATA_HDR);

/// Message types.
pub mod ty {
    /// Client: ask for a cookie.
    pub const HELLO: u8 = 0x01;
    /// Relay: the cookie.
    pub const COOKIE: u8 = 0x02;
    /// Client: redeem a ticket.
    pub const JOIN: u8 = 0x03;
    /// Relay: joined.
    pub const WELCOME: u8 = 0x04;
    /// Relay: JOIN or REBIND refused (one answer for every reason).
    pub const REFUSED: u8 = 0x05;
    /// Client: a game packet.
    pub const DATA: u8 = 0x06;
    /// Relay: a forwarded game packet.
    pub const DELIVER: u8 = 0x07;
    /// Client: keep-alive.
    pub const KEEP: u8 = 0x08;
    /// Relay: keep-alive answer.
    pub const KEEP_ACK: u8 = 0x09;
    /// Client: leave the room.
    pub const LEAVE: u8 = 0x0A;
    /// Client (host): kick a slot.
    pub const KICK: u8 = 0x0B;
    /// Relay: a member joined or left.
    pub const PEER: u8 = 0x0C;
    /// Relay: you are out of the room.
    pub const GONE: u8 = 0x0E;
    /// Client: move a connection to a new address.
    pub const REBIND: u8 = 0x0F;
    /// Client (host): a save transfer starts (unlocks the room's one-time reserve).
    pub const TRANSFER: u8 = 0x10;
    /// Relay: the connection moved.
    pub const REBOUND: u8 = 0x11;

    /// Is `t` a member message (the authenticated header)?
    #[must_use]
    pub fn member(t: u8) -> bool {
        matches!(t, DATA | KEEP | LEAVE | KICK | REBIND | TRANSFER)
    }
}

/// PEER events.
pub mod peer {
    /// Joined.
    pub const JOINED: u8 = 1;
    /// Left.
    pub const LEFT: u8 = 2;
    /// Kicked (by the host, a block or a ban).
    pub const KICKED: u8 = 3;
    /// Idle for `relay_idle_s`.
    pub const IDLE: u8 = 4;
    /// Replaced by a new connection of the same key.
    pub const REPLACED: u8 = 5;
}

/// GONE reasons (same numbers as [`peer`] where they overlap).
pub mod gone {
    /// The LEAVE was taken.
    pub const LEFT: u8 = 2;
    /// Kicked.
    pub const KICKED: u8 = 3;
    /// Idle for `relay_idle_s`.
    pub const IDLE: u8 = 4;
    /// Replaced by a new connection of the same key.
    pub const REPLACED: u8 = 5;
    /// The room closed (host left, room removed or lapsed).
    pub const CLOSED: u8 = 6;
}

/// A connection id: random 128 bits handed out in WELCOME.
pub type ConnId = [u8; 16];

/// What a member message asks for.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Op<'a> {
    /// A game packet (opaque ciphertext) for slot `to` (the host may use [`TO_ALL`]).
    Data {
        /// Destination slot.
        to: u8,
        /// The ciphertext (not MAC'd by the relay layer).
        body: &'a [u8],
    },
    /// Keep-alive.
    Keep,
    /// Leave the room.
    Leave,
    /// The host kicks `slot`.
    Kick {
        /// The slot to kick.
        slot: u8,
    },
    /// The host announces a save transfer.
    Transfer,
    /// Move the connection to the source address; `cookie` proves that address.
    Rebind {
        /// The relay's cookie for the new address.
        cookie: [u8; 16],
    },
}

/// A member message: the authenticated header and its operation.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Member<'a> {
    /// The sender's connection.
    pub conn: ConnId,
    /// The sender's counter (one space for every member message).
    pub counter: u64,
    /// The operation.
    pub op: Op<'a>,
    /// The MAC.
    pub mac: [u8; 16],
    /// The bytes the MAC covers.
    pub authed: &'a [u8],
}

/// A parsed client datagram; borrows from the buffer.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Packet<'a> {
    /// Ask for a cookie; `pad` zero bytes follow the header.
    Hello {
        /// Padding length.
        pad: usize,
    },
    /// Redeem `ticket` as `key`.
    Join {
        /// The relay's cookie for this source address.
        cookie: [u8; 16],
        /// The finder ticket.
        ticket: [u8; 16],
        /// The joiner's Ed25519 identity key.
        key: [u8; 32],
        /// The joiner's ephemeral X25519 public key.
        eph: [u8; 32],
        /// Signature (see the module docs).
        sig: [u8; 64],
    },
    /// A member message.
    Member(Member<'a>),
}

/// Why a datagram was dropped by the parser.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WireError {
    /// Shorter than its type needs.
    TooShort,
    /// Longer than its type allows or than [`MAX_DATAGRAM`].
    TooLong,
    /// Unknown version.
    Version,
    /// Unknown type (or a relay-to-client type).
    Type,
    /// HELLO padding is not zero.
    Padding,
    /// Counter at or above [`MAX_COUNTER`].
    Counter,
}

fn arr<const N: usize>(b: &[u8], at: usize) -> Option<[u8; N]> {
    b.get(at..at.checked_add(N)?)?.try_into().ok()
}

fn exact(buf: &[u8], len: usize) -> Result<(), WireError> {
    match buf.len().cmp(&len) {
        std::cmp::Ordering::Less => Err(WireError::TooShort),
        std::cmp::Ordering::Greater => Err(WireError::TooLong),
        std::cmp::Ordering::Equal => Ok(()),
    }
}

fn member(buf: &[u8], t: u8) -> Result<Member<'_>, WireError> {
    let short = WireError::TooShort;
    let fields = match t {
        ty::DATA => 1,
        ty::KICK => 1,
        ty::REBIND => 16,
        _ => 0,
    };
    let mac_at = MEMBER_PREFIX + fields;
    if t == ty::DATA {
        if buf.len() < DATA_HDR {
            return Err(short);
        }
    } else {
        exact(buf, mac_at + MAC_LEN)?;
    }
    let conn = arr::<16>(buf, 2).ok_or(short)?;
    let counter = u64::from_be_bytes(arr::<8>(buf, 18).ok_or(short)?);
    if counter >= MAX_COUNTER {
        return Err(WireError::Counter);
    }
    let mac = arr::<16>(buf, mac_at).ok_or(short)?;
    let authed = buf.get(..mac_at).ok_or(short)?;
    let op = match t {
        ty::DATA => Op::Data { to: *buf.get(MEMBER_PREFIX).ok_or(short)?, body: buf.get(DATA_HDR..).ok_or(short)? },
        ty::KEEP => Op::Keep,
        ty::LEAVE => Op::Leave,
        ty::KICK => Op::Kick { slot: *buf.get(MEMBER_PREFIX).ok_or(short)? },
        ty::TRANSFER => Op::Transfer,
        ty::REBIND => Op::Rebind { cookie: arr::<16>(buf, MEMBER_PREFIX).ok_or(short)? },
        _ => return Err(WireError::Type),
    };
    Ok(Member { conn, counter, op, mac, authed })
}

/// Parse a client datagram with exact length checks. Never panics.
///
/// # Errors
/// [`WireError`] for anything that is not a well-formed client message.
pub fn parse(buf: &[u8]) -> Result<Packet<'_>, WireError> {
    if buf.len() > MAX_DATAGRAM {
        return Err(WireError::TooLong);
    }
    let (Some(&v), Some(&t)) = (buf.first(), buf.get(1)) else { return Err(WireError::TooShort) };
    if v != VERSION {
        return Err(WireError::Version);
    }
    let short = WireError::TooShort;
    match t {
        ty::HELLO => {
            exact(buf, HELLO_LEN)?;
            let pad = buf.get(2..).ok_or(short)?;
            if pad.iter().any(|&b| b != 0) {
                return Err(WireError::Padding);
            }
            Ok(Packet::Hello { pad: pad.len() })
        }
        ty::JOIN => {
            exact(buf, JOIN_LEN)?;
            Ok(Packet::Join {
                cookie: arr::<16>(buf, 2).ok_or(short)?,
                ticket: arr::<16>(buf, 18).ok_or(short)?,
                key: arr::<32>(buf, 34).ok_or(short)?,
                eph: arr::<32>(buf, 66).ok_or(short)?,
                sig: arr::<64>(buf, 98).ok_or(short)?,
            })
        }
        t if ty::member(t) => member(buf, t).map(Packet::Member),
        _ => Err(WireError::Type),
    }
}

/// The bytes a JOIN signs.
#[must_use]
pub fn join_signed_bytes(cookie: &[u8; 16], ticket: &[u8; 16], eph: &[u8; 32]) -> Vec<u8> {
    let mut m = Vec::with_capacity(SIGN_DOMAIN.len() + 2 + 64);
    m.extend_from_slice(SIGN_DOMAIN);
    m.push(VERSION);
    m.push(ty::JOIN);
    m.extend_from_slice(cookie);
    m.extend_from_slice(ticket);
    m.extend_from_slice(eph);
    m
}

fn msg(t: u8, cap: usize) -> Vec<u8> {
    let mut v = Vec::with_capacity(cap);
    v.push(VERSION);
    v.push(t);
    v
}

/// COOKIE.
#[must_use]
pub fn cookie(c: &[u8; 16]) -> Vec<u8> {
    let mut v = msg(ty::COOKIE, COOKIE_LEN);
    v.extend_from_slice(c);
    v
}

/// WELCOME.
#[must_use]
pub fn welcome(conn: &ConnId, slot: u8, eph: &[u8; 32]) -> Vec<u8> {
    let mut v = msg(ty::WELCOME, WELCOME_LEN);
    v.extend_from_slice(conn);
    v.push(slot);
    v.extend_from_slice(eph);
    v
}

/// REBOUND.
#[must_use]
pub fn rebound(conn: &ConnId) -> Vec<u8> {
    let mut v = msg(ty::REBOUND, REBOUND_LEN);
    v.extend_from_slice(conn);
    v
}

/// REFUSED.
#[must_use]
pub fn refused() -> Vec<u8> {
    msg(ty::REFUSED, 2)
}

/// KEEP_ACK.
#[must_use]
pub fn keep_ack() -> Vec<u8> {
    msg(ty::KEEP_ACK, 2)
}

/// DELIVER.
#[must_use]
pub fn deliver(from: u8, counter: u64, body: &[u8]) -> Vec<u8> {
    let mut v = msg(ty::DELIVER, DELIVER_HDR + body.len());
    v.push(from);
    v.extend_from_slice(&counter.to_be_bytes());
    v.extend_from_slice(body);
    v
}

/// PEER.
#[must_use]
pub fn peer(slot: u8, event: u8, key_hash: &[u8; 32]) -> Vec<u8> {
    let mut v = msg(ty::PEER, PEER_LEN);
    v.push(slot);
    v.push(event);
    v.extend_from_slice(key_hash);
    v
}

/// GONE.
#[must_use]
pub fn gone(reason: u8) -> Vec<u8> {
    let mut v = msg(ty::GONE, 3);
    v.push(reason);
    v
}

/// Client-side encoders (tests, load tests and the reference for the game client). Member
/// messages are MAC'd with the connection's key.
pub mod client {
    use super::super::session::mac;
    use super::{ConnId, HELLO_LEN, JOIN_LEN, VERSION, ty};

    /// HELLO, padded to [`HELLO_LEN`].
    #[must_use]
    pub fn hello() -> Vec<u8> {
        let mut v = vec![VERSION, ty::HELLO];
        v.resize(HELLO_LEN, 0);
        v
    }

    /// JOIN.
    #[must_use]
    pub fn join(cookie: &[u8; 16], ticket: &[u8; 16], key: &[u8; 32], eph: &[u8; 32], sig: &[u8; 64]) -> Vec<u8> {
        let mut v = Vec::with_capacity(JOIN_LEN);
        v.push(VERSION);
        v.push(ty::JOIN);
        for p in [&cookie[..], &ticket[..], &key[..], &eph[..], &sig[..]] {
            v.extend_from_slice(p);
        }
        v
    }

    /// A member message of type `t` with `fields` between the counter and the MAC, then `body`.
    #[must_use]
    pub fn member(key: &[u8; 32], t: u8, conn: &ConnId, counter: u64, fields: &[u8], body: &[u8]) -> Vec<u8> {
        let mut v = vec![VERSION, t];
        v.extend_from_slice(conn);
        v.extend_from_slice(&counter.to_be_bytes());
        v.extend_from_slice(fields);
        let tag = mac(key, &v);
        v.extend_from_slice(&tag);
        v.extend_from_slice(body);
        v
    }

    /// DATA.
    #[must_use]
    pub fn data(key: &[u8; 32], conn: &ConnId, counter: u64, to: u8, body: &[u8]) -> Vec<u8> {
        member(key, ty::DATA, conn, counter, &[to], body)
    }

    /// KEEP.
    #[must_use]
    pub fn keep(key: &[u8; 32], conn: &ConnId, counter: u64) -> Vec<u8> {
        member(key, ty::KEEP, conn, counter, &[], &[])
    }

    /// LEAVE.
    #[must_use]
    pub fn leave(key: &[u8; 32], conn: &ConnId, counter: u64) -> Vec<u8> {
        member(key, ty::LEAVE, conn, counter, &[], &[])
    }

    /// KICK.
    #[must_use]
    pub fn kick(key: &[u8; 32], conn: &ConnId, counter: u64, slot: u8) -> Vec<u8> {
        member(key, ty::KICK, conn, counter, &[slot], &[])
    }

    /// TRANSFER.
    #[must_use]
    pub fn transfer(key: &[u8; 32], conn: &ConnId, counter: u64) -> Vec<u8> {
        member(key, ty::TRANSFER, conn, counter, &[], &[])
    }

    /// REBIND with the new address's cookie.
    #[must_use]
    pub fn rebind(key: &[u8; 32], conn: &ConnId, counter: u64, cookie: &[u8; 16]) -> Vec<u8> {
        member(key, ty::REBIND, conn, counter, cookie, &[])
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trips_and_exact_lengths() {
        let h = client::hello();
        assert_eq!(parse(&h), Ok(Packet::Hello { pad: HELLO_LEN - 2 }));
        assert_eq!(parse(&h[..HELLO_LEN - 1]), Err(WireError::TooShort));
        let mut long = h.clone();
        long.push(0);
        assert_eq!(parse(&long), Err(WireError::TooLong));
        let mut dirty = h.clone();
        dirty[10] = 1;
        assert_eq!(parse(&dirty), Err(WireError::Padding));
        let j = client::join(&[1; 16], &[2; 16], &[3; 32], &[5; 32], &[4; 64]);
        assert_eq!(j.len(), JOIN_LEN);
        assert_eq!(
            parse(&j),
            Ok(Packet::Join { cookie: [1; 16], ticket: [2; 16], key: [3; 32], eph: [5; 32], sig: [4; 64] })
        );
        assert_eq!(parse(&j[..JOIN_LEN - 1]), Err(WireError::TooShort));
        let k = [9u8; 32];
        let d = client::data(&k, &[7; 16], 42, 0, b"xyz");
        let Ok(Packet::Member(m)) = parse(&d) else { panic!() };
        assert_eq!((m.conn, m.counter, m.op), ([7; 16], 42, Op::Data { to: 0, body: b"xyz" }));
        assert_eq!(m.authed, &d[..MEMBER_PREFIX + 1]);
        assert_eq!(&m.mac[..], &d[MEMBER_PREFIX + 1..DATA_HDR]);
        assert_eq!(parse(&d[..DATA_HDR - 1]), Err(WireError::TooShort));
        assert_eq!(parse(&client::data(&k, &[7; 16], MAX_COUNTER, 0, b"")), Err(WireError::Counter));
        assert!(parse(&client::data(&k, &[7; 16], 1, 0, &[0; MAX_BODY])).is_ok());
        assert_eq!(parse(&client::data(&k, &[7; 16], 1, 0, &[0; MAX_BODY + 1])), Err(WireError::TooLong));
        fn op(b: &[u8]) -> Option<(Op<'_>, usize)> {
            match parse(b) {
                Ok(Packet::Member(m)) => Some((m.op, b.len())),
                _ => None,
            }
        }
        assert_eq!(op(&client::keep(&k, &[7; 16], 1)), Some((Op::Keep, MEMBER_LEN)));
        assert_eq!(op(&client::leave(&k, &[7; 16], 1)), Some((Op::Leave, MEMBER_LEN)));
        assert_eq!(op(&client::transfer(&k, &[7; 16], 1)), Some((Op::Transfer, MEMBER_LEN)));
        assert_eq!(op(&client::kick(&k, &[7; 16], 1, 2)), Some((Op::Kick { slot: 2 }, KICK_LEN)));
        assert_eq!(op(&client::rebind(&k, &[7; 16], 1, &[6; 16])), Some((Op::Rebind { cookie: [6; 16] }, REBIND_LEN)));
        assert_eq!(parse(&[]), Err(WireError::TooShort));
        assert_eq!(parse(&[VERSION]), Err(WireError::TooShort));
        assert_eq!(parse(&[2, ty::HELLO]), Err(WireError::Version));
        for t in [ty::COOKIE, ty::WELCOME, ty::REFUSED, ty::DELIVER, ty::KEEP_ACK, ty::PEER, ty::GONE, ty::REBOUND, 0, 0xFF] {
            assert_eq!(parse(&[VERSION, t, 0, 0]), Err(WireError::Type), "type {t}");
        }
    }

    #[test]
    fn relay_answers_have_fixed_sizes() {
        assert_eq!(cookie(&[0; 16]).len(), COOKIE_LEN);
        assert_eq!(welcome(&[0; 16], 1, &[0; 32]).len(), WELCOME_LEN);
        assert_eq!(rebound(&[0; 16]).len(), REBOUND_LEN);
        assert_eq!(refused().len(), 2);
        assert_eq!(keep_ack().len(), 2);
        assert_eq!(peer(1, peer::JOINED, &[0; 32]).len(), PEER_LEN);
        assert_eq!(gone(gone::CLOSED).len(), 3);
        assert_eq!(deliver(1, 2, b"ab").len(), DELIVER_HDR + 2);
    }
}
