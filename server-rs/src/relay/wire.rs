//! The relay's UDP wire format: exact-length parsing (no panics on any input) and encoders.
//!
//! Every datagram starts with `version` (offset 0, 1 byte, [`VERSION`]) and `type` (offset 1,
//! 1 byte, [`ty`]). Integers are big-endian. A datagram longer than [`MAX_DATAGRAM`], shorter or
//! longer than its type's length, with an unknown version or type, non-zero padding or a counter
//! at or above [`MAX_COUNTER`] is dropped without an answer.
//!
//! # Client to relay
//!
//! | Type | Name | Fields (offset: length) | Length |
//! | --- | --- | --- | --- |
//! | 0x01 | HELLO | 2: zero padding 62 | [`HELLO_LEN`] 64 |
//! | 0x03 | JOIN | 2: cookie 16, 18: ticket 16, 34: Ed25519 key 32, 66: X25519 ephemeral 32, 98: signature 64, 162: zero padding 86 | [`JOIN_LEN`] 248 |
//! | 0x12 | RESUME | 2: cookie 16, 18: credential 48, 66: Ed25519 key 32, 98: X25519 ephemeral 32, 130: signature 64, 194: roster 100, 294: kicked 257 | [`RESUME_LEN`] 551 |
//!
//! Member messages: `2: conn 16, 18: counter u64, 26: fields, [body], mac 16 (last 16 bytes)`.
//! The MAC is HMAC-SHA256 under the connection's up key, truncated to 16 bytes, over **every
//! byte before it** (the DATA body included), so a spoofed or altered body fails the MAC.
//!
//! | Type | Name | Fields at 26 | Length |
//! | --- | --- | --- | --- |
//! | 0x06 | DATA | 26: to u8, 27: body | 27 + body + 16, at most [`MAX_DATAGRAM`] |
//! | 0x08 | KEEP | - | [`MEMBER_LEN`] 42 |
//! | 0x0A | LEAVE | - | 42 |
//! | 0x0B | KICK | 26: slot u8 | [`KICK_LEN`] 43 |
//! | 0x10 | TRANSFER | - | 42 (host only) |
//! | 0x0F | REBIND | 26: cookie 16 (for the new address) | [`REBIND_LEN`] 58 |
//!
//! # Relay to client
//!
//! Unauthenticated (no session yet, or no proof of one; never more than the request):
//!
//! | Type | Name | Fields | Length |
//! | --- | --- | --- | --- |
//! | 0x02 | COOKIE | 2: cookie 16 | 18 |
//! | 0x05 | REFUSED | - | 2 |
//!
//! Key confirmation: WELCOME carries a MAC under the new down key over bytes 0..51, so the client
//! accepts it only after deriving the keys from the relay's ephemeral key and its own transcript
//! (a blind off-path WELCOME cannot desync a join; [`client::accept_welcome`]).
//!
//! | Type | Name | Fields | Length |
//! | --- | --- | --- | --- |
//! | 0x04 | WELCOME | 2: conn 16, 18: slot u8, 19: relay X25519 ephemeral 32, 51: mac 16 | 67 |
//!
//! Sealed (to a member): `2: relay counter u64, 10: fields, mac 16 (last 16 bytes)`, the MAC
//! under the connection's down key over every byte before it. The relay counter starts at 1 and
//! counts every sealed message to that connection; the client accepts each once with the same
//! window rule as the relay (1024 back, at most 2^20 ahead; [`client::Inbound`]).
//!
//! | Type | Name | Fields at 10 | Length |
//! | --- | --- | --- | --- |
//! | 0x07 | DELIVER | 10: from slot u8, 11: sender counter u64, 19: body | 35 + body |
//! | 0x09 | KEEP_ACK | - | 26 |
//! | 0x0C | PEER | 10: slot u8, 11: event u8 ([`mod@peer`]), 12: key hash 32 | 60 |
//! | 0x0E | GONE | 10: reason u8 ([`mod@gone`]) | 27 |
//! | 0x11 | REBOUND | 10: conn 16 | 42 |
//! | 0x13 | CREDENTIAL | 10: credential 48, 58: roster 100 ([`super::credential`]) | 174 |
//! | 0x14 | DRAIN | 10: seconds until the relay stops u16 | 28 |
//!
//! # Keys
//!
//! JOIN signs `SIGN_DOMAIN || version || 0x03 || cookie || ticket || ephemeral` with Ed25519
//! (`verify_strict`) under the key the ticket is bound to. Both sides compute the X25519 shared
//! secret `s` of the two ephemeral keys (all zero: refused) and
//! `prk = HMAC-SHA256("SKYPC-RELAY-KDF\0", s)`, then
//! `key(label) = HMAC-SHA256(prk, version || cookie || ticket || client_eph || relay_eph || conn
//! || slot || label)`: label 0x01 is the up key (client to relay), 0x02 the down key (relay to
//! client) ([`super::session`]).
//!
//! # Design notes (for the client and the protocol document)
//!
//! - The relay has **no long-term key**: a client cannot tell the real relay from an on-path
//!   attacker that answers the handshake itself. The MACs protect a session against third parties
//!   that did not see the handshake (forged LEAVE/KICK/GONE/PEER, junk that burns budgets), not
//!   against a man in the middle. Game data stays safe either way: it is end-to-end AEAD between
//!   the players (XChaCha20-Poly1305 under keys from the finder's signed exchange).
//! - The DELIVER fields `from slot` and `sender counter` are the sender's slot and DATA counter
//!   passed through unchanged. The clients' AEAD (normative: `docs/superpowers/specs/online-wire.md`,
//!   section 6) puts the DELIVER `from slot` into its additional data, so a relay that rewrites it
//!   breaks the tag; its counter is the clients' own (the relay counter restarts on every new
//!   connection, so it cannot be a nonce).
//! - RESUME re-attaches after a relay restart with a resume credential ([`super::credential`]);
//!   its KDF `ticket` is the credential's MAC. CREDENTIAL goes only to a member that proved its
//!   session (an answer to its MAC'd message, or the drain); DRAIN and GONE 7 (restart) announce a
//!   stop.
//! - REBIND is MAC'd under the old connection's up key **and** carries a cookie for the new
//!   address: the MAC proves the session, the cookie proves the new address (no redirecting a
//!   member's traffic to a victim).
//! - REFUSED is unauthenticated (it answers before any proof): a client takes it as a hint only
//!   (send HELLO again, or keep its old path after a REBIND), never as the end of a session. Only
//!   a sealed GONE ends a session.
//! - Deviation from the design spec: PEER carries the member's key hash (SHA-256 of its Ed25519
//!   key, the finder's [`crate::finder::key_hash`]) instead of the key. Clients match it against
//!   the keys they already know from the finder; the relay hands out no keys.
//! - No amplification: JOIN is padded so that WELCOME and a PEER for each of the other three
//!   members fit inside it (a rejoin that replaces the same key's connection at the same address
//!   sends no GONE to that address, so this is the largest burst); COOKIE is smaller than HELLO; REFUSED is 2 bytes.

