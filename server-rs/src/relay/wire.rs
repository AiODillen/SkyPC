//! The relay's UDP wire format: exact-length parsing (no panics on any input) and encoders.
//!
//! Every datagram starts with `version` (1 byte, [`VERSION`]) and `type` (1 byte, [`ty`]).
//! Integers are big-endian. A datagram longer than [`MAX_DATAGRAM`], shorter than its type's
//! length, with an unknown version or type, non-zero HELLO padding or a counter at or above
//! [`MAX_COUNTER`] is dropped without an answer.
//!
//! Client to relay:
//!
//! | Type | Name | Layout after `version, type` | Length |
//! | --- | --- | --- | --- |
//! | 0x01 | HELLO | zero padding | exactly [`HELLO_LEN`] (64) |
//! | 0x03 | JOIN | cookie 16, ticket 16, public key 32, signature 64 | exactly [`JOIN_LEN`] (130) |
//! | 0x0F | REBIND | cookie 16, conn 16, public key 32, signature 64 | exactly [`JOIN_LEN`] (130) |
//! | 0x06 | DATA | conn 16, counter u64, to u8, body | [`DATA_HDR`] (27) to [`MAX_DATAGRAM`] (1200) |
//! | 0x08 | KEEP | conn 16 | exactly [`CONN_LEN`] (18) |
//! | 0x0A | LEAVE | conn 16 | exactly [`CONN_LEN`] (18) |
//! | 0x0B | KICK | conn 16, slot u8 | exactly [`KICK_LEN`] (19) |
//!
//! Relay to client (never carries an address):
//!
//! | Type | Name | Layout after `version, type` | Length |
//! | --- | --- | --- | --- |
//! | 0x02 | COOKIE | cookie 16 | 18 |
//! | 0x04 | WELCOME | conn 16, slot u8 | 19 |
//! | 0x05 | REFUSED | - | 2 |
//! | 0x07 | DELIVER | from slot u8, counter u64, body | [`DELIVER_HDR`] (11) + body |
//! | 0x09 | KEEP_ACK | - | 2 |
//! | 0x0C | PEER | slot u8, event u8 ([`peer`]), key hash 32 | 36 |
//! | 0x0E | GONE | reason u8 ([`gone`]) | 3 |
//!
//! JOIN signs `SIGN_DOMAIN || version || 0x03 || cookie || ticket`, REBIND signs
//! `SIGN_DOMAIN || version || 0x0F || cookie || conn`, both Ed25519 (`verify_strict`) with the
//! key the ticket (or connection) is bound to.

/// Protocol version.
pub const VERSION: u8 = 1;
/// Largest datagram either side sends or accepts, bytes (fits the IPv6 minimum MTU).
pub const MAX_DATAGRAM: usize = 1200;
/// HELLO length: larger than every answer the relay gives an unproven address.
pub const HELLO_LEN: usize = 64;
/// JOIN and REBIND length.
pub const JOIN_LEN: usize = 2 + 16 + 16 + 32 + 64;
/// KEEP and LEAVE length.
pub const CONN_LEN: usize = 2 + 16;
/// KICK length.
pub const KICK_LEN: usize = CONN_LEN + 1;
/// DATA header length (the body follows).
pub const DATA_HDR: usize = 2 + 16 + 8 + 1;
/// Largest DATA body.
pub const MAX_BODY: usize = MAX_DATAGRAM - DATA_HDR;
/// DELIVER header length.
pub const DELIVER_HDR: usize = 2 + 1 + 8;
/// COOKIE length.
pub const COOKIE_LEN: usize = 2 + 16;
/// WELCOME length.
pub const WELCOME_LEN: usize = 2 + 16 + 1;
/// PEER length.
pub const PEER_LEN: usize = 2 + 1 + 1 + 32;
/// Counters at or above this are refused: a session must switch keys before 2^40 packets.
pub const MAX_COUNTER: u64 = 1 << 40;
/// DATA `to` of the host: every other member.
pub const TO_ALL: u8 = 0xFF;
// No amplification by construction: every answer to an unproven sender is smaller than its request.
const _: () = assert!(COOKIE_LEN <= HELLO_LEN && WELCOME_LEN + 3 * PEER_LEN <= JOIN_LEN && DELIVER_HDR < DATA_HDR);

/// Domain prefix of the JOIN and REBIND signatures.
pub const SIGN_DOMAIN: &[u8] = b"SKYPC-RELAY\0";

