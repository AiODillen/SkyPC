//! A relayed room: its members by slot and its bandwidth budget.
//!
//! Budget: a token bucket of `relay_room_bytes_per_s` (32 KiB/s) holding `relay_room_bucket_bytes`
//! (64 KiB, so ordinary jitter never needs more), and a reserve of `relay_room_burst_bytes`
//! (512 KiB, a save) that exists only after the host announced a transfer (TRANSFER, at most one
//! per `relay_transfer_interval_s`); an announce sets the reserve to its full size, nothing else
//! refills it. Only the host's packets may draw on the reserve, and only once the bucket is
//! empty. A forwarded datagram costs its DELIVER length plus the IP and UDP headers of each
//! recipient ([`overhead`]), so fan-out counts.
use std::net::SocketAddr;

use crate::limits::TokenBucket;

use super::wire::ConnId;

/// IPv4 + UDP headers.
pub const UDP_OVERHEAD_V4: usize = 28;
/// IPv6 + UDP headers.
pub const UDP_OVERHEAD_V6: usize = 48;

/// Header bytes the network adds to a datagram to `dst`.
#[must_use]
pub fn overhead(dst: &SocketAddr) -> usize {
    match dst {
        SocketAddr::V4(_) => UDP_OVERHEAD_V4,
        SocketAddr::V6(v6) if v6.ip().to_ipv4_mapped().is_some() => UDP_OVERHEAD_V4,
        SocketAddr::V6(_) => UDP_OVERHEAD_V6,
    }
}

/// The budget numbers of a room.
#[derive(Debug, Clone, Copy)]
pub struct Budget {
    /// Sustained bytes per second.
    pub rate: u32,
    /// Bucket size, bytes.
    pub bucket: u32,
    /// Reserve after an announce, bytes.
    pub reserve: u32,
    /// Least time between two announces, milliseconds.
    pub announce_every_ms: u64,
}

/// One room as the relay holds it.
pub struct RelayRoom {
    members: Vec<Option<ConnId>>,
    bucket: TokenBucket,
    reserve: u64,
    budget: Budget,
    announced: Option<u64>,
    /// When `take_kicks` was last polled, milliseconds.
    pub last_poll: u64,
    /// The finder room's guest slots (for resume credentials).
    pub guests: u8,
    /// The finder room was made for a listing (the credential's flag).
    pub listing: bool,
}

impl RelayRoom {
    /// An empty room of `players` slots.
    #[must_use]
    pub fn new(players: u8, budget: Budget, now: u64) -> Self {
        Self {
            members: vec![None; usize::from(players)],
            bucket: TokenBucket::new(f64::from(budget.rate), f64::from(budget.bucket)),
            reserve: 0,
            budget,
            announced: None,
            last_poll: now,
            guests: players.saturating_sub(1),
            listing: false,
        }
    }

    /// The connection at `slot`.
    #[must_use]
    pub fn at(&self, slot: u8) -> Option<ConnId> {
        self.members.get(usize::from(slot)).copied().flatten()
    }

    /// Put `conn` at `slot`; false if the slot does not exist.
    pub fn put(&mut self, slot: u8, conn: ConnId) -> bool {
        match self.members.get_mut(usize::from(slot)) {
            Some(s) => {
                *s = Some(conn);
                true
            }
            None => false,
        }
    }

    /// Empty `slot` if it holds `conn`.
    pub fn clear(&mut self, slot: u8, conn: &ConnId) {
        if let Some(s) = self.members.get_mut(usize::from(slot))
            && s.as_ref() == Some(conn)
        {
            *s = None;
        }
    }

    /// `(slot, conn)` of every member.
    #[must_use]
    pub fn members(&self) -> Vec<(u8, ConnId)> {
        self.members
            .iter()
            .enumerate()
            .filter_map(|(i, c)| Some((u8::try_from(i).ok()?, (*c)?)))
            .collect()
    }

    /// No member left.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.members.iter().all(Option::is_none)
    }

    /// The host announced a transfer: the reserve is full again. False (nothing changes) within
    /// `announce_every_ms` of the last announce.
    pub fn announce(&mut self, now: u64) -> bool {
        if self.announced.is_some_and(|t| now.saturating_sub(t) < self.budget.announce_every_ms) {
            return false;
        }
        self.announced = Some(now);
        self.reserve = u64::from(self.budget.reserve);
        true
    }

    /// Reserve bytes left.
    #[must_use]
    pub fn reserve_left(&self) -> u64 {
        self.reserve
    }

    /// Take `cost` bytes: from the bucket if `share_ok` (the sender is within its share), else
    /// or when the bucket is empty from the reserve if `may_reserve` (the host). All or nothing.
    pub fn charge(&mut self, now: u64, cost: usize, share_ok: bool, may_reserve: bool) -> bool {
        let cost = u64::try_from(cost).unwrap_or(u64::MAX);
        #[allow(clippy::cast_precision_loss)]
        if share_ok && self.bucket.take(now, cost as f64) {
            return true;
        }
        if may_reserve && self.reserve >= cost {
            self.reserve -= cost;
            return true;
        }
        false
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const B: Budget = Budget { rate: 1000, bucket: 2000, reserve: 5000, announce_every_ms: 30_000 };

    #[test]
    fn reserve_only_after_announce_and_only_for_the_host() {
        let mut r = RelayRoom::new(4, B, 0);
        assert!(r.charge(0, 2000, true, true));
        assert!(!r.charge(0, 1, true, true), "no reserve without an announce");
        assert!(r.announce(0));
        assert!(!r.charge(0, 1000, true, false), "a guest never draws on it");
        assert!(r.charge(0, 5000, true, true));
        assert!(!r.charge(0, 1, true, true));
        assert!(!r.announce(29_999), "one announce per 30 s");
        assert!(r.charge(1000, 1000, true, false), "the bucket refills");
        assert!(!r.charge(1000, 1, false, false), "over its share: no bucket");
        assert!(r.announce(30_000));
        assert_eq!(r.reserve_left(), 5000, "an announce sets, never adds");
    }

    #[test]
    fn slots_and_overheads() {
        let mut r = RelayRoom::new(4, B, 0);
        assert!(r.put(3, [1; 16]) && !r.put(4, [1; 16]));
        assert_eq!(r.members(), vec![(3, [1; 16])]);
        r.clear(3, &[2; 16]);
        assert_eq!(r.at(3), Some([1; 16]));
        r.clear(3, &[1; 16]);
        assert!(r.is_empty());
        assert_eq!(overhead(&"1.2.3.4:5".parse().unwrap()), 28);
        assert_eq!(overhead(&"[::ffff:1.2.3.4]:5".parse().unwrap()), 28);
        assert_eq!(overhead(&"[2001:db8::1]:5".parse().unwrap()), 48);
    }
}
