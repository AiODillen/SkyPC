//! Token-bucket rate limiting, plain and keyed (memory-bounded).
use std::collections::HashMap;
use std::hash::Hash;
use std::sync::{Mutex, PoisonError};

/// Finite and non-negative values pass; anything else becomes 0 (the safe, deny-leaning value).
fn sane(v: f64) -> f64 {
    if v.is_finite() && v >= 0.0 { v } else { 0.0 }
}

/// A token bucket refilled continuously at `rate_per_s` up to `burst`.
#[derive(Debug, Clone)]
pub struct TokenBucket {
    rate_per_s: f64,
    burst: f64,
    tokens: f64,
    last_ms: Option<u64>,
}

impl TokenBucket {
    /// A full bucket. A NaN, infinite or negative `rate_per_s` is clamped to 0 (never refills);
    /// a NaN, infinite or negative `burst` is clamped to 0 (denies everything).
    #[must_use]
    pub fn new(rate_per_s: f64, burst: f64) -> Self {
        let rate_per_s = sane(rate_per_s);
        let burst = sane(burst);
        Self { rate_per_s, burst, tokens: burst, last_ms: None }
    }

    /// Try to take `cost` tokens at time `now_ms`; false (and nothing taken) if too few.
    /// A negative, NaN or infinite `cost` is refused.
    pub fn take(&mut self, now_ms: u64, cost: f64) -> bool {
        if !cost.is_finite() || cost < 0.0 {
            return false;
        }
        if let Some(last) = self.last_ms {
            let dt_s = now_ms.saturating_sub(last) as f64 / 1000.0;
            self.tokens = (self.tokens + dt_s * self.rate_per_s).min(self.burst);
        }
        self.last_ms = Some(self.last_ms.map_or(now_ms, |l| l.max(now_ms)));
        if cost <= self.tokens {
            self.tokens -= cost;
            true
        } else {
            false
        }
    }
}

impl TokenBucket {
    /// Share of the burst available at `now_ms`, 0.0 to 1.0 (refills first; takes nothing).
    pub fn fill(&mut self, now_ms: u64) -> f64 {
        let _ = self.take(now_ms, 0.0);
        if self.burst > 0.0 { self.tokens / self.burst } else { 0.0 }
    }

    /// Give back `amount` tokens taken earlier (capped at the burst); for an all-or-nothing
    /// charge across several buckets. A negative or non-finite amount does nothing.
    pub fn refund(&mut self, amount: f64) {
        if amount.is_finite() && amount > 0.0 {
            self.tokens = (self.tokens + amount).min(self.burst);
        }
    }
}

struct Entry {
    bucket: TokenBucket,
    seen: u64,
}

struct Inner<K> {
    map: HashMap<K, Entry>,
    seq: u64,
}

/// One token bucket per key, bounded to `max_keys` entries (least recently used evicted).
///
/// Eviction resets an evicted key's bucket to full, so an attacker minting many keys can push
/// other keys out and regain their burst. Size `max_keys` well above feasible churn, and apply
/// new-key gating (the new-key wait) wherever keys are free to create.
pub struct KeyedLimiter<K: Hash + Eq> {
    rate: f64,
    burst: f64,
    max_keys: usize,
    inner: Mutex<Inner<K>>,
}

impl<K: Hash + Eq + Clone> KeyedLimiter<K> {
    /// A limiter giving every key its own bucket of `rate` tokens/s and `burst` capacity.
    #[must_use]
    pub fn new(rate: f64, burst: f64, max_keys: usize) -> Self {
        Self {
            rate: sane(rate),
            burst: sane(burst),
            max_keys: max_keys.max(1),
            inner: Mutex::new(Inner { map: HashMap::new(), seq: 0 }),
        }
    }

    /// Take `cost` tokens from `key`'s bucket at `now_ms`.
    pub fn allow(&self, key: &K, now_ms: u64, cost: f64) -> bool {
        let mut g = self.inner.lock().unwrap_or_else(PoisonError::into_inner);
        g.seq += 1;
        let seq = g.seq;
        if !g.map.contains_key(key) {
            if g.map.len() >= self.max_keys {
                Self::evict(&mut g.map, self.max_keys);
            }
            g.map.insert(
                key.clone(),
                Entry { bucket: TokenBucket::new(self.rate, self.burst), seen: seq },
            );
        }
        match g.map.get_mut(key) {
            Some(e) => {
                e.seen = seq;
                e.bucket.take(now_ms, cost)
            }
            None => false,
        }
    }

