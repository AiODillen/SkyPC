//! A relayed room: its members by slot and its bandwidth budget.
//!
//! Budget: a token bucket of `relay_room_bytes_per_s` (32 KiB/s, holding one second) and a
//! one-time reserve of `relay_room_burst_bytes` (512 KiB, sized for a save transfer) that is drawn
//! only when the bucket is empty and never refills. Every forwarded datagram costs its DELIVER
//! length plus [`UDP_OVERHEAD`], times the number of recipients (fan-out counts).
use crate::limits::TokenBucket;

use super::wire::ConnId;

/// Bytes charged per forwarded datagram on top of its payload (IPv4 + UDP headers).
pub const UDP_OVERHEAD: usize = 28;

/// One room as the relay holds it.
pub struct RelayRoom {
    members: Vec<Option<ConnId>>,
    bucket: TokenBucket,
    reserve: u64,
    /// When `take_kicks` was last polled, milliseconds.
    pub last_poll: u64,
}

impl RelayRoom {
    /// An empty room of `players` slots.
    #[must_use]
    pub fn new(players: u8, bytes_per_s: u32, reserve: u32, now: u64) -> Self {
        Self {
            members: vec![None; usize::from(players)],
            bucket: TokenBucket::new(f64::from(bytes_per_s), f64::from(bytes_per_s)),
            reserve: u64::from(reserve),
            last_poll: now,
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

    /// Take `cost` bytes from the budget: the bucket first, else the one-time reserve. All or nothing.
    pub fn charge(&mut self, now: u64, cost: usize) -> bool {
        let cost = u64::try_from(cost).unwrap_or(u64::MAX);
        #[allow(clippy::cast_precision_loss)]
        if self.bucket.take(now, cost as f64) {
            return true;
        }
        if self.reserve >= cost {
            self.reserve -= cost;
            return true;
        }
        false
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bucket_then_one_time_reserve() {
        let mut r = RelayRoom::new(4, 1000, 5000, 0);
        assert!(r.charge(0, 1000));
        assert!(r.charge(0, 5000), "reserve");
        assert!(!r.charge(0, 1));
        assert!(r.charge(1000, 1000), "the bucket refills");
        assert!(!r.charge(1000, 1), "the reserve does not");
        assert!(r.put(3, [1; 16]) && !r.put(4, [1; 16]));
        assert_eq!(r.members(), vec![(3, [1; 16])]);
        r.clear(3, &[2; 16]);
        assert_eq!(r.at(3), Some([1; 16]));
        r.clear(3, &[1; 16]);
        assert!(r.is_empty());
    }
}
