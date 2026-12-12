//! Stateless cookies: proof that a sender can receive at its source address.
//!
//! `cookie = HMAC-SHA256(secret, "SKYPC-COOKIE\0" || window u64 || ip 16 || port u16)[..16]`, the
//! IP as 16 bytes (IPv4 as `::ffff:a.b.c.d`), `window = now_ms / 60000`. The secret is random,
//! made per 60 s window and kept in memory only; the previous window's secret is still accepted,
//! so a cookie lives 60 to 120 s. A restart (or a gap of more than one window) forgets every
//! secret: old cookies fail and clients send HELLO again. Comparison is constant time.
use std::net::{IpAddr, SocketAddr};

use hmac::{Hmac, KeyInit, Mac};
use rand::Rng;
use sha2::Sha256;

type HmacSha256 = Hmac<Sha256>;

/// Length of one cookie window, milliseconds.
pub const WINDOW_MS: u64 = 60_000;
const DOMAIN: &[u8] = b"SKYPC-COOKIE\0";

/// Cookie construction.
pub struct Cookie;

impl Cookie {
    fn mac(secret: &[u8; 32], addr: &SocketAddr, window: u64) -> Option<HmacSha256> {
        let mut m = <HmacSha256 as KeyInit>::new_from_slice(secret).ok()?;
        let ip = match addr.ip() {
            IpAddr::V4(v4) => v4.to_ipv6_mapped(),
            IpAddr::V6(v6) => v6,
        };
        m.update(DOMAIN);
        m.update(&window.to_be_bytes());
        m.update(&ip.octets());
        m.update(&addr.port().to_be_bytes());
        Some(m)
    }

    /// The cookie of `addr` in `window` under `secret`.
    #[must_use]
    pub fn make(secret: &[u8; 32], addr: &SocketAddr, window: u64) -> [u8; 16] {
        let mut out = [0u8; 16];
        if let Some(m) = Self::mac(secret, addr, window) {
            let tag = m.finalize().into_bytes();
            for (o, t) in out.iter_mut().zip(tag.iter()) {
                *o = *t;
            }
        }
        out
    }

    /// Does `cookie` belong to `addr` in `window` under `secret`? Constant time.
    #[must_use]
    pub fn check(secret: &[u8; 32], addr: &SocketAddr, window: u64, cookie: &[u8; 16]) -> bool {
        Self::mac(secret, addr, window).is_some_and(|m| m.verify_truncated_left(cookie).is_ok())
    }
}

fn random32() -> [u8; 32] {
    let mut b = [0u8; 32];
    rand::rng().fill_bytes(&mut b);
    b
}

/// The current and previous window's secrets.
pub struct CookieKeys {
    cur: (u64, [u8; 32]),
    prev: Option<(u64, [u8; 32])>,
}

impl CookieKeys {
    /// Fresh random secrets for the window of `now_ms`.
    #[must_use]
    pub fn new(now_ms: u64) -> Self {
        Self { cur: (now_ms / WINDOW_MS, random32()), prev: None }
    }

    /// Move to the window of `now_ms`: one window on keeps the old secret as previous; a longer
    /// gap forgets it. A clock that went back keeps the current secrets.
    pub fn rotate(&mut self, now_ms: u64) {
        let w = now_ms / WINDOW_MS;
        if w <= self.cur.0 {
            return;
        }
        self.prev = (w == self.cur.0.saturating_add(1)).then_some(self.cur);
        self.cur = (w, random32());
    }

    /// A cookie for `addr` now.
    pub fn issue(&mut self, addr: &SocketAddr, now_ms: u64) -> [u8; 16] {
        self.rotate(now_ms);
        Cookie::make(&self.cur.1, addr, self.cur.0)
    }

    /// Was `cookie` issued to `addr` in this window or the previous one?
    pub fn valid(&mut self, addr: &SocketAddr, cookie: &[u8; 16], now_ms: u64) -> bool {
        self.rotate(now_ms);
        // Both are always computed, so the answer time does not tell which one matched.
        let a = Cookie::check(&self.cur.1, addr, self.cur.0, cookie);
        let b = self.prev.is_some_and(|(w, s)| Cookie::check(&s, addr, w, cookie));
        a | b
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn a(s: &str) -> SocketAddr {
        s.parse().unwrap()
    }

    #[test]
    fn cookie_depends_on_every_input() {
        let s = [7u8; 32];
        let c = Cookie::make(&s, &a("198.51.100.1:4000"), 5);
        assert!(Cookie::check(&s, &a("198.51.100.1:4000"), 5, &c));
        assert!(!Cookie::check(&s, &a("198.51.100.1:4001"), 5, &c));
        assert!(!Cookie::check(&s, &a("198.51.100.2:4000"), 5, &c));
        assert!(!Cookie::check(&s, &a("198.51.100.1:4000"), 6, &c));
        assert!(!Cookie::check(&[8u8; 32], &a("198.51.100.1:4000"), 5, &c));
        assert_ne!(c, [0u8; 16]);
    }

    #[test]
    fn keys_accept_one_previous_window_only() {
        let addr = a("[2001:db8::1]:5000");
        let mut k = CookieKeys::new(0);
        let c = k.issue(&addr, 1000);
        assert!(k.valid(&addr, &c, 59_999));
        assert!(k.valid(&addr, &c, 60_000), "previous window");
        assert!(k.valid(&addr, &c, 119_999));
        assert!(!k.valid(&addr, &c, 120_000), "two windows on");
        let c = k.issue(&addr, 130_000);
        assert!(!k.valid(&addr, &c, 260_000), "a gap forgets the previous secret");
        let mut other = CookieKeys::new(260_000);
        let c = other.issue(&addr, 260_000);
        assert!(!k.valid(&addr, &c, 260_000), "another process's secrets");
    }
}