/// Message types.
pub mod ty {
    /// Client: ask for a cookie.
    pub const HELLO: u8 = 0x01;
    /// Relay: the cookie.
    pub const COOKIE: u8 = 0x02;
    /// Client: redeem a ticket.
    pub const JOIN: u8 = 0x03;
    /// Relay: joined (or rebound).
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

/// A parsed client datagram; borrows its body from the buffer.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Packet<'a> {
    /// Ask for a cookie; `pad` zero bytes follow the header.
    Hello {
        /// Padding length.
        pad: usize,
    },
    /// Redeem `ticket` as `key`; `sig` signs the cookie and ticket.
    Join {
        /// The relay's cookie for this source address.
        cookie: [u8; 16],
        /// The finder ticket.
        ticket: [u8; 16],
        /// The joiner's Ed25519 identity key.
        key: [u8; 32],
        /// Signature (see the module docs).
        sig: [u8; 64],
    },
    /// Move connection `conn` to this source address.
    Rebind {
        /// The relay's cookie for the new address.
        cookie: [u8; 16],
        /// The connection.
        conn: ConnId,
        /// The member's Ed25519 identity key.
        key: [u8; 32],
        /// Signature (see the module docs).
        sig: [u8; 64],
    },
    /// A game packet (opaque ciphertext) for slot `to`.
    Data {
        /// The sender's connection.
        conn: ConnId,
        /// The sender's packet counter.
        counter: u64,
        /// Destination slot (the host may use [`TO_ALL`]).
        to: u8,
        /// The ciphertext.
        body: &'a [u8],
    },
    /// Keep-alive.
    Keep {
        /// The sender's connection.
        conn: ConnId,
    },
    /// Leave the room.
    Leave {
        /// The sender's connection.
        conn: ConnId,
    },
    /// The host kicks `slot`.
    Kick {
        /// The host's connection.
        conn: ConnId,
        /// The slot to kick.
        slot: u8,
    },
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
        ty::JOIN | ty::REBIND => {
            exact(buf, JOIN_LEN)?;
            let cookie = arr::<16>(buf, 2).ok_or(short)?;
            let id = arr::<16>(buf, 18).ok_or(short)?;
            let key = arr::<32>(buf, 34).ok_or(short)?;
            let sig = arr::<64>(buf, 66).ok_or(short)?;
            Ok(if t == ty::JOIN {
                Packet::Join { cookie, ticket: id, key, sig }
            } else {
                Packet::Rebind { cookie, conn: id, key, sig }
            })
        }
        ty::DATA => {
            if buf.len() < DATA_HDR {
                return Err(short);
            }
            let conn = arr::<16>(buf, 2).ok_or(short)?;
            let counter = u64::from_be_bytes(arr::<8>(buf, 18).ok_or(short)?);
            if counter >= MAX_COUNTER {
                return Err(WireError::Counter);
            }
            let to = *buf.get(26).ok_or(short)?;
            let body = buf.get(DATA_HDR..).ok_or(short)?;
            Ok(Packet::Data { conn, counter, to, body })
        }
        ty::KEEP | ty::LEAVE => {
            exact(buf, CONN_LEN)?;
            let conn = arr::<16>(buf, 2).ok_or(short)?;
            Ok(if t == ty::KEEP { Packet::Keep { conn } } else { Packet::Leave { conn } })
        }
        ty::KICK => {
            exact(buf, KICK_LEN)?;
            let conn = arr::<16>(buf, 2).ok_or(short)?;
            let slot = *buf.get(18).ok_or(short)?;
            Ok(Packet::Kick { conn, slot })
        }
        _ => Err(WireError::Type),
    }
}