use super::credential::{CRED_LEN, KICKED_LEN, ROSTER_LEN};

/// Protocol version.
pub const VERSION: u8 = 1;
/// Largest datagram either side sends or accepts, bytes (fits the IPv6 minimum MTU).
pub const MAX_DATAGRAM: usize = 1200;
/// Most players in a room the format allows (the no-amplification bound of JOIN assumes it).
pub const MAX_PLAYERS: usize = 4;
/// HELLO length: larger than every answer the relay gives an unproven address.
pub const HELLO_LEN: usize = 64;
/// JOIN length (with zero padding up to WELCOME and three sealed PEERs).
pub const JOIN_LEN: usize = 248;
/// Where the JOIN padding starts.
pub const JOIN_PAD_AT: usize = 2 + 16 + 16 + 32 + 32 + 64;
/// MAC length (HMAC-SHA-256 truncated).
pub const MAC_LEN: usize = 16;
/// The common member prefix: version, type, conn, counter.
pub const MEMBER_PREFIX: usize = 2 + 16 + 8;
/// KEEP, LEAVE and TRANSFER length.
pub const MEMBER_LEN: usize = MEMBER_PREFIX + MAC_LEN;
/// KICK length.
pub const KICK_LEN: usize = MEMBER_PREFIX + 1 + MAC_LEN;
/// Where a DATA body starts.
pub const DATA_BODY_AT: usize = MEMBER_PREFIX + 1;
/// DATA bytes besides the body.
pub const DATA_OVERHEAD: usize = DATA_BODY_AT + MAC_LEN;
/// REBIND length.
pub const REBIND_LEN: usize = MEMBER_PREFIX + 16 + MAC_LEN;
/// Largest DATA body.
pub const MAX_BODY: usize = MAX_DATAGRAM - DATA_OVERHEAD;
/// The sealed prefix: version, type, relay counter.
pub const SEALED_PREFIX: usize = 2 + 8;
/// Where a DELIVER body starts.
pub const DELIVER_BODY_AT: usize = SEALED_PREFIX + 1 + 8;
/// DELIVER bytes besides the body.
pub const DELIVER_OVERHEAD: usize = DELIVER_BODY_AT + MAC_LEN;
/// COOKIE length.
pub const COOKIE_LEN: usize = 2 + 16;
/// WELCOME length.
pub const WELCOME_LEN: usize = WELCOME_MAC_AT + MAC_LEN;
/// Where the WELCOME MAC starts (it covers the bytes before).
pub const WELCOME_MAC_AT: usize = 2 + 16 + 1 + 32;
/// KEEP_ACK length.
pub const KEEP_ACK_LEN: usize = SEALED_PREFIX + MAC_LEN;
/// PEER length.
pub const PEER_LEN: usize = SEALED_PREFIX + 1 + 1 + 32 + MAC_LEN;
/// GONE length.
pub const GONE_LEN: usize = SEALED_PREFIX + 1 + MAC_LEN;
/// REBOUND length.
pub const REBOUND_LEN: usize = SEALED_PREFIX + 16 + MAC_LEN;
/// Counters at or above this are refused: a session must switch keys before 2^40 packets.
pub const MAX_COUNTER: u64 = 1 << 40;
/// DATA `to` of the host: every other member.
pub const TO_ALL: u8 = 0xFF;
/// Domain prefix of the JOIN signature.
pub const SIGN_DOMAIN: &[u8] = b"SKYPC-RELAY\0";
/// RESUME length: cookie, credential, key, ephemeral, signature, roster, kicked.
pub const RESUME_LEN: usize = 2 + 16 + CRED_LEN + 32 + 32 + 64 + ROSTER_LEN + KICKED_LEN;
/// Where the RESUME roster starts.
pub const RESUME_ROSTER_AT: usize = 2 + 16 + CRED_LEN + 32 + 32 + 64;
/// Where the RESUME kicked list starts.
pub const RESUME_KICKED_AT: usize = RESUME_ROSTER_AT + ROSTER_LEN;
/// CREDENTIAL length (sealed: credential and roster).
pub const CREDENTIAL_LEN: usize = SEALED_PREFIX + CRED_LEN + ROSTER_LEN + MAC_LEN;
/// DRAIN length (sealed: seconds until the relay stops).
pub const DRAIN_LEN: usize = SEALED_PREFIX + 2 + MAC_LEN;