    /// Drop the least recently used tenth (at least one) so eviction cost is amortised.
    fn evict(map: &mut HashMap<K, Entry>, max_keys: usize) {
        let drop_n = (max_keys / 10).max(1);
        let mut seen: Vec<u64> = map.values().map(|e| e.seen).collect();
        let idx = drop_n.saturating_sub(1);
        if idx >= seen.len() {
            map.clear();
            return;
        }
        let (_, cutoff, _) = seen.select_nth_unstable(idx);
        let cutoff = *cutoff;
        map.retain(|_, e| e.seen > cutoff);
    }

    /// Number of tracked keys.
    #[must_use]
    pub fn len(&self) -> usize {
        self.inner.lock().unwrap_or_else(PoisonError::into_inner).map.len()
    }

    /// True when no key is tracked.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bucket_refills_with_time() {
        let mut b = TokenBucket::new(2.0, 4.0);
        assert!(b.take(0, 4.0));
        assert!(!b.take(0, 1.0));
        assert!(!b.take(400, 1.0)); // 0.8 tokens
        assert!(b.take(500, 1.0)); // 1.0 token
        assert!(!b.take(500, 1.0));
        assert!(b.take(60_000, 4.0)); // capped at burst
        assert!(!b.take(60_000, 0.5));
    }

    #[test]
    fn keyed_limiter_caps_memory() {
        let l: KeyedLimiter<u32> = KeyedLimiter::new(1.0, 1.0, 1000);
        for k in 0..100_000u32 {
            assert!(l.allow(&k, u64::from(k), 1.0));
            assert!(l.len() <= 1000);
        }
        assert!(l.len() <= 1000);
        assert!(!l.is_empty());
    }

    #[test]
    fn shared_ipv4_gets_loose_ceiling_but_distinct_keys_are_independent() {
        // A shared IPv4 (CGNAT) key gets a loose burst; a tight one would starve its users.
        let l: KeyedLimiter<String> = KeyedLimiter::new(1.0, 100.0, 10);
        let shared = "203.0.113.0".to_string();
        let other = "198.51.100.7".to_string();
        let ok = (0..150).filter(|_| l.allow(&shared, 0, 1.0)).count();
        assert_eq!(ok, 100);
        assert!(!l.allow(&shared, 0, 1.0));
        assert!(l.allow(&other, 0, 1.0));
    }

    #[test]
    fn evict_is_bounded_and_fast_at_scale() {
        let l: KeyedLimiter<u32> = KeyedLimiter::new(1.0, 1.0, 100_000);
        let start = std::time::Instant::now();
        for k in 0..200_000u32 {
            l.allow(&k, 0, 1.0);
        }
        assert!(l.len() <= 100_000);
        assert!(start.elapsed() < std::time::Duration::from_secs(10));
    }

    #[test]
    fn refund_gives_back_up_to_the_burst() {
        let mut b = TokenBucket::new(0.0, 10.0);
        assert!(b.take(0, 8.0));
        b.refund(5.0);
        assert!(b.take(0, 7.0));
        b.refund(100.0);
        b.refund(f64::NAN);
        assert!(b.take(0, 10.0) && !b.take(0, 0.5));
    }

    #[test]
    fn bad_cost_is_refused_and_takes_nothing() {
        let mut b = TokenBucket::new(1.0, 2.0);
        assert!(!b.take(0, -1.0));
        assert!(!b.take(0, f64::NAN));
        assert!(!b.take(0, f64::INFINITY));
        assert!(b.take(0, 2.0));
    }

    #[test]
    fn bad_params_are_clamped_to_safe_values() {
        let mut b = TokenBucket::new(f64::NAN, 5.0);
        assert!(b.take(0, 5.0));
        assert!(!b.take(60_000, 1.0)); // rate clamped to 0: never refills
        let mut b = TokenBucket::new(-3.0, 5.0);
        assert!(b.take(0, 5.0));
        assert!(!b.take(60_000, 1.0));
        let mut b = TokenBucket::new(f64::INFINITY, 5.0);
        assert!(b.take(0, 5.0));
        assert!(!b.take(60_000, 1.0));
        for burst in [f64::NAN, f64::INFINITY, -1.0] {
            let mut b = TokenBucket::new(10.0, burst);
            assert!(!b.take(0, 0.5));
            assert!(!b.take(60_000, 0.5)); // burst clamped to 0: deny all
        }
        let l: KeyedLimiter<u8> = KeyedLimiter::new(f64::NAN, f64::NAN, 4);
        assert!(!l.allow(&1, 0, 1.0));
        assert!(!l.allow(&1, 60_000, 1.0));
    }
}
