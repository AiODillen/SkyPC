//! Per-source admission before a global cap, without per-address memory: a fixed array of
//! counters indexed by a keyed hash of the source's prefix, reset every second. Three terms: the
//! fine prefix (IPv6 /64, IPv4 /32), a coarse one (IPv6 /48, IPv4 /24) and a wide one (IPv6
//! /32, IPv4 /16), so neither one address, nor an attacker spread over the /64s of one /48, nor
//! one spread over the /48s of one /32 can take the global budget.
//! Collisions only make an innocent source share a counter (it may be limited early); they
//! never let a source past its own limit.
use std::hash::BuildHasher;
use std::net::IpAddr;

/// Counters per sketch.
pub const SLOTS: usize = 1 << 16;

struct Sketch {
    counts: Vec<u16>,
    second: u64,
    limit: u16,
}

impl Sketch {
    fn new(limit_per_s: u32) -> Self {
        Self { counts: vec![0; SLOTS], second: 0, limit: u16::try_from(limit_per_s).unwrap_or(u16::MAX) }
    }

    fn roll(&mut self, now_ms: u64) {
        let s = now_ms / 1000;
        if s != self.second {
            self.second = s;
            self.counts.iter_mut().for_each(|c| *c = 0);
        }
    }

    fn below(&self, i: usize) -> bool {
        self.counts.get(i).is_some_and(|c| *c < self.limit)
    }

    fn bump(&mut self, i: usize) {
        if let Some(c) = self.counts.get_mut(i) {
            *c = c.saturating_add(1);
        }
    }
}

/// The fine, coarse and wide prefixes of an address, as hashable keys.
fn prefixes(ip: IpAddr) -> [u128; 3] {
    let ip = match ip {
        IpAddr::V6(v6) => v6.to_ipv4_mapped().map_or(IpAddr::V6(v6), IpAddr::V4),
        v4 => v4,
    };
    match ip {
        IpAddr::V4(v4) => {
            let x = u128::from(u32::from(v4));
            [x | (1 << 64), (x >> 8) | (2 << 64), (x >> 16) | (5 << 64)]
        }
        IpAddr::V6(v6) => {
            let x = u128::from(v6);
            [(x >> 64) | (3 << 64), (x >> 80) | (4 << 64), (x >> 96) | (6 << 64)]
        }
    }
}

/// Per-source limits (fine, coarse and wide prefix) per second.
pub struct SourceLimit {
    tiers: [Sketch; 3],
    hasher: std::collections::hash_map::RandomState,
}

impl SourceLimit {
    /// `fine_per_s` per /64 (IPv4: /32), `coarse_per_s` per /48 (IPv4: /24), `wide_per_s` per
    /// /32 (IPv4: /16).
    #[must_use]
    pub fn new(fine_per_s: u32, coarse_per_s: u32, wide_per_s: u32) -> Self {
        Self {
            tiers: [Sketch::new(fine_per_s), Sketch::new(coarse_per_s), Sketch::new(wide_per_s)],
            hasher: std::collections::hash_map::RandomState::new(),
        }
    }

    fn index(&self, k: u128) -> usize {
        usize::try_from(self.hasher.hash_one(k) % SLOTS as u64).unwrap_or(0)
    }

    /// Count one request from `ip` at `now_ms`; false (nothing counted) if any of its prefixes
    /// is at its limit this second.
    pub fn allow(&mut self, ip: IpAddr, now_ms: u64) -> bool {
        if !self.has_room(ip, now_ms) {
            return false;
        }
        self.charge(ip, now_ms);
        true
    }

    /// True if every prefix of `ip` is below its limit this second (nothing counted).
    pub fn has_room(&mut self, ip: IpAddr, now_ms: u64) -> bool {
        let idx = prefixes(ip).map(|k| self.index(k));
        for t in &mut self.tiers {
            t.roll(now_ms);
        }
        self.tiers.iter().zip(idx).all(|(t, i)| t.below(i))
    }

    /// Count one event of `ip` at `now_ms` (whether or not it had room).
    pub fn charge(&mut self, ip: IpAddr, now_ms: u64) {
        let idx = prefixes(ip).map(|k| self.index(k));
        for (t, i) in self.tiers.iter_mut().zip(idx) {
            t.roll(now_ms);
            t.bump(i);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fine_and_coarse_limits_per_second() {
        let mut l = SourceLimit::new(3, 5, 1000);
        let a: IpAddr = "2001:db8:1:1::1".parse().unwrap();
        let a2: IpAddr = "2001:db8:1:1::2".parse().unwrap();
        let b: IpAddr = "2001:db8:1:2::1".parse().unwrap();
        assert!((0..3).all(|_| l.allow(a, 0)));
        assert!(!l.allow(a2, 0), "same /64");
        assert!(l.allow(b, 0) && l.allow(b, 0));
        assert!(!l.allow(b, 0), "the /48 is at 5");
        assert!(l.allow("2001:db8:2::1".parse().unwrap(), 0), "another /48");
        assert!(l.allow(a, 1000), "a new second");
        let v4: IpAddr = "198.51.100.7".parse().unwrap();
        let mapped: IpAddr = "::ffff:198.51.100.7".parse().unwrap();
        assert!(l.allow(v4, 1000) && l.allow(mapped, 1000) && l.allow(v4, 1000));
        assert!(!l.allow(mapped, 1000), "the mapped form is the same source");
    }

    #[test]
    fn wide_prefix_bounds_many_48s() {
        let mut l = SourceLimit::new(100, 100, 7);
        let n = (0..50u16).filter(|i| l.allow(IpAddr::V6(std::net::Ipv6Addr::new(0x2001, 0xdb8, *i, 0, 0, 0, 0, 1)), 0)).count();
        assert_eq!(n, 7, "50 /48s of one /32");
        assert!(l.allow("2001:db9::1".parse().unwrap(), 0), "another /32");
        let v4 = (0..50u8).filter(|i| l.allow(IpAddr::V4(std::net::Ipv4Addr::new(198, 51, *i, 1)), 0)).count();
        assert_eq!(v4, 7, "50 /24s of one IPv4 /16");
    }
}
