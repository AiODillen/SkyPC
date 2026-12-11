//! Token-bucket rate limiting, plain and keyed (memory-bounded).
use std::collections::HashMap;
use std::hash::Hash;
use std::sync::{Mutex, PoisonError};

/// A token bucket refilled continuously at `rate_per_s` up to `burst`.
#[derive(Debug, Clone)]
pub struct TokenBucket {
    rate_per_s: f64,
    burst: f64,
    tokens: f64,
    last_ms: Option<u64>,
}

impl TokenBucket {
    /// A full bucket.
    #[must_use]
    pub fn new(rate_per_s: f64, burst: f64) -> Self {
        Self { rate_per_s, burst, tokens: burst, last_ms: None }
    }

    /// Try to take `cost` tokens at time `now_ms`; false (and nothing taken) if too few.
    pub fn take(&mut self, now_ms: u64, cost: f64) -> bool {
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

struct Entry {
    bucket: TokenBucket,
    seen: u64,
}

struct Inner<K> {
    map: HashMap<K, Entry>,
    seq: u64,
}

/// One token bucket per key, bounded to `max_keys` entries (least recently used evicted).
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
            rate,
            burst,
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
        seen.sort_unstable();
        let cutoff = seen.get(drop_n.saturating_sub(1)).copied().unwrap_or(u64::MAX);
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
}