/// The bytes a JOIN (`kind` [`ty::JOIN`], `id` the ticket) or REBIND (`kind` [`ty::REBIND`],
/// `id` the connection) signs.
#[must_use]
pub fn signed_bytes(kind: u8, cookie: &[u8; 16], id: &[u8; 16]) -> Vec<u8> {
    let mut m = Vec::with_capacity(SIGN_DOMAIN.len() + 2 + 32);
    m.extend_from_slice(SIGN_DOMAIN);
    m.push(VERSION);
    m.push(kind);
    m.extend_from_slice(cookie);
    m.extend_from_slice(id);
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
pub fn welcome(conn: &ConnId, slot: u8) -> Vec<u8> {
    let mut v = msg(ty::WELCOME, WELCOME_LEN);
    v.extend_from_slice(conn);
    v.push(slot);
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

/// Client-side encoders (tests, load tests and the reference for the game client).
pub mod client {
    use super::{CONN_LEN, ConnId, DATA_HDR, HELLO_LEN, JOIN_LEN, KICK_LEN, VERSION, ty};

    fn head(t: u8, cap: usize) -> Vec<u8> {
        let mut v = Vec::with_capacity(cap);
        v.push(VERSION);
        v.push(t);
        v
    }

    /// HELLO, padded to [`HELLO_LEN`].
    #[must_use]
    pub fn hello() -> Vec<u8> {
        let mut v = head(ty::HELLO, HELLO_LEN);
        v.resize(HELLO_LEN, 0);
        v
    }

    /// JOIN.
    #[must_use]
    pub fn join(cookie: &[u8; 16], ticket: &[u8; 16], key: &[u8; 32], sig: &[u8; 64]) -> Vec<u8> {
        let mut v = head(ty::JOIN, JOIN_LEN);
        for p in [&cookie[..], &ticket[..], &key[..], &sig[..]] {
            v.extend_from_slice(p);
        }
        v
    }

    /// REBIND.
    #[must_use]
    pub fn rebind(cookie: &[u8; 16], conn: &ConnId, key: &[u8; 32], sig: &[u8; 64]) -> Vec<u8> {
        let mut v = head(ty::REBIND, JOIN_LEN);
        for p in [&cookie[..], &conn[..], &key[..], &sig[..]] {
            v.extend_from_slice(p);
        }
        v
    }

    /// DATA.
    #[must_use]
    pub fn data(conn: &ConnId, counter: u64, to: u8, body: &[u8]) -> Vec<u8> {
        let mut v = head(ty::DATA, DATA_HDR + body.len());
        v.extend_from_slice(conn);
        v.extend_from_slice(&counter.to_be_bytes());
        v.push(to);
        v.extend_from_slice(body);
        v
    }

    /// KEEP.
    #[must_use]
    pub fn keep(conn: &ConnId) -> Vec<u8> {
        let mut v = head(ty::KEEP, CONN_LEN);
        v.extend_from_slice(conn);
        v
    }

    /// LEAVE.
    #[must_use]
    pub fn leave(conn: &ConnId) -> Vec<u8> {
        let mut v = head(ty::LEAVE, CONN_LEN);
        v.extend_from_slice(conn);
        v
    }

    /// KICK.
    #[must_use]
    pub fn kick(conn: &ConnId, slot: u8) -> Vec<u8> {
        let mut v = head(ty::KICK, KICK_LEN);
        v.extend_from_slice(conn);
        v.push(slot);
        v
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
        let j = client::join(&[1; 16], &[2; 16], &[3; 32], &[4; 64]);
        assert_eq!(j.len(), JOIN_LEN);
        assert_eq!(parse(&j), Ok(Packet::Join { cookie: [1; 16], ticket: [2; 16], key: [3; 32], sig: [4; 64] }));
        assert_eq!(parse(&j[..JOIN_LEN - 1]), Err(WireError::TooShort));
        let r = client::rebind(&[1; 16], &[5; 16], &[3; 32], &[4; 64]);
        assert_eq!(parse(&r), Ok(Packet::Rebind { cookie: [1; 16], conn: [5; 16], key: [3; 32], sig: [4; 64] }));
        let d = client::data(&[7; 16], 42, 0, b"xyz");
        assert_eq!(parse(&d), Ok(Packet::Data { conn: [7; 16], counter: 42, to: 0, body: b"xyz" }));
        assert_eq!(parse(&d[..DATA_HDR - 1]), Err(WireError::TooShort));
        assert_eq!(parse(&client::data(&[7; 16], MAX_COUNTER, 0, b"")), Err(WireError::Counter));
        assert!(parse(&client::data(&[7; 16], 1, 0, &[0; MAX_BODY])).is_ok());
        assert_eq!(parse(&client::data(&[7; 16], 1, 0, &[0; MAX_BODY + 1])), Err(WireError::TooLong));
        assert_eq!(parse(&client::keep(&[7; 16])), Ok(Packet::Keep { conn: [7; 16] }));
        assert_eq!(parse(&client::leave(&[7; 16])), Ok(Packet::Leave { conn: [7; 16] }));
        assert_eq!(parse(&client::kick(&[7; 16], 2)), Ok(Packet::Kick { conn: [7; 16], slot: 2 }));
        assert_eq!(parse(&[]), Err(WireError::TooShort));
        assert_eq!(parse(&[VERSION]), Err(WireError::TooShort));
        assert_eq!(parse(&[2, ty::HELLO]), Err(WireError::Version));
        for t in [ty::COOKIE, ty::WELCOME, ty::REFUSED, ty::DELIVER, ty::KEEP_ACK, ty::PEER, ty::GONE, 0, 0xFF] {
            assert_eq!(parse(&[VERSION, t, 0, 0]), Err(WireError::Type), "type {t}");
        }
    }

    #[test]
    fn relay_answers_have_fixed_sizes() {
        assert_eq!(cookie(&[0; 16]).len(), COOKIE_LEN);
        assert_eq!(welcome(&[0; 16], 1).len(), WELCOME_LEN);
        assert_eq!(refused().len(), 2);
        assert_eq!(keep_ack().len(), 2);
        assert_eq!(peer(1, peer::JOINED, &[0; 32]).len(), PEER_LEN);
        assert_eq!(gone(gone::CLOSED).len(), 3);
        assert_eq!(deliver(1, 2, b"ab").len(), DELIVER_HDR + 2);
    }
}
