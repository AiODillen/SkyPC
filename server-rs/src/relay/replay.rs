//! Sliding replay window (RFC 6479 style): the highest counter seen and a bitmap of the
//! `size` counters below it. A counter is accepted once, and only within the window.

/// A replay window over packet counters.
#[derive(Debug, Clone)]
pub struct ReplayWindow {
    size: u64,
    top: Option<u64>,
    bits: Vec<u64>,
}

impl ReplayWindow {
    /// A window of `size` counters (at least 1).
    #[must_use]
    pub fn new(size: u32) -> Self {
        let size = u64::from(size.max(1));
        let words = usize::try_from(size.div_ceil(64)).unwrap_or(1);
        Self { size, top: None, bits: vec![0; words] }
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

    /// Accept `counter` if it is new and not older than the window; false for a repeat or an old one.
    pub fn accept(&mut self, counter: u64) -> bool {
        let Some(top) = self.top else {
            self.top = Some(counter);
            self.set(counter, true);
            return true;
        };
        if counter > top {
            if counter - top >= self.size {
                self.bits.iter_mut().for_each(|x| *x = 0);
            } else {
                for c in top.saturating_add(1)..counter {
                    self.set(c, false);
                }
            }
            self.set(counter, true);
            self.top = Some(counter);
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
        assert!(w.accept(0));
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
        // Bits reused after the slide do not leak from before: 1_000_000 - 1024 * k positions.
        let mut w = ReplayWindow::new(1024);
        assert!(w.accept(10));
        assert!(w.accept(10 + 1024));
        assert!(!w.accept(10), "old 10 is out of the window, not mistaken for new");
        assert!(w.accept(11), "11 is within 1024 of 1034");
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
