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

/// A time this many seconds (or less) behind the window is a stale reading and counts in the
/// current window; further back, the wall clock was stepped and the window restarts.
pub const BACKWARD_STEP_S: u64 = 30;

struct Sketch {
    counts: Vec<u16>,
    second: u64,
    limit: u16,
}

impl Sketch {
    fn new(limit_per_s: u32) -> Self {
        Self { counts: vec![0; SLOTS], second: 0, limit: clamp16(limit_per_s) }
    }

    fn roll(&mut self, now_ms: u64) {
        let s = now_ms / 1000;
        if s != self.second {
            self.second = s;
            self.counts.iter_mut().for_each(|c| *c = 0);
        }
    }

    /// The count of a source: the smaller of its two counters (count-min).
    fn count(&self, [i, j]: [usize; 2]) -> u16 {
        let c = |k: usize| self.counts.get(k).copied().unwrap_or(u16::MAX);
        c(i).min(c(j))
    }

    fn bump(&mut self, idx: [usize; 2]) {
        for k in idx {
            if let Some(c) = self.counts.get_mut(k) {
                *c = c.saturating_add(1);
            }
        }
    }

    fn unbump(&mut self, idx: [usize; 2]) {
        for k in idx {
            if let Some(c) = self.counts.get_mut(k) {
                *c = c.saturating_sub(1);
            }
        }
    }
}

fn clamp16(v: u32) -> u16 {
    u16::try_from(v).unwrap_or(u16::MAX)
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
///
/// Each prefix maps to two counters of its tier (two halves of one keyed 64-bit hash) and
/// counts as the smaller of the two (count-min): an innocent prefix is limited early only if
/// both of its counters are shared with busy prefixes.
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

    fn index(&self, k: u128) -> [usize; 2] {
        let h = self.hasher.hash_one(k);
        let slot = |x: u64| usize::try_from(x % SLOTS as u64).unwrap_or(0);
        [slot(h), slot(h >> 32)]
    }

    fn indices(&self, ip: IpAddr) -> [[usize; 2]; 3] {
        prefixes(ip).map(|k| self.index(k))
    }

    /// Move the window to `now_ms`'s second; only forward: a `now_ms` from an earlier second
    /// (taken before an await) never clears the current counts. A time more than
    /// [`BACKWARD_STEP_S`] behind the window is a stepped wall clock, not a stale reading: the
    /// window restarts there (otherwise it would stay frozen until real time caught up).
    fn roll(&mut self, now_ms: u64) {
        let s = now_ms / 1000;
        for t in &mut self.tiers {
            if s > t.second || s.saturating_add(BACKWARD_STEP_S) < t.second {
                t.roll(now_ms);
            }
        }
    }

    /// The current second of the window.
    fn second(&self) -> u64 {
        self.tiers.first().map_or(0, |t| t.second)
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
        self.has_room_with(ip, now_ms, None, true)
    }

    /// As [`SourceLimit::has_room`], with the fine tier's limit replaced by `fine_limit` (if
    /// given) and the coarse and wide tiers checked only if `coarse`.
    pub fn has_room_with(&mut self, ip: IpAddr, now_ms: u64, fine_limit: Option<u32>, coarse: bool) -> bool {
        self.roll(now_ms);
        let idx = self.indices(ip);
        self.tiers.iter().zip(idx).enumerate().all(|(n, (t, i))| {
            let limit = match (n, fine_limit) {
                (0, Some(f)) => clamp16(f),
                (0, None) => t.limit,
                _ if !coarse => return true,
                _ => t.limit,
            };
            t.count(i) < limit
        })
    }

    /// Count one event of `ip` (whether or not it had room) in the current window, or in
    /// `now_ms`'s second if that is later. Returns the second it was counted in (for
    /// [`SourceLimit::refund`]).
    pub fn charge(&mut self, ip: IpAddr, now_ms: u64) -> u64 {
        self.roll(now_ms);
        let idx = self.indices(ip);
        for (t, i) in self.tiers.iter_mut().zip(idx) {
            t.bump(i);
        }
        self.second()
    }

    /// Take back a charge of `ip` made in `second` (saturating); nothing if the window has
    /// moved on since.
    pub fn refund(&mut self, ip: IpAddr, second: u64) {
        if second != self.second() {
            return;
        }
        let idx = self.indices(ip);
        for (t, i) in self.tiers.iter_mut().zip(idx) {
            t.unbump(i);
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
    fn a_stale_charge_never_wipes_the_current_second() {
        let mut l = SourceLimit::new(3, 100, 100);
        let a: IpAddr = "198.51.100.7".parse().unwrap();
        let b: IpAddr = "203.0.113.9".parse().unwrap();
        for _ in 0..3 {
            l.charge(a, 2000);
        }
        assert!(!l.has_room(a, 2000));
        // A charge stamped in an earlier second (taken before an await) arrives late.
        l.charge(b, 1500);
        assert!(!l.has_room(a, 2000), "the stale charge must not reset the window");
        assert!(!l.has_room(a, 1999), "a stale check neither");
        assert!(l.has_room(a, 3000), "the next second");
    }

    #[test]
    fn a_backward_clock_step_over_30_s_starts_a_new_window() {
        let mut l = SourceLimit::new(2, 100, 100);
        let a: IpAddr = "198.51.100.7".parse().unwrap();
        let t = 100_000;
        l.charge(a, t);
        l.charge(a, t);
        assert!(!l.has_room(a, t));
        assert!(!l.has_room(a, t - 30_000), "a step back of 30 s or less: the window stays");
        assert!(l.has_room(a, t - 31_000), "more than 30 s back: the clock was stepped, a new window");
        l.charge(a, t - 31_000);
        l.charge(a, t - 31_000);
        assert!(!l.has_room(a, t - 30_900), "and it counts again from there");
    }

    #[test]
    fn refund_only_in_the_charged_second() {
        let mut l = SourceLimit::new(2, 100, 100);
        let a: IpAddr = "198.51.100.7".parse().unwrap();
        let s = l.charge(a, 5000);
        l.charge(a, 5100);
        assert!(!l.has_room(a, 5200));
        l.refund(a, s);
        assert!(l.has_room(a, 5300), "refunded");
        l.refund(a, s);
        l.refund(a, s);
        l.charge(a, 5400);
        l.charge(a, 5500);
        assert!(!l.has_room(a, 5600), "refunds saturate at zero, no credit");
        let t = l.charge(a, 5700);
        let _ = l.has_room(a, 6000);
        l.refund(a, t);
        l.charge(a, 6100);
        l.charge(a, 6200);
        assert!(!l.has_room(a, 6300), "a refund for a past second does nothing");
    }

    #[test]
    fn coarse_tiers_only_when_asked_and_fine_limit_override() {
        let mut l = SourceLimit::new(100, 5, 100);
        let ips: Vec<IpAddr> = (0..10u8).map(|i| IpAddr::V4(std::net::Ipv4Addr::new(198, 51, 100, i))).collect();
        for ip in &ips {
            l.charge(*ip, 0);
        }
        assert!(!l.has_room_with(ips[0], 0, None, true), "the /24 is at 5");
        assert!(l.has_room_with(ips[0], 0, None, false), "coarse tiers off");
        let one: IpAddr = "203.0.113.1".parse().unwrap();
        for _ in 0..100 {
            l.charge(one, 0);
        }
        assert!(!l.has_room_with(one, 0, None, false));
        assert!(l.has_room_with(one, 0, Some(200), false), "a higher fine limit");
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
