//! Sliding replay window (RFC 6479 style): the highest counter seen and a bitmap of the
//! `size` counters below it. A counter is accepted once, and only within the window. A counter
//! more than [`MAX_JUMP`] above the highest is refused (no single packet moves the window far),
//! and sliding clears the bitmap a word at a time (bounded work per packet). The window starts
//! at 0 with 0 taken: counters start at 1 and the jump cap holds from the first packet.

/// The most a counter may be ahead of the highest one seen.
pub const MAX_JUMP: u64 = 1 << 20;

/// A replay window over packet counters.
#[derive(Debug, Clone)]
pub struct ReplayWindow {
    size: u64,
    top: u64,
    bits: Vec<u64>,
}

impl ReplayWindow {
    /// A window of `size` counters (at least 1).
    #[must_use]
    pub fn new(size: u32) -> Self {
        let size = u64::from(size.max(1));
        let words = usize::try_from(size.div_ceil(64)).unwrap_or(1);
        let mut w = Self { size, top: 0, bits: vec![0; words] };
        w.set(0, true);
        w
    }

    fn slot(&self, c: u64) -> (usize, u64) {
        let i = c % self.size;
        (usize::try_from(i / 64).unwrap_or(0), 1u64 << (i % 64))
    }

    fn get(&self, c: u64) -> bool {
        let (w, m) = self.slot(c);
        self.bits.get(w).is_some_and(|x| x & m != 0)
    }

    fn set(&mut self, c: u64, on: bool) {
        let (w, m) = self.slot(c);
        if let Some(x) = self.bits.get_mut(w) {
            if on {
                *x |= m;
            } else {
                *x &= !m;
            }
        }
    }

    /// Clear `count` positions starting at position `pos` (wrapping), a word at a time.
    fn clear(&mut self, mut pos: u64, mut count: u64) {
        while count > 0 {
            let bit = pos % 64;
            let n = (64 - bit).min(count).min(self.size - pos);
            let mask = if n >= 64 { u64::MAX } else { ((1u64 << n) - 1) << bit };
            if let Some(w) = self.bits.get_mut(usize::try_from(pos / 64).unwrap_or(usize::MAX)) {
                *w &= !mask;
            }
            pos = (pos + n) % self.size;
            count -= n;
        }
    }

    /// Accept `counter` if it is new, not older than the window and at most [`MAX_JUMP`] ahead;
    /// false for a repeat, an old one or a jump.
    pub fn accept(&mut self, counter: u64) -> bool {
        let top = self.top;
        if counter > top {
            let d = counter - top;
            if d > MAX_JUMP {
                return false;
            }
            if d >= self.size {
                self.bits.iter_mut().for_each(|x| *x = 0);
            } else {
                self.clear((top + 1) % self.size, d - 1);
            }
            self.set(counter, true);
            self.top = counter;
            return true;
        }
        if top - counter >= self.size || self.get(counter) {
            return false;
        }
        self.set(counter, true);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn replay_window_accepts_reordering_within_1024_and_rejects_duplicates() {
        let mut w = ReplayWindow::new(1024);
        assert!(w.accept(5000));
        assert!(!w.accept(5000), "duplicate");
        // Reordered packets inside the window are accepted once each.
        for c in (3977..5000).rev() {
            assert!(w.accept(c), "{c} is within 1024 of 5000");
        }
        for c in 3977..=5000 {
            assert!(!w.accept(c), "{c} again");
        }
        assert!(!w.accept(3976), "exactly 1024 below the top is outside");
        assert!(!w.accept(0));
    }

    #[test]
    fn replay_window_1024_slides() {
        let mut w = ReplayWindow::new(1024);
        assert!(!w.accept(0), "0 is taken from the start");
        assert!(w.accept(2));
        // Slide by less than the window: 1 is still open, 0 and 2 stay taken.
        assert!(w.accept(1000));
        assert!(w.accept(1));
        assert!(!w.accept(0) && !w.accept(2));
        // Slide so that 1 falls out; 1023 (skipped) is still open.
        assert!(w.accept(1025));
        assert!(!w.accept(1), "1 fell out of the window");
        assert!(w.accept(1023));
        assert!(!w.accept(1000));
        // A jump larger than the window clears everything below.
        assert!(w.accept(1_000_000));
        assert!(!w.accept(1025));
        assert!(w.accept(999_000));
        assert!(!w.accept(998_976));
        assert!(w.accept(998_977));
        // A jump beyond 2^20 is refused and leaves the window where it was.
        assert!(!w.accept(1_000_000 + MAX_JUMP + 1));
        assert!(w.accept(999_999), "the window did not move");
        assert!(w.accept(1_000_000 + MAX_JUMP));
        // Bits reused after the slide do not leak from before: 1_000_000 - 1024 * k positions.
        let mut w = ReplayWindow::new(1024);
        assert!(w.accept(10));
        assert!(w.accept(10 + 1024));
        assert!(!w.accept(10), "old 10 is out of the window, not mistaken for new");
        assert!(w.accept(11), "11 is within 1024 of 1034");
    }

    #[test]
    fn word_wise_clear_matches_bit_by_bit() {
        // Odd sizes and every slide length against a plain set as the reference.
        for size in [1u32, 63, 64, 65, 100, 1024] {
            let mut w = ReplayWindow::new(size);
            let mut seen = std::collections::BTreeSet::from([0u64]);
            let mut top = 0u64;
            let mut x = 7u64;
            for _ in 0..3000 {
                x = x.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
                let c = (top + 40).saturating_sub(x % 120);
                let fresh = !seen.contains(&c) && (c > top || top - c < u64::from(size));
                assert_eq!(w.accept(c), fresh, "size {size} counter {c} top {top}");
                if fresh {
                    seen.insert(c);
                    top = top.max(c);
                }
            }
        }
    }

    #[test]
    fn first_counter_is_capped_too() {
        let mut w = ReplayWindow::new(1024);
        assert!(!w.accept(MAX_JUMP + 1), "no packet sets the top far away, not even the first");
        assert!(w.accept(1));
        assert!(w.accept(MAX_JUMP + 1));
    }

    #[test]
    fn tiny_windows_work() {
        let mut w = ReplayWindow::new(0);
        assert!(w.accept(3));
        assert!(!w.accept(3));
        assert!(!w.accept(2));
        assert!(w.accept(4));
    }
}