// No amplification by construction: the most a JOIN can bring back to its sender (WELCOME and a
// PEER for every other member) fits in the JOIN; COOKIE is smaller than HELLO; the sealed answers
// to a member's own message are smaller than it; DELIVER is smaller than DATA.
const _: () = assert!(COOKIE_LEN <= HELLO_LEN);
const _: () = assert!(JOIN_PAD_AT <= JOIN_LEN);
const _: () = assert!(WELCOME_LEN + (MAX_PLAYERS - 1) * PEER_LEN <= JOIN_LEN);
const _: () = assert!(REBOUND_LEN <= REBIND_LEN && KEEP_ACK_LEN <= MEMBER_LEN && GONE_LEN <= MEMBER_LEN);
const _: () = assert!(DELIVER_OVERHEAD < DATA_OVERHEAD);
// RESUME brings back at most what JOIN does (CREDENTIAL comes later, to a proven member only).
const _: () = assert!(WELCOME_LEN + (MAX_PLAYERS - 1) * PEER_LEN <= RESUME_LEN);
const _: () = assert!(DRAIN_LEN <= MEMBER_LEN && RESUME_LEN <= MAX_DATAGRAM);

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
    /// Client: re-attach to a room with a resume credential (after a relay restart).
    pub const RESUME: u8 = 0x12;
    /// Relay: a fresh resume credential (and the roster it binds).
    pub const CREDENTIAL: u8 = 0x13;
    /// Relay: the relay is draining (shutting down); keep the latest credential.
    pub const DRAIN: u8 = 0x14;

    /// Is `t` a member message (the authenticated header)?
    #[must_use]
    pub fn member(t: u8) -> bool {
        matches!(t, DATA | KEEP | LEAVE | KICK | REBIND | TRANSFER)
    }

    /// Is `t` a sealed relay message?
    #[must_use]
    pub fn sealed(t: u8) -> bool {
        matches!(t, DELIVER | KEEP_ACK | PEER | GONE | REBOUND | CREDENTIAL | DRAIN)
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

/// GONE reasons (same numbers as [`mod@peer`] where they overlap).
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
    /// The relay is stopping (restart): RESUME with the latest credential.
    pub const RESTART: u8 = 7;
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
        /// The ciphertext.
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
    /// The MAC (the last 16 bytes).
    pub mac: [u8; 16],
    /// The bytes the MAC covers (everything before it).
    pub authed: &'a [u8],
}

/// The fields of a RESUME (boxed: the largest packet).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Resume {
    /// The relay's cookie for this source address.
    pub cookie: [u8; 16],
    /// The credential.
    pub cred: [u8; CRED_LEN],
    /// The member's Ed25519 identity key.
    pub key: [u8; 32],
    /// The member's ephemeral X25519 public key.
    pub eph: [u8; 32],
    /// Signature over [`resume_signed_bytes`].
    pub sig: [u8; 64],
    /// The roster the credential binds (all zero for a guest).
    pub roster: [u8; ROSTER_LEN],
    /// The key hashes the host kicked ([`super::credential::kicked`]; all zero for a guest).
    pub kicked: [u8; KICKED_LEN],
}

/// A parsed client datagram; borrows from the buffer.
#[derive(Debug, Clone, PartialEq, Eq)]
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
    /// Re-attach with a resume credential ([`super::credential`]).
    Resume(Box<Resume>),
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
    /// Padding is not zero.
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
    match t {
        ty::DATA if buf.len() < DATA_OVERHEAD => return Err(short),
        ty::DATA => {}
        ty::KICK => exact(buf, KICK_LEN)?,
        ty::REBIND => exact(buf, REBIND_LEN)?,
        _ => exact(buf, MEMBER_LEN)?,
    }
    let conn = arr::<16>(buf, 2).ok_or(short)?;
    let counter = u64::from_be_bytes(arr::<8>(buf, 18).ok_or(short)?);
    if counter >= MAX_COUNTER {
        return Err(WireError::Counter);
    }
    let mac_at = buf.len().checked_sub(MAC_LEN).ok_or(short)?;
    let mac = arr::<16>(buf, mac_at).ok_or(short)?;
    let authed = buf.get(..mac_at).ok_or(short)?;
    let op = match t {
        ty::DATA => Op::Data {
            to: *buf.get(MEMBER_PREFIX).ok_or(short)?,
            body: buf.get(DATA_BODY_AT..mac_at).ok_or(short)?,
        },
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
            if buf.get(JOIN_PAD_AT..).ok_or(short)?.iter().any(|&b| b != 0) {
                return Err(WireError::Padding);
            }
            Ok(Packet::Join {
                cookie: arr::<16>(buf, 2).ok_or(short)?,
                ticket: arr::<16>(buf, 18).ok_or(short)?,
                key: arr::<32>(buf, 34).ok_or(short)?,
                eph: arr::<32>(buf, 66).ok_or(short)?,
                sig: arr::<64>(buf, 98).ok_or(short)?,
            })
        }
        ty::RESUME => {
            exact(buf, RESUME_LEN)?;
            let roster = arr::<ROSTER_LEN>(buf, RESUME_ROSTER_AT).ok_or(short)?;
            let kicked = arr::<KICKED_LEN>(buf, RESUME_KICKED_AT).ok_or(short)?;
            if super::credential::roster_entries(&roster).is_none() || super::credential::kicked_entries(&kicked).is_none() {
                return Err(WireError::Padding);
            }
            Ok(Packet::Resume(Box::new(Resume {
                cookie: arr::<16>(buf, 2).ok_or(short)?,
                cred: arr::<CRED_LEN>(buf, 18).ok_or(short)?,
                key: arr::<32>(buf, 18 + CRED_LEN).ok_or(short)?,
                eph: arr::<32>(buf, 50 + CRED_LEN).ok_or(short)?,
                sig: arr::<64>(buf, 82 + CRED_LEN).ok_or(short)?,
                roster,
                kicked,
            })))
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

/// The bytes a RESUME signs.
#[must_use]
pub fn resume_signed_bytes(
    cookie: &[u8; 16],
    cred: &[u8; CRED_LEN],
    eph: &[u8; 32],
    roster: &[u8; ROSTER_LEN],
    kicked: &[u8; KICKED_LEN],
) -> Vec<u8> {
    let mut m = Vec::with_capacity(SIGN_DOMAIN.len() + 2 + 16 + CRED_LEN + 32 + ROSTER_LEN + KICKED_LEN);
    m.extend_from_slice(SIGN_DOMAIN);
    m.push(VERSION);
    m.push(ty::RESUME);
    m.extend_from_slice(cookie);
    m.extend_from_slice(cred);
    m.extend_from_slice(eph);
    m.extend_from_slice(roster);
    m.extend_from_slice(kicked);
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

/// WELCOME, confirmed with a MAC under the connection's down key.
#[must_use]
pub fn welcome(conn: &ConnId, slot: u8, eph: &[u8; 32], down_key: &[u8; 32]) -> Vec<u8> {
    let mut v = msg(ty::WELCOME, WELCOME_LEN);
    v.extend_from_slice(conn);
    v.push(slot);
    v.extend_from_slice(eph);
    let tag = super::session::mac(down_key, &v);
    v.extend_from_slice(&tag);
    v
}

/// REFUSED.
#[must_use]
pub fn refused() -> Vec<u8> {
    msg(ty::REFUSED, 2)
}

/// A sealed message: `version, t, rctr, parts..., mac` under the down `key`.
#[must_use]
pub fn sealed(key: &[u8; 32], t: u8, rctr: u64, parts: &[&[u8]]) -> Vec<u8> {
    let n: usize = parts.iter().map(|p| p.len()).sum();
    let mut v = msg(t, SEALED_PREFIX + n + MAC_LEN);
    v.extend_from_slice(&rctr.to_be_bytes());
    for p in parts {
        v.extend_from_slice(p);
    }
    let tag = super::session::mac(key, &v);
    v.extend_from_slice(&tag);
    v
}

/// KEEP_ACK.
#[must_use]
pub fn keep_ack(key: &[u8; 32], rctr: u64) -> Vec<u8> {
    sealed(key, ty::KEEP_ACK, rctr, &[])
}

/// DELIVER.
#[must_use]
pub fn deliver(key: &[u8; 32], rctr: u64, from: u8, counter: u64, body: &[u8]) -> Vec<u8> {
    sealed(key, ty::DELIVER, rctr, &[&[from], &counter.to_be_bytes(), body])
}

/// PEER.
#[must_use]
pub fn peer(key: &[u8; 32], rctr: u64, slot: u8, event: u8, key_hash: &[u8; 32]) -> Vec<u8> {
    sealed(key, ty::PEER, rctr, &[&[slot, event], key_hash])
}

/// GONE.
#[must_use]
pub fn gone(key: &[u8; 32], rctr: u64, reason: u8) -> Vec<u8> {
    sealed(key, ty::GONE, rctr, &[&[reason]])
}

/// REBOUND.
#[must_use]
pub fn rebound(key: &[u8; 32], rctr: u64, conn: &ConnId) -> Vec<u8> {
    sealed(key, ty::REBOUND, rctr, &[conn])
}

/// CREDENTIAL.
#[must_use]
pub fn credential(key: &[u8; 32], rctr: u64, cred: &[u8; CRED_LEN], roster: &[u8; ROSTER_LEN]) -> Vec<u8> {
    sealed(key, ty::CREDENTIAL, rctr, &[cred, roster])
}

/// DRAIN: the relay stops in about `secs` seconds.
#[must_use]
pub fn drain(key: &[u8; 32], rctr: u64, secs: u16) -> Vec<u8> {
    sealed(key, ty::DRAIN, rctr, &[&secs.to_be_bytes()])
}

/// Client side (tests, load tests and the reference for the game client): encoders for the
/// client's messages, MAC'd with the up key, and [`client::Inbound`], which checks the relay's
/// sealed messages (down key MAC in constant time, then the replay window).
pub mod client {
    use super::super::replay::ReplayWindow;
    use super::super::session::{Transcript, down_key, mac, mac_key, mac_ok, x25519};
    use super::{
        CRED_LEN, CREDENTIAL_LEN, KICKED_LEN, ConnId, DELIVER_OVERHEAD, DRAIN_LEN, GONE_LEN, HELLO_LEN, JOIN_LEN, KEEP_ACK_LEN,
        MAC_LEN, MAX_COUNTER, MAX_DATAGRAM, PEER_LEN, REBOUND_LEN, RESUME_LEN, ROSTER_LEN, SEALED_PREFIX, VERSION,
        WELCOME_LEN, WELCOME_MAC_AT, arr, ty,
    };

    /// A joined connection as the client sees it.
    #[derive(Debug, Clone)]
    pub struct Session {
        /// Connection id.
        pub conn: ConnId,
        /// Slot.
        pub slot: u8,
        /// Up key (MACs of the client's messages).
        pub up: [u8; 32],
        /// The check of the relay's sealed messages (down key).
        pub inbound: Inbound,
    }

    /// Accept a WELCOME for the JOIN the client sent (`cookie`, `ticket`, its ephemeral secret
    /// `eph_secret` and public `eph`): parse, X25519 with the relay's ephemeral key, derive both
    /// keys and check the WELCOME MAC (constant time). `None`: not the answer to this JOIN.
    #[must_use]
    pub fn accept_welcome(
        d: &[u8],
        cookie: &[u8; 16],
        ticket: &[u8; 16],
        eph_secret: &[u8; 32],
        eph: &[u8; 32],
    ) -> Option<Session> {
        if d.len() != WELCOME_LEN || d.first() != Some(&VERSION) || d.get(1) != Some(&ty::WELCOME) {
            return None;
        }
        let conn = arr::<16>(d, 2)?;
        let slot = *d.get(18)?;
        let relay_eph = arr::<32>(d, 19)?;
        let shared = x25519(eph_secret, &relay_eph)?;
        let t = Transcript { cookie, ticket, client_eph: eph, relay_eph: &relay_eph, conn: &conn, slot };
        let down = down_key(&shared, &t);
        if !mac_ok(&down, d.get(..WELCOME_MAC_AT)?, &arr::<16>(d, WELCOME_MAC_AT)?) {
            return None;
        }
        Some(Session { conn, slot, up: mac_key(&shared, &t), inbound: Inbound::new(down) })
    }

    /// HELLO, padded to [`HELLO_LEN`].
    #[must_use]
    pub fn hello() -> Vec<u8> {
        let mut v = vec![VERSION, ty::HELLO];
        v.resize(HELLO_LEN, 0);
        v
    }

    /// JOIN, padded to [`JOIN_LEN`].
    #[must_use]
    pub fn join(cookie: &[u8; 16], ticket: &[u8; 16], key: &[u8; 32], eph: &[u8; 32], sig: &[u8; 64]) -> Vec<u8> {
        let mut v = Vec::with_capacity(JOIN_LEN);
        v.push(VERSION);
        v.push(ty::JOIN);
        for p in [&cookie[..], &ticket[..], &key[..], &eph[..], &sig[..]] {
            v.extend_from_slice(p);
        }
        v.resize(JOIN_LEN, 0);
        v
    }

    /// RESUME with a credential, the roster it binds and the host's kicked list (both all zero
    /// for a guest). The KDF transcript's `ticket` of a resumed connection is the credential's
    /// MAC (its last 16 bytes): pass that to [`accept_welcome`].
    #[allow(clippy::too_many_arguments)]
    #[must_use]
    pub fn resume(
        cookie: &[u8; 16],
        cred: &[u8; CRED_LEN],
        key: &[u8; 32],
        eph: &[u8; 32],
        sig: &[u8; 64],
        roster: &[u8; ROSTER_LEN],
        kicked: &[u8; KICKED_LEN],
    ) -> Vec<u8> {
        let mut v = Vec::with_capacity(RESUME_LEN);
        v.push(VERSION);
        v.push(ty::RESUME);
        for p in [&cookie[..], &cred[..], &key[..], &eph[..], &sig[..], &roster[..], &kicked[..]] {
            v.extend_from_slice(p);
        }
        v
    }

    /// The transcript `ticket` of a RESUME: the credential's MAC.
    #[must_use]
    pub fn resume_ticket(cred: &[u8; CRED_LEN]) -> [u8; 16] {
        arr::<16>(cred, super::super::credential::CRED_MAC_AT).unwrap_or([0; 16])
    }

    /// A member message of type `t`: `fields` and `body` after the counter, then the MAC over
    /// everything.
    #[must_use]
    pub fn member(key: &[u8; 32], t: u8, conn: &ConnId, counter: u64, fields: &[u8], body: &[u8]) -> Vec<u8> {
        let mut v = vec![VERSION, t];
        v.extend_from_slice(conn);
        v.extend_from_slice(&counter.to_be_bytes());
        v.extend_from_slice(fields);
        v.extend_from_slice(body);
        let tag = mac(key, &v);
        v.extend_from_slice(&tag);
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

    /// A relay message the client accepted.
    #[derive(Debug, Clone, PartialEq, Eq)]
    pub enum Relayed {
        /// A forwarded game packet.
        Deliver {
            /// Sender's slot.
            from: u8,
            /// Sender's counter.
            counter: u64,
            /// Ciphertext.
            body: Vec<u8>,
        },
        /// Keep-alive answer.
        KeepAck,
        /// A member event.
        Peer {
            /// The member's slot.
            slot: u8,
            /// [`mod@super::peer`] event.
            event: u8,
            /// The member's key hash.
            key_hash: [u8; 32],
        },
        /// Out of the room ([`mod@super::gone`] reason).
        Gone(u8),
        /// The connection moved.
        Rebound(ConnId),
        /// A fresh resume credential and its roster: keep the newest (highest expiry) only.
        Credential {
            /// The credential.
            cred: [u8; CRED_LEN],
            /// The roster it binds.
            roster: [u8; ROSTER_LEN],
        },
        /// The relay stops in about this many seconds.
        Drain(u16),
    }

    /// The client's check of sealed relay messages for one connection.
    #[derive(Debug, Clone)]
    pub struct Inbound {
        key: [u8; 32],
        window: ReplayWindow,
    }

    impl Inbound {
        /// With the connection's down key.
        #[must_use]
        pub fn new(down_key: [u8; 32]) -> Self {
            Self { key: down_key, window: ReplayWindow::new(1024) }
        }

        /// Check and parse a sealed message: exact length, MAC (constant time), then the relay
        /// counter (once each, 1024 back, at most 2^20 ahead). `None`: drop it.
        pub fn open(&mut self, d: &[u8]) -> Option<Relayed> {
            if d.len() > MAX_DATAGRAM || d.first() != Some(&VERSION) {
                return None;
            }
            let t = *d.get(1)?;
            let ok_len = match t {
                ty::DELIVER => d.len() >= DELIVER_OVERHEAD,
                ty::KEEP_ACK => d.len() == KEEP_ACK_LEN,
                ty::PEER => d.len() == PEER_LEN,
                ty::GONE => d.len() == GONE_LEN,
                ty::REBOUND => d.len() == REBOUND_LEN,
                ty::CREDENTIAL => d.len() == CREDENTIAL_LEN,
                ty::DRAIN => d.len() == DRAIN_LEN,
                _ => false,
            };
            if !ok_len {
                return None;
            }
            let mac_at = d.len().checked_sub(MAC_LEN)?;
            let tag = arr::<16>(d, mac_at)?;
            if !mac_ok(&self.key, d.get(..mac_at)?, &tag) {
                return None;
            }
            let rctr = u64::from_be_bytes(arr::<8>(d, 2)?);
            if rctr >= MAX_COUNTER || !self.window.accept(rctr) {
                return None;
            }
            let f = SEALED_PREFIX;
            Some(match t {
                ty::DELIVER => Relayed::Deliver {
                    from: *d.get(f)?,
                    counter: u64::from_be_bytes(arr::<8>(d, f + 1)?),
                    body: d.get(f + 9..mac_at)?.to_vec(),
                },
                ty::KEEP_ACK => Relayed::KeepAck,
                ty::PEER => Relayed::Peer { slot: *d.get(f)?, event: *d.get(f + 1)?, key_hash: arr::<32>(d, f + 2)? },
                ty::GONE => Relayed::Gone(*d.get(f)?),
                ty::CREDENTIAL => Relayed::Credential { cred: arr::<CRED_LEN>(d, f)?, roster: arr::<ROSTER_LEN>(d, f + CRED_LEN)? },
                ty::DRAIN => Relayed::Drain(u16::from_be_bytes(arr::<2>(d, f)?)),
                _ => Relayed::Rebound(arr::<16>(d, f)?),
            })
        }
    }
}

#[cfg(test)]
mod tests {
    use super::client::{Inbound, Relayed};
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
        let mut jd = j.clone();
        jd[JOIN_LEN - 1] = 1;
        assert_eq!(parse(&jd), Err(WireError::Padding));
        let k = [9u8; 32];
        let d = client::data(&k, &[7; 16], 42, 0, b"xyz");
        let Ok(Packet::Member(m)) = parse(&d) else { panic!() };
        assert_eq!((m.conn, m.counter, m.op), ([7; 16], 42, Op::Data { to: 0, body: b"xyz" }));
        assert_eq!(m.authed, &d[..d.len() - MAC_LEN], "the MAC covers the body too");
        assert_eq!(&m.mac[..], &d[d.len() - MAC_LEN..]);
        assert_eq!(parse(&d[..DATA_OVERHEAD - 1]), Err(WireError::TooShort));
        assert!(matches!(parse(&d[..DATA_OVERHEAD]), Ok(Packet::Member(_))), "an empty body parses");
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
        let k = [1u8; 32];
        assert_eq!(cookie(&[0; 16]).len(), COOKIE_LEN);
        assert_eq!(welcome(&[0; 16], 1, &[0; 32], &k).len(), WELCOME_LEN);
        assert_eq!(refused().len(), 2);
        assert_eq!(rebound(&k, 1, &[0; 16]).len(), REBOUND_LEN);
        assert_eq!(keep_ack(&k, 1).len(), KEEP_ACK_LEN);
        assert_eq!(peer(&k, 1, 1, peer::JOINED, &[0; 32]).len(), PEER_LEN);
        assert_eq!(gone(&k, 1, gone::CLOSED).len(), GONE_LEN);
        assert_eq!(deliver(&k, 1, 1, 2, b"ab").len(), DELIVER_OVERHEAD + 2);
        assert_eq!((JOIN_LEN, WELCOME_LEN + 3 * PEER_LEN), (248, 247));
    }

    #[test]
    fn inbound_checks_mac_and_counter() {
        let (k, other) = ([1u8; 32], [2u8; 32]);
        let mut rx = Inbound::new(k);
        assert_eq!(rx.open(&gone(&other, 1, gone::KICKED)), None, "another key");
        let mut flipped = peer(&k, 1, 2, peer::LEFT, &[3; 32]);
        flipped[11] = peer::KICKED;
        assert_eq!(rx.open(&flipped), None, "altered event");
        let p = peer(&k, 1, 2, peer::LEFT, &[3; 32]);
        assert_eq!(rx.open(&p), Some(Relayed::Peer { slot: 2, event: peer::LEFT, key_hash: [3; 32] }));
        assert_eq!(rx.open(&p), None, "replayed");
        assert_eq!(
            rx.open(&deliver(&k, 3, 1, 9, b"ct")),
            Some(Relayed::Deliver { from: 1, counter: 9, body: b"ct".to_vec() })
        );
        assert_eq!(rx.open(&keep_ack(&k, 2)), Some(Relayed::KeepAck), "reordered within the window");
        assert_eq!(rx.open(&rebound(&k, 4, &[5; 16])), Some(Relayed::Rebound([5; 16])));
        assert_eq!(rx.open(&gone(&k, 5, gone::CLOSED)), Some(Relayed::Gone(gone::CLOSED)));
        assert_eq!(rx.open(&gone(&k, 5 + (1 << 21), gone::CLOSED)), None, "too far ahead");
        assert_eq!(rx.open(&refused()), None, "REFUSED is not sealed");
    }
}
