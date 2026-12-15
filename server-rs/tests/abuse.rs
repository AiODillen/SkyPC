//! Abuse scenarios against the real HTTP router and the real relay state machine (Task 11).
//!
//! Every scenario plays an attacker (and usually an honest user next to it), asserts a concrete
//! bound (state size, honest success rate, work per attacker packet) and prints one summary row
//! (`ROW | scenario | attack | bound | measured |`). Run with
//! `./dev server test --test abuse -- --nocapture --test-threads=1` to see the table; the
//! results are in `docs/superpowers/specs/online-abuse-results.md`.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing, clippy::panic)]

mod harness;
mod testclient;

use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr};
use std::sync::Arc;
use std::time::{Duration, Instant};

use ed25519_dalek::{Signer, SigningKey};
use harness::{Api, DAY, Harness, ROM, BUILD, hex, pk, ratio, row, sk, v4, v6};
use serde_json::{Value, json};
use skypc_server::auth::{MemoryKeys, NoBans};
use skypc_server::events::Hub;
use skypc_server::finder::{Finder, RoomId, Ticket};
use skypc_server::register::{Challenge, solve_pow};
use skypc_server::relay::session::x25519_public;
use skypc_server::relay::wire::client::{Inbound, Relayed};
use skypc_server::relay::wire::{self, ConnId, client, ty};
use skypc_server::relay::{Out, Relay};
use skypc_server::{Clock, Config, TestClock};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;

const MIN: u64 = 60_000;

fn http_cfg() -> Config {
    // Many scenarios make dozens of same-named sybils at one instant: the per-name hourly cap
    // has its own scenario.
    Config {
        audience: harness::AUD.into(),
        pow_base_difficulty: 4,
        pow_max_difficulty: 10,
        min_build: 100,
        name_new_owners_per_hour: 1_000_000,
        ..Config::default()
    }
}

fn listing(friends_only: bool) -> Value {
    json!({
        "preset": 1, "tags": [0, 2], "place": 7, "slots": 3, "build": BUILD, "rom": ROM,
        "show_tag": true, "friends_only": friends_only,
    })
}

/// Fetch a challenge from `from`, solve it for `key` and send the signed registration.
async fn register(api: &mut Api, key: &SigningKey, name: &str, from: SocketAddr) -> u16 {
    let ch = api.raw("GET", "/v1/register/challenge", Vec::new(), from).await;
    if ch.status != 200 {
        return ch.status;
    }
    let ch: Challenge = serde_json::from_value(ch.json).unwrap();
    let pow = solve_pow(&ch, &pk(key));
    let body = json!({ "public_key": hex(&pk(key)), "name": name, "region": "us", "challenge": ch, "pow": pow }).to_string();
    let r = api.signed(key, "POST", "/v1/register", body.as_bytes(), from);
    api.send(r).await.status
}

async fn difficulty(api: &Api, from: SocketAddr) -> u64 {
    api.raw("GET", "/v1/register/challenge", Vec::new(), from).await.json["difficulty"].as_u64().unwrap()
}

// ==========================================================================================
// HTTP: registration

/// One IPv4 address and one IPv6 /48 (a new /64 per attempt) register as fast as they can for
/// 30 s; an honest user elsewhere tries every 3 s.
#[tokio::test]
async fn registration_flood_one_address_and_one_48() {
    let c = http_cfg();
    let secs = 30u64;
    // One IPv4 address, 10 attempts a second.
    let mut api = Api::new(&c);
    let (mut ok, mut tries, mut honest_ok, mut honest_tries) = (0u64, 0u64, 0u64, 0u64);
    for step in 0..secs * 10 {
        tries += 1;
        if register(&mut api, &sk(1_000_000 + u32::try_from(step).unwrap()), "Spam", v4(1, 1)).await == 200 {
            ok += 1;
        }
        if step % 30 == 0 {
            honest_tries += 1;
            if register(&mut api, &sk(9_000 + u32::try_from(step).unwrap()), "Ash", v4(2, u8::try_from(step / 30).unwrap())).await == 200 {
                honest_ok += 1;
            }
        }
        api.clock.advance(100);
    }
    let bound = u64::from(c.auth_register_addr_burst) + u64::from(c.auth_register_addr_per_s) * secs;
    assert!(ok <= bound, "{ok} registrations from one address (bound {bound})");
    assert_eq!(honest_ok, honest_tries, "honest registrations next to a one-address flood");
    row("registration flood, one IPv4", &format!("{tries} attempts in {secs} s"), &format!("accepted <= {bound}; honest 100 %"),
        &format!("accepted {ok}; honest {honest_ok}/{honest_tries}"));

    // One /48, a fresh /64 every attempt: the per-/64 bucket never fills; the global one does.
    let mut api = Api::new(&c);
    let (mut ok, mut tries, mut honest_ok, mut honest_tries) = (0u64, 0u64, 0u64, 0u64);
    let d0 = difficulty(&api, v4(3, 1)).await;
    for step in 0..secs * 10 {
        tries += 1;
        let p64 = u16::try_from(step).unwrap();
        if register(&mut api, &sk(2_000_000 + u32::from(p64)), "Spam", v6(0x48, p64, 1)).await == 200 {
            ok += 1;
        }
        if step % 30 == 0 {
            honest_tries += 1;
            if register(&mut api, &sk(19_000 + u32::from(p64)), "Ash", v4(4, u8::try_from(step / 30).unwrap())).await == 200 {
                honest_ok += 1;
            }
        }
        api.clock.advance(100);
    }
    let d1 = difficulty(&api, v4(3, 2)).await;
    // A /48 is one site: it gets one address's registration allowance (finding F2, fixed).
    let bound = u64::from(c.auth_register_addr_burst) + u64::from(c.auth_register_addr_per_s) * secs;
    assert!(ok <= bound, "{ok} registrations from one /48 in {secs} s (bound {bound})");
    assert!(api.store.cache().key_count() as u64 <= bound + honest_ok);
    assert!(honest_ok * 10 >= honest_tries * 9, "honest registrations next to a /48 flood: {honest_ok}/{honest_tries}");
    row("registration flood, one IPv6 /48 (new /64 each)", &format!("{tries} attempts in {secs} s"),
        &format!("accepted <= {bound}; honest >= 90 %"),
        &format!("accepted {ok}; honest {honest_ok}/{honest_tries}; PoW {d0} -> {d1} bits"));
}

/// Review I1: ten addresses (one /16, ten /24s) each at their per-address rate used to take every
/// global registration token. The /24 and /16 tiers cap the network; an honest registrant in
/// another network keeps registering. The same flood spread over ten /16s is the residual: it
/// still reaches the global bucket (measured, documented).
#[tokio::test]
async fn registration_flood_from_many_addresses() {
    let c = http_cfg();
    let secs = 30u64;
    let mut out = Vec::new();
    for spread in [false, true] {
        let mut api = Api::new(&c);
        let (mut ok, mut honest_ok, mut honest_tries) = (0u64, 0u64, 0u64);
        let mut seed = if spread { 6_000_000u32 } else { 5_000_000u32 };
        for step in 0..secs * 10 {
            // Every attacker address once a second (1/s is its own bucket's rate).
            if step % 10 == 0 {
                for a in 0..10u8 {
                    seed += 1;
                    let from = if spread {
                        SocketAddr::new(IpAddr::V4(Ipv4Addr::new(100 + a, 1, 1, 1)), 40000)
                    } else {
                        SocketAddr::new(IpAddr::V4(Ipv4Addr::new(203, 0, a, 1)), 40000)
                    };
                    if register(&mut api, &sk(seed), "Spam", from).await == 200 {
                        ok += 1;
                    }
                }
            }
            // Right after the attackers, in the same instant.
            if step % 30 == 0 {
                honest_tries += 1;
                let who = u8::try_from(step / 30).unwrap();
                if register(
                    &mut api,
                    &sk(7_000_000 + u32::from(who) + if spread { 1000 } else { 0 }),
                    "Ash",
                    v4(2, who),
                )
                .await
                    == 200
                {
                    honest_ok += 1;
                }
            }
            api.clock.advance(100);
        }
        out.push((ok, honest_ok, honest_tries));
    }
    let (one16, spread) = (out[0], out[1]);
    let bound = u64::from(c.auth_register_per_16_per_s) * secs;
    row(
        "registration flood, 10 addresses",
        &format!("10 addresses at 1/s for {secs} s: one /16, then ten /16s"),
        &format!("one /16 accepted <= {bound}; honest elsewhere >= 90 %"),
        &format!(
            "one /16: accepted {}, honest {}/{}; ten /16s (residual): accepted {}, honest {}/{}",
            one16.0, one16.1, one16.2, spread.0, spread.1, spread.2
        ),
    );
    assert!(one16.0 <= bound, "{} from one /16 (bound {bound})", one16.0);
    assert!(
        one16.1 * 10 >= one16.2 * 9,
        "honest {}/{}",
        one16.1,
        one16.2
    );
}

/// Successful registrations above `pow_rate_threshold_per_min` raise the PoW difficulty, up to
/// the maximum; a quiet hour brings it back.
#[tokio::test]
async fn many_registrations_raise_pow_difficulty() {
    let c = Config {
        pow_rate_threshold_per_min: 10,
        auth_register_per_s: 100,
        auth_register_burst: 100,
        auth_register_per_24_per_s: 100,
        auth_register_per_16_per_s: 100,
        ..http_cfg()
    };
    let mut api = Api::new(&c);
    let base = difficulty(&api, v4(9, 9)).await;
    assert_eq!(base, u64::from(c.pow_base_difficulty));
    let mut seen = vec![base];
    for i in 0..200u32 {
        let from = v4(10, u8::try_from(i % 250).unwrap());
        assert_eq!(register(&mut api, &sk(3_000_000 + i), "Rush", from).await, 200);
        api.clock.advance(150);
        if i % 20 == 19 {
            seen.push(difficulty(&api, v4(9, 9)).await);
        }
    }
    let peak = *seen.iter().max().unwrap();
    assert!(peak > base, "difficulty stayed at {base} under {}/min", 400);
    assert!(peak <= u64::from(c.pow_max_difficulty));
    api.clock.advance(60 * MIN);
    let after = difficulty(&api, v4(9, 9)).await;
    assert_eq!(after, base, "the difficulty falls back once the rush is over");
    row("PoW difficulty under a registration rush", "200 registrations in 30 s (400/min, threshold 10/min)",
        "difficulty rises above base, <= max, back to base after 1 h", &format!("{seen:?} -> {after}"));
}

// ==========================================================================================
// HTTP: signed requests

/// Replays of one captured request, a storm of skewed timestamps and a fresh-nonce storm from
/// one key: one replay accepted, no skewed one, nonce memory within the per-key quota.
#[tokio::test]
async fn signed_request_replay_and_clock_skew_storm() {
    let c = Config { auth_addr_per_s: 100_000, auth_addr_burst: 100_000, ..http_cfg() };
    let mut api = Api::new(&c);
    let (k, _) = api.user(1, "Ash", DAY).await;
    let from = v4(1, 1);
    let auth = api.state.auth();
    // 1. One captured request, sent 500 times.
    let n = api.next_nonce();
    let ts = api.now();
    let mut replay_ok = 0;
    for _ in 0..500 {
        let r = api.signed_at(&k, "GET", "/v1/friends", b"", from, ts, &n);
        if api.send(r).await.status == 200 {
            replay_ok += 1;
        }
    }
    assert_eq!(replay_ok, 1, "a captured request is accepted once");
    // 2. Clock skew storm: timestamps beyond the tolerance either way.
    let before = auth.remembered_nonces();
    let (mut skew_ok, mut with_time) = (0, 0);
    let skew = c.clock_skew_s * 1000;
    for i in 0..500u64 {
        let ts = if i % 2 == 0 { api.now() + skew + 1 + i * 100 } else { api.now() - skew - 1 - i * 100 };
        let n = api.next_nonce();
        let r = api.signed_at(&k, "GET", "/v1/friends", b"", from, ts, &n);
        let a = api.send(r).await;
        if a.status == 200 {
            skew_ok += 1;
        }
        if a.server_time.is_some() {
            with_time += 1;
        }
    }
    assert_eq!(skew_ok, 0);
    assert_eq!(with_time, 500, "every refusal tells the server time");
    assert_eq!(auth.remembered_nonces(), before, "a refused timestamp stores nothing");
    // 3. Fresh nonces from one key, 2000 in one instant then for 10 s at 200/s.
    // Every request that passes the signature check and the key bucket leaves its nonce.
    let n0 = auth.remembered_nonces() as u64;
    for i in 0..4000u64 {
        let _ = api.req(&k, "POST", "/v1/presence", Some(json!({"status": "online", "hidden": false})), from).await;
        if i >= 2000 {
            api.clock.advance(5);
        }
    }
    let passed = auth.remembered_nonces() as u64 - n0;
    let quota = c.auth_nonce_quota_per_key();
    let key_bound = u64::from(c.auth_key_burst) + u64::from(c.auth_key_per_s) * 10 + 1;
    assert!(auth.remembered_nonces() <= quota + 1, "nonce memory {} > quota {quota}", auth.remembered_nonces());
    assert!(passed <= key_bound, "{passed} requests of one key passed the key bucket (bound {key_bound})");
    row("signed-request replay / skew / nonce storm", "500 replays, 500 skewed, 4000 fresh nonces from 1 key",
        &format!("1 replay ok; 0 skewed ok; nonces <= {quota}; passed <= {key_bound}"),
        &format!("replay ok {replay_ok}; skewed ok {skew_ok}; nonces {}; passed {passed}", auth.remembered_nonces()));
}

/// What each attacker request of a [`junk_flood`] is.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Junk {
    /// A registered key id with a junk signature.
    Forged,
    /// An unregistered key id.
    UnknownKey,
    /// `Content-Length` far over the body limit (the body itself is small).
    Oversize,
    /// The body stream fails after a few bytes (an aborted upload).
    Aborted,
    /// The body never ends (a stalled upload; the request stays in flight).
    Stalled,
    /// One captured valid request (of a third key) replayed: valid signature, used nonce.
    Replay,
    /// Valid requests signed by the attacker's own banned key.
    Banned,
    /// Forged, plus 50 "resetter" sources whose junk requests finish 1.5 s after they started
    /// (a charge stamped with a stale time must not reset the failure window).
    Resetter,
}

/// A body stream: one chunk, then (by kind) an error or nothing ever again.
fn junk_body(kind: Junk) -> axum::body::Body {
    use futures_util::StreamExt;
    let chunk = futures_util::stream::once(async { Ok::<_, std::io::Error>(axum::body::Bytes::from_static(b"{\"x\":")) });
    match kind {
        Junk::Aborted => axum::body::Body::from_stream(chunk.chain(futures_util::stream::once(async { Err(std::io::Error::other("reset")) }))),
        Junk::Stalled => axum::body::Body::from_stream(chunk.chain(futures_util::stream::pending())),
        _ => axum::body::Body::empty(),
    }
}

/// Result of a [`junk_flood`].
struct Flood {
    sent: u64,
    honest_ok: u64,
    honest_n: u64,
    victim_ok: u64,
    victim_n: u64,
    stored: usize,
}

impl Flood {
    fn honest_ok(&self) -> bool {
        self.honest_ok * 10 >= self.honest_n * 9
    }
    fn victim_ok(&self) -> bool {
        self.victim_ok * 10 >= self.victim_n * 9
    }
    fn measured(&self) -> String {
        format!("honest {}/{}; victim key {}/{}", self.honest_ok, self.honest_n, self.victim_ok, self.victim_n)
    }
}

/// One flood: `sources` attacker addresses (each in its own IPv4 /16), each sending
/// `per_src_per_s` signed-looking requests of `kind` a second (naming the victim's key id) for
/// `secs` seconds. An honest client (another key and address) and the victim key itself (from
/// its own address) send one request every 500 ms.
async fn junk_flood(c: &Config, kind: Junk, sources: u32, per_src_per_s: u32, secs: u64) -> Flood {
    junk_flood_from(c, kind, sources, per_src_per_s, secs, |src| {
        let [_, _, hi, lo] = src.to_be_bytes();
        SocketAddr::new(IpAddr::V4(Ipv4Addr::new(11 + hi, lo, 1, 1)), 4000)
    })
    .await
}

/// As [`junk_flood`], with attacker source number `n` at `addr(n)`.
async fn junk_flood_from(c: &Config, kind: Junk, sources: u32, per_src_per_s: u32, secs: u64, addr: fn(u32) -> SocketAddr) -> Flood {
    use tower::ServiceExt;
    let mut api = Api::new(c);
    let (victim, _) = api.user(1, "Ash", DAY).await;
    let (honest, _) = api.user(2, "Brock", DAY).await;
    let (banned, _) = api.user(3, "Mal", DAY).await;
    api.store.ban_async(pk(&banned)).await.unwrap();
    // A captured request of a third key (TLS hides other users' requests; replaying one only
    // costs that key its per-key bucket): sent once (accepted), then replayed by the flood.
    let (captive, _) = api.user(4, "Cap", DAY).await;
    let (cap_ts, cap_nonce) = (api.now(), api.next_nonce());
    if kind == Junk::Replay {
        let r = api.signed_at(&captive, "GET", "/v1/friends", b"", v4(62, 1), cap_ts, &cap_nonce);
        assert_eq!(api.send(r).await.status, 200);
    }
    let auth = api.state.auth();
    let before = auth.remembered_nonces();
    let mut f = Flood { sent: 0, honest_ok: 0, honest_n: 0, victim_ok: 0, victim_n: 0, stored: 0 };
    let mut held = Vec::new();
    let mut resetters: std::collections::VecDeque<(u64, tokio::sync::oneshot::Sender<()>)> = std::collections::VecDeque::new();
    let per_step = u64::from(sources) * u64::from(per_src_per_s);
    let mut carry = 0u64;
    let junk = |api: &mut Api, from: SocketAddr, kind: Junk| {
        if kind == Junk::Replay {
            return api.signed_at(&captive, "GET", "/v1/friends", b"", from, cap_ts, &cap_nonce);
        }
        if kind == Junk::Banned {
            return api.signed(&banned, "GET", "/v1/friends", b"", from);
        }
        let nn = api.next_nonce();
        let mut r = api.signed_at(&victim, "POST", "/v1/friends/request", b"", from, api.now(), &nn);
        r.headers_mut().insert(skypc_server::auth::HDR_SIG, hex(&[7u8; 64]).parse().unwrap());
        if kind == Junk::UnknownKey {
            r.headers_mut().insert(skypc_server::auth::HDR_KEY_ID, hex(&[0xee; 8]).parse().unwrap());
        }
        if kind == Junk::Oversize {
            r.headers_mut().insert("content-length", "10000000".parse().unwrap());
        }
        if matches!(kind, Junk::Aborted | Junk::Stalled) {
            r.headers_mut().remove("content-length");
            *r.body_mut() = junk_body(kind);
        }
        r
    };
    for step in 0..secs * 100 {
        carry += per_step;
        let n = carry / 100;
        carry %= 100;
        for j in 0..n {
            let src = u32::try_from((step * 7919 + j) % u64::from(sources)).unwrap();
            let from = addr(src);
            let k = if kind == Junk::Resetter { Junk::Forged } else { kind };
            let r = junk(&mut api, from, k);
            if kind == Junk::Stalled {
                let app = api.app.clone();
                held.push(tokio::spawn(async move { app.oneshot(r).await }));
            } else {
                let _ = api.send(r).await;
            }
            f.sent += 1;
        }
        if kind == Junk::Resetter {
            // One new slow request per step from one of 50 resetter sources (another /8).
            let from = SocketAddr::new(IpAddr::V4(Ipv4Addr::new(100, 0, u8::try_from(step % 50).unwrap(), 1)), 4000);
            let (tx, rx) = tokio::sync::oneshot::channel::<()>();
            let mut r = junk(&mut api, from, Junk::Forged);
            r.headers_mut().remove("content-length");
            *r.body_mut() = axum::body::Body::from_stream(futures_util::stream::once(async move {
                let _ = rx.await;
                Ok::<_, std::io::Error>(axum::body::Bytes::new())
            }));
            let app = api.app.clone();
            held.push(tokio::spawn(async move { app.oneshot(r).await }));
            resetters.push_back((step + 150, tx));
            while resetters.front().is_some_and(|(due, _)| *due <= step) {
                let (_, tx) = resetters.pop_front().unwrap();
                let _ = tx.send(());
            }
        }
        // Let the spawned requests run up to their body read (or to their end).
        for _ in 0..3 {
            tokio::task::yield_now().await;
        }
        if step % 50 == 0 {
            f.honest_n += 1;
            if api.req(&honest, "GET", "/v1/friends", None, v4(60, 1)).await.status == 200 {
                f.honest_ok += 1;
            }
            f.victim_n += 1;
            if api.req(&victim, "GET", "/v1/friends", None, v4(61, 1)).await.status == 200 {
                f.victim_ok += 1;
            }
        }
        api.clock.advance(10);
    }
    for h in &held {
        h.abort();
    }
    f.stored = auth.remembered_nonces() - before - usize::try_from(f.honest_ok + f.victim_ok).unwrap();
    f
}

/// Finding F1 and review C1/C2: requests that fail or never reach the verify (junk signature,
/// unknown key id, oversize `Content-Length`, aborted or stalled body, a stale-time resetter)
/// must not drain the global verify bucket. 400 sources (each under the 50/s per-address
/// bucket) send 2 x `auth_global_per_s` for 6 s, past the global burst.
#[tokio::test]
async fn forged_signature_flood_from_many_addresses() {
    let c = http_cfg();
    let sources = 400u32;
    let per = c.auth_global_per_s * 2 / sources;
    for kind in [Junk::Forged, Junk::UnknownKey, Junk::Oversize, Junk::Aborted, Junk::Stalled, Junk::Resetter] {
        let f = junk_flood(&c, kind, sources, per, 6).await;
        row("junk-request flood", &format!("{kind:?}: {} requests in 6 s from {sources} sources ({per}/s each)", f.sent),
            "honest >= 90 %; the named key >= 90 %; nothing stored", &f.measured());
        assert_eq!(f.stored, 0, "{kind:?}: junk requests store no nonce");
        assert!(f.honest_ok(), "{kind:?}: honest {}/{}", f.honest_ok, f.honest_n);
        assert!(f.victim_ok(), "{kind:?}: the named victim key {}/{}", f.victim_ok, f.victim_n);
    }
    // Valid signatures that are still refused (a replayed nonce, a banned key) cost a verify
    // each: they stay charged. Scaled down (global 600/s, 100 sources at 12/s = 2 x global)
    // so the debug build's verifies stay quick; the gate admits 100 x 5/s = 500/s.
    let small = Config { auth_global_per_s: 600, auth_global_burst: 1200, ..http_cfg() };
    for kind in [Junk::Replay, Junk::Banned] {
        let f = junk_flood(&small, kind, 100, 12, 6).await;
        row("junk-request flood (global 600/s)", &format!("{kind:?}: {} requests in 6 s from 100 sources (12/s each)", f.sent),
            "honest >= 90 %; the named key >= 90 %; nothing stored", &f.measured());
        assert_eq!(f.stored, 0, "{kind:?}: nothing stored");
        assert!(f.honest_ok(), "{kind:?}: honest {}/{}", f.honest_ok, f.honest_n);
        assert!(f.victim_ok(), "{kind:?}: the named victim key {}/{}", f.victim_ok, f.victim_n);
    }
    // Distributed: every source within its own failure allowance (1/s each), each in its own
    // /16. Below the global rate honest users are served; above it is the stated residual.
    for sources in [c.auth_global_per_s / 3, c.auth_global_per_s * 2] {
        let f = junk_flood(&c, Junk::Forged, sources, 1, 4).await;
        assert_eq!(f.stored, 0);
        if sources < c.auth_global_per_s {
            assert!(f.honest_ok(), "{sources} sources at 1/s: {}", f.measured());
        }
        row("forged-signature flood, distributed", &format!("{} requests in 4 s from {sources} sources at 1/s", f.sent),
            &format!("honest >= 90 % while sources x 1/s < auth_global_per_s ({}); above it: residual only", c.auth_global_per_s),
            &f.measured());
    }
}

/// Fix round 3: the coarse tiers engage under pressure. 2000 sources in 8 IPv4 /24s, each at
/// 4 junk requests a second (under the 5/s fine limit), together 8000/s, above the global rate:
/// once the global bucket is below half full the /24 tier (50/s) caps each /24.
#[tokio::test]
async fn coarse_tiers_engage_under_pressure() {
    let c = http_cfg();
    let f = junk_flood_from(&c, Junk::Forged, 2000, 4, 8, |n| {
        SocketAddr::new(IpAddr::V4(Ipv4Addr::new(45, 1, u8::try_from(n / 250).unwrap(), u8::try_from(n % 250).unwrap() + 1)), 4000)
    })
    .await;
    row("forged flood inside 8 /24s", &format!("{} requests in 8 s from 2000 sources in 8 /24s (4/s each, under the fine limit)", f.sent),
        "honest >= 90 % (the /24 tier engages below half a global bucket)", &f.measured());
    assert_eq!(f.stored, 0);
    assert!(f.honest_ok(), "{}", f.measured());
    assert!(f.victim_ok(), "{}", f.measured());
}

/// Review I1: without a trusted client header every client behind one proxy (or a loopback
/// bind) shares one address. Failures from that address get a much higher allowance, and the
/// coarse tiers (IPv4 /24, /16) apply only while the global bucket is under pressure, so a few
/// failing clients do not lock out the honest ones beside them.
#[tokio::test]
async fn shared_address_and_neighbours_keep_working_below_the_thresholds() {
    let c = http_cfg();
    let mut api = Api::new(&c);
    let (victim, _) = api.user(1, "Ash", DAY).await;
    let mut honest = Vec::new();
    for i in 0..4u32 {
        honest.push(api.user(10 + i, "Bob", DAY).await.0);
    }
    let proxy = SocketAddr::new(IpAddr::V4(Ipv4Addr::LOCALHOST), 40000);
    let (mut ok, mut n) = (0u64, 0u64);
    // 10 s: the shared address sends 20 failures/s (over the 5/s fine limit, under the shared
    // 200/s) and its 4 honest users one request each per second. Meanwhile 20 sources in one
    // /24 send 4 failures/s each (80/s, over the coarse default) and an honest neighbour in that
    // /24 sends 1/s.
    let (mut nb_ok, mut nb_n) = (0u64, 0u64);
    for step in 0..1000u64 {
        if step % 5 == 0 {
            let nn = api.next_nonce();
            let mut r = api.signed_at(&victim, "GET", "/v1/friends", b"", proxy, api.now(), &nn);
            r.headers_mut().insert(skypc_server::auth::HDR_SIG, hex(&[7u8; 64]).parse().unwrap());
            let _ = api.send(r).await;
        }
        if step % 25 == 0 {
            for j in 0..20u8 {
                let nn = api.next_nonce();
                let mut r = api.signed_at(&victim, "GET", "/v1/friends", b"", v4(77, 10 + j), api.now(), &nn);
                r.headers_mut().insert(skypc_server::auth::HDR_SIG, hex(&[7u8; 64]).parse().unwrap());
                let _ = api.send(r).await;
            }
        }
        if step % 100 == 50 {
            for k in honest.clone() {
                n += 1;
                if api.req(&k, "GET", "/v1/friends", None, proxy).await.status == 200 {
                    ok += 1;
                }
            }
            nb_n += 1;
            if api.req(&victim, "GET", "/v1/friends", None, v4(77, 200)).await.status == 200 {
                nb_ok += 1;
            }
        }
        api.clock.advance(10);
    }
    row("shared address / busy neighbours", "20 failures/s from the shared proxy address; 80 failures/s from 20 addresses of one /24",
        "honest users on the shared address >= 90 %; honest neighbour in the /24 >= 90 %",
        &format!("shared {ok}/{n}; neighbour {nb_ok}/{nb_n}"));
    assert!(ok * 10 >= n * 9, "shared address: {ok}/{n}");
    assert!(nb_ok * 10 >= nb_n * 9, "neighbour in the busy /24: {nb_ok}/{nb_n}");
}

/// Review C2: with the trusted client header OFF (`allow_shared_client_address`) behind a proxy,
/// every client comes from the proxy's one address. This pins which per-address caps then bind
/// the whole service (the numbers RUNBOOK section 5 lists).
#[tokio::test]
async fn header_off_behind_a_proxy_every_cap_binds_the_whole_service() {
    let c = Config {
        allow_shared_client_address: true,
        ..http_cfg()
    };
    assert!(c.trusted_client_header.is_none());
    let mut api = Api::new(&c);
    let proxy = SocketAddr::new(IpAddr::V4(Ipv4Addr::LOCALHOST), 40000);
    // Long-polls: 20 aged keys.
    let poll = |api: &mut Api, key: &SigningKey| {
        let r = api.signed(key, "GET", "/v1/events?wait=25", b"", proxy);
        let app = api.app.clone();
        tokio::spawn(async move {
            use tower::ServiceExt;
            app.oneshot(r).await.unwrap().status().as_u16()
        })
    };
    let mut polls = Vec::new();
    for i in 0..20u32 {
        let (k, _) = api.user(100 + i, "Poll", DAY).await;
        polls.push(poll(&mut api, &k));
    }
    settle().await;
    let waiters = api.state.hub().waiters();
    for t in polls {
        t.abort();
    }
    settle().await;
    // Joins: 10 aged strangers ask to join one listing.
    let (host, _) = api.user(1, "Host", DAY).await;
    let r = api
        .req(&host, "POST", "/v1/listings", Some(listing(false)), proxy)
        .await;
    assert_eq!(r.status, 201);
    let id = r.json["id"].as_str().unwrap().to_string();
    let mut joins = 0u64;
    for i in 0..10u32 {
        let (j, _) = api.user(200 + i, "Join", DAY).await;
        if api
            .req(&j, "POST", &format!("/v1/listings/{id}/join"), None, proxy)
            .await
            .status
            == 202
        {
            joins += 1;
        }
    }
    // Rooms: 8 aged hosts each make a room for their listing.
    let mut rooms = 0u64;
    for i in 0..8u32 {
        let (h, _) = api.user(300 + i, "Room", DAY).await;
        let r = api
            .req(&h, "POST", "/v1/listings", Some(listing(false)), proxy)
            .await;
        let lid = r.json["id"].as_str().unwrap().to_string();
        if api
            .req(
                &h,
                "POST",
                "/v1/rooms",
                Some(json!({ "listing_id": lid })),
                proxy,
            )
            .await
            .status
            == 201
        {
            rooms += 1;
        }
    }
    // Registration: 10 new players at once.
    let mut regs = 0u64;
    for i in 0..10u32 {
        if register(&mut api, &sk(400 + i), "New", proxy).await == 200 {
            regs += 1;
        }
    }
    // Signed requests: 400 at once from 40 keys, then 100 a second for 10 s.
    api.clock.advance(10_000);
    let mut keys = Vec::new();
    for i in 0..40u32 {
        keys.push(api.user(500 + i, "Req", DAY).await.0);
    }
    let mut burst = 0u64;
    for n in 0..400usize {
        if api
            .req(&keys[n % 40], "GET", "/v1/friends", None, proxy)
            .await
            .status
            == 200
        {
            burst += 1;
        }
    }
    let mut steady = 0u64;
    for n in 0..1000usize {
        api.clock.advance(10);
        if api
            .req(&keys[n % 40], "GET", "/v1/friends", None, proxy)
            .await
            .status
            == 200
        {
            steady += 1;
        }
    }
    // One address: its own bucket, and its /24 and /16 per second.
    let reg_cap = u64::from(
        c.auth_register_addr_burst
            .min(c.auth_register_per_24_per_s)
            .min(c.auth_register_per_16_per_s),
    );
    row(
        "header off behind a proxy",
        "every client from the proxy address: 20 polls, 10 joins, 8 rooms, 10 registrations, 400 + 100/s requests",
        &format!(
            "polls {}; joins {}; rooms {}; registrations {} at once; requests {} at once, {}/s",
            c.events_waiters_per_addr,
            c.finder_pending_per_addr48,
            c.relay_rooms_per_addr,
            reg_cap,
            c.auth_addr_burst,
            c.auth_addr_per_s
        ),
        &format!(
            "polls {waiters}; joins {joins}; rooms {rooms}; registrations {regs}; requests {burst} at once, {}/s",
            steady / 10
        ),
    );
    assert_eq!(
        waiters, c.events_waiters_per_addr,
        "long-polls for the whole service"
    );
    assert_eq!(
        joins, c.finder_pending_per_addr48 as u64,
        "stranger joins per listing for the whole service"
    );
    assert_eq!(
        rooms,
        u64::from(c.relay_rooms_per_addr),
        "rooms for the whole service"
    );
    assert_eq!(regs, reg_cap, "registrations at once for the whole service");
    let b = u64::from(c.auth_addr_burst);
    assert!(
        (b - 1..=b + 1).contains(&burst),
        "{burst} requests at once (bucket {b})"
    );
    let per_s = u64::from(c.auth_addr_per_s);
    assert!(
        (per_s * 9..=per_s * 11).contains(&steady),
        "{steady} requests in 10 s ({per_s}/s)"
    );
}

// ==========================================================================================
// HTTP: friends, presence, events

#[tokio::test]
async fn friend_request_spam() {
    let c = Config { auth_addr_per_s: 100_000, auth_addr_burst: 100_000, ..http_cfg() };
    let mut api = Api::new(&c);
    let (spammer, _) = api.user(1, "Spam", DAY).await;
    let mut targets = Vec::new();
    for i in 0..200u32 {
        targets.push(api.user(100 + i, "Tgt", DAY).await.1);
    }
    // 1. One aged key: one request a second to 200 targets.
    let mut ok = 0u64;
    for t in &targets {
        if api.req(&spammer, "POST", "/v1/friends/request", Some(json!({ "tag": t })), v4(1, 1)).await.status == 200 {
            ok += 1;
        }
        api.clock.advance(1000);
    }
    let bound = u64::from(c.max_requests_sent).min(u64::from(c.friend_req_key_burst) + u64::from(c.friend_req_key_per_min) * 200 / 60 + 1);
    assert!(ok <= bound, "{ok} open requests from one key (bound {bound})");
    // 2. Fresh keys (younger than the new-key wait) cannot send any.
    let mut fresh_ok = 0;
    for i in 0..20u32 {
        let (f, _) = api.user(1000 + i, "Fresh", MIN).await;
        if api.req(&f, "POST", "/v1/friends/request", Some(json!({ "tag": targets[0] })), v4(2, 1)).await.status == 200 {
            fresh_ok += 1;
        }
    }
    assert_eq!(fresh_ok, 0);
    // 3. 60 aged sybils, 60 addresses, one victim.
    let (victim, vtag) = api.user(5000, "Misty", DAY).await;
    for i in 0..60u32 {
        let (s, _) = api.user(6000 + i, "Syb", 2 * DAY).await;
        let _ = api.req(&s, "POST", "/v1/friends/request", Some(json!({ "tag": vtag })), v4(3, u8::try_from(i).unwrap())).await;
    }
    let inbox = api.req(&victim, "GET", "/v1/friends/requests", None, v4(4, 1)).await.json["incoming"].as_array().unwrap().len();
    let cap = c.friend_requests_per_target_per_day.min(c.max_requests_received) as usize;
    assert!(inbox <= cap, "victim inbox {inbox} > {cap}");
    let queued = api.state.hub().queued(&pk(&victim));
    assert!(queued <= c.events_queue_cap);
    row("friend-request spam", "1 key -> 200 targets; 20 fresh keys; 60 sybils -> 1 victim",
        &format!("open <= {bound}; fresh 0; victim inbox <= {cap}; queue <= {}", c.events_queue_cap),
        &format!("open {ok}; fresh {fresh_ok}; inbox {inbox}; queue {queued}"));
}

#[tokio::test]
async fn presence_and_event_long_poll_flood() {
    let c = Config {
        auth_addr_per_s: 100_000,
        auth_addr_burst: 100_000,
        events_waiters_max: 40,
        events_waiters_per_addr: 8,
        ..http_cfg()
    };
    let mut api = Api::new(&c);
    // 1. Presence heartbeats from one key: 1000 in 60 s.
    let (k, _) = api.user(1, "Ash", DAY).await;
    let mut ok = 0u64;
    for _ in 0..1000 {
        if api.req(&k, "POST", "/v1/presence", Some(json!({"status": "online", "hidden": false})), v4(1, 1)).await.status == 200 {
            ok += 1;
        }
        api.clock.advance(60);
    }
    let bound = u64::from(c.presence_key_burst) + u64::from(c.presence_key_per_min) + 1;
    assert!(ok <= bound, "{ok} heartbeats of one key in 60 s (bound {bound})");
    // 2. Long polls: 30 keys behind one address, then 60 fresh keys on 60 addresses, then an
    //    aged honest key.
    let hub = api.state.hub();
    let mut tasks = Vec::new();
    let mut statuses = Vec::new();
    let poll = |api: &mut Api, key: &SigningKey, from: SocketAddr| {
        let r = api.signed(key, "GET", "/v1/events?wait=25", b"", from);
        let app = api.app.clone();
        tokio::spawn(async move {
            use tower::ServiceExt;
            app.oneshot(r).await.unwrap().status().as_u16()
        })
    };
    for i in 0..30u32 {
        let (key, _) = api.user(100 + i, "Poll", DAY).await;
        tasks.push(poll(&mut api, &key, v4(2, 1)));
    }
    settle().await;
    let one_addr = hub.waiters();
    for t in tasks.drain(..) {
        if t.is_finished() {
            statuses.push(t.await.unwrap());
        } else {
            t.abort();
        }
    }
    settle().await;
    assert_eq!(hub.waiters(), 0);
    assert!(one_addr <= c.events_waiters_per_addr, "{one_addr} polls held for one address");
    assert!(statuses.iter().all(|s| *s == 503), "{statuses:?}");
    let mut fresh = Vec::new();
    for i in 0..60u32 {
        let (key, _) = api.user(1000 + i, "Fresh", MIN).await;
        fresh.push(poll(&mut api, &key, v4(3, u8::try_from(i).unwrap())));
    }
    settle().await;
    let fresh_held = hub.waiters();
    let fresh_cap = c.events_waiters_max - c.events_waiters_max * c.events_reserved_aged_pct as usize / 100;
    assert!(fresh_held <= fresh_cap, "{fresh_held} fresh polls held (cap {fresh_cap})");
    let (honest, _) = api.user(9, "Misty", DAY).await;
    let h = poll(&mut api, &honest, v4(4, 1));
    settle().await;
    let honest_held = hub.waiters() == fresh_held + 1 && !h.is_finished();
    assert!(honest_held, "an aged key still gets a poll while fresh keys hold their share");
    for t in fresh {
        t.abort();
    }
    h.abort();
    row("presence + long-poll flood", "1000 heartbeats/60 s; 30 polls from 1 address; 60 fresh keys polling",
        &format!("heartbeats <= {bound}; polls/address <= {}; fresh <= {fresh_cap}; aged honest poll held", c.events_waiters_per_addr),
        &format!("heartbeats {ok}; one address {one_addr}; fresh {fresh_held}; honest held {honest_held}"));
}

/// Let spawned requests run until they are parked.
async fn settle() {
    for _ in 0..50 {
        tokio::task::yield_now().await;
    }
    tokio::time::sleep(Duration::from_millis(30)).await;
}

// ==========================================================================================
// HTTP: party finder

#[tokio::test]
async fn listing_spam() {
    let c = Config { auth_addr_per_s: 100_000, auth_addr_burst: 100_000, ..http_cfg() };
    let mut api = Api::new(&c);
    let finder = api.state.finder();
    // 1. One aged key publishes 50 times.
    let (k, _) = api.user(1, "Ash", DAY).await;
    let mut created = 0;
    for _ in 0..50 {
        if api.req(&k, "POST", "/v1/listings", Some(listing(false)), v4(1, 1)).await.status == 201 {
            created += 1;
        }
        api.clock.advance(20_000);
    }
    assert_eq!(finder.listing_count(), 1, "one live listing per key");
    // 2. Fresh keys may not publish public listings.
    let mut fresh_ok = 0;
    for i in 0..30u32 {
        let (f, _) = api.user(100 + i, "Fresh", MIN).await;
        if api.req(&f, "POST", "/v1/listings", Some(listing(false)), v4(2, u8::try_from(i).unwrap())).await.status == 201 {
            fresh_ok += 1;
        }
    }
    assert_eq!(fresh_ok, 0);
    // 3. 400 aged keys behind one address, at once.
    let mut ok = 0u64;
    for i in 0..400u32 {
        let (s, _) = api.user(1000 + i, "Syb", DAY).await;
        if api.req(&s, "POST", "/v1/listings", Some(listing(false)), v4(3, 1)).await.status == 201 {
            ok += 1;
        }
    }
    let bound = u64::from(c.finder_addr_burst).min(c.listings_max as u64);
    assert!(ok <= bound, "{ok} listings from one address (bound {bound})");
    assert!(finder.listing_count() <= 1 + bound as usize);
    row("listing spam", "1 key x50; 30 fresh keys; 400 aged keys behind 1 address",
        &format!("1 live per key; fresh 0; one address <= {bound}"),
        &format!("live for key 1 (created {created}); fresh {fresh_ok}; one address {ok}"));
}

#[tokio::test]
async fn join_request_flood_against_one_listing() {
    let c = Config { auth_addr_per_s: 100_000, auth_addr_burst: 100_000, ..http_cfg() };
    let mut api = Api::new(&c);
    let finder = api.state.finder();
    let (host, htag) = api.user(1, "Host", DAY).await;
    let (friend, ftag) = api.user(2, "Pal", DAY).await;
    assert_eq!(api.req(&host, "POST", "/v1/friends/request", Some(json!({"tag": ftag})), v4(1, 1)).await.status, 200);
    assert_eq!(api.req(&friend, "POST", "/v1/friends/accept", Some(json!({"tag": htag})), v4(1, 2)).await.status, 200);
    let r = api.req(&host, "POST", "/v1/listings", Some(listing(false)), v4(1, 1)).await;
    assert_eq!(r.status, 201);
    let id = r.json["id"].as_str().unwrap().to_string();
    // 30 strangers inside one /48, then 100 strangers on 100 /48s.
    let mut one48 = 0u64;
    for i in 0..30u32 {
        let (j, _) = api.user(1000 + i, "Join", DAY).await;
        if api.req(&j, "POST", &format!("/v1/listings/{id}/join"), None, v6(0x9999, u16::try_from(i).unwrap(), 1)).await.status == 202 {
            one48 += 1;
        }
    }
    let mut accepted = 0u64;
    for i in 0..100u32 {
        let (j, _) = api.user(100 + i, "Join", DAY).await;
        if api.req(&j, "POST", &format!("/v1/listings/{id}/join"), None, v6(u16::try_from(i).unwrap(), 1, 1)).await.status == 202 {
            accepted += 1;
        }
    }
    let pending = finder.pending_count();
    let strangers = c.finder_pending_per_listing;
    assert!(one48 <= c.finder_pending_per_addr48 as u64, "{one48} pending joins from one /48");
    assert!(pending <= strangers, "{pending} pending joins on one listing");
    assert!(accepted + one48 <= strangers as u64, "{accepted}+{one48} strangers pending");
    // The host's friend still gets in (reserved places).
    let f = api.req(&friend, "POST", &format!("/v1/listings/{id}/join"), None, v4(2, 2)).await.status;
    assert_eq!(f, 202, "a friend joins past the stranger flood");
    row("join-request flood on one listing", "100 strangers on 100 /48s + 30 in one /48",
        &format!("strangers <= {strangers}, one /48 <= {}; friend admitted", c.finder_pending_per_addr48),
        &format!("pending {pending}; strangers {} (one /48: {one48}); friend {f}", accepted + one48));
}

// ==========================================================================================
// HTTP: reports

#[tokio::test]
async fn report_brigade_by_sybil_keys() {
    let c = Config { auth_addr_per_s: 100_000, auth_addr_burst: 100_000, ..http_cfg() };
    let mut api = Api::new(&c);
    let (victim, vtag) = api.user(1, "Misty", 30 * DAY).await;
    let cache = api.store.cache();
    let report = json!({ "tag": vtag, "reason": 1 });
    let mut sent = 0;
    // 50 fresh keys, 50 young keys (one day), 2 established keys (ten days).
    for (base, age, n) in [(100u32, MIN, 50u32), (1000, DAY, 50), (5000, 10 * DAY, 2)] {
        for i in 0..n {
            let (r, _) = api.user(base + i, "Syb", age).await;
            let a = api.req(&r, "POST", "/v1/reports", Some(report.clone()), v4(1, u8::try_from(i % 250).unwrap())).await;
            assert_eq!(a.status, 200);
            sent += 1;
        }
    }
    api.clock.advance(1000);
    api.store.refresh_moderation_async().await.unwrap();
    let muted_before = cache.muted_until(&pk(&victim)).is_some();
    let stored: i64 = api.store.call_async(|db| db.conn().query_row("SELECT count(*) FROM reports", [], |r| r.get(0)).unwrap()).await.unwrap();
    assert!(!muted_before, "sybil keys (fresh, young, 2 established) muted the victim");
    assert_eq!(stored, 52, "fresh keys' reports are not stored");
    // Positive control: a third established key reaches the threshold (6 units).
    let (r, _) = api.user(5002, "Syb", 10 * DAY).await;
    assert_eq!(api.req(&r, "POST", "/v1/reports", Some(report.clone()), v4(2, 1)).await.status, 200);
    api.store.refresh_moderation_async().await.unwrap();
    let muted_after = cache.muted_until(&pk(&victim)).is_some();
    assert!(muted_after, "three established reporters mute (the defence is live)");
    row("report brigade", &format!("{sent} reports: 50 fresh, 50 young, 2 established keys"),
        "no mute below 3 established reporters; fresh not stored; 3rd established mutes",
        &format!("muted {muted_before}; stored {stored}; after 3rd {muted_after}"));
}

// ==========================================================================================
// HTTP over real sockets

fn serving_cfg() -> Config {
    Config {
        http_bind: "127.0.0.1:0".into(),
        relay_bind: "127.0.0.1:0".into(),
        relay_enabled: true,
        store_path: ":memory:".into(),
        http_header_timeout_s: 1,
        http_request_timeout_s: 2,
        trusted_client_header: Some("x-test-client".into()),
        trusted_proxy_source: Some("127.0.0.1".into()),
        ..http_cfg()
    }
}

/// Send `bytes`, read the answer for up to `wait`: the status, if one came.
async fn raw_tcp(addr: SocketAddr, bytes: &[u8], wait: Duration) -> Option<u16> {
    let mut s = TcpStream::connect(addr).await.ok()?;
    let _ = s.write_all(bytes).await;
    let mut buf = Vec::new();
    let _ = tokio::time::timeout(wait, s.read_to_end(&mut buf)).await;
    let head = String::from_utf8_lossy(&buf);
    head.strip_prefix("HTTP/1.1 ")?.get(..3)?.parse().ok()
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn garbage_and_oversized_bodies_get_4xx_and_server_stays_up() {
    let mut h = Harness::start(serving_cfg()).await;
    let big = vec![b'a'; 1 << 20];
    let mut cases: Vec<(&str, Vec<u8>)> = vec![
        ("binary junk", (0..4096u32).map(|i| u8::try_from((i * 7919) % 256).unwrap()).collect()),
        ("HTTP/2 preface", b"PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n".to_vec()),
        ("unknown path", b"GET /etc/passwd HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n".to_vec()),
        ("bad JSON register", b"POST /v1/register HTTP/1.1\r\nHost: x\r\nContent-Length: 9\r\nConnection: close\r\n\r\n{not json".to_vec()),
        ("declared 10 MB body", b"POST /v1/register HTTP/1.1\r\nHost: x\r\nContent-Length: 10485760\r\nConnection: close\r\n\r\n".to_vec()),
        ("100 KB header", format!("GET /v1/friends HTTP/1.1\r\nHost: x\r\nX-Junk: {}\r\n\r\n", "b".repeat(100_000)).into_bytes()),
        ("1 MB of headers", format!("GET /v1/friends HTTP/1.1\r\nHost: x\r\n{}\r\n", "X-J: bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\r\n".repeat(16_000)).into_bytes()),
        ("signed route without signature", b"GET /v1/friends HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n".to_vec()),
        ("signature headers with junk", b"GET /v1/friends HTTP/1.1\r\nHost: x\r\nX-Skypc-Key-Id: zz\r\nX-Skypc-Ts: -1\r\nX-Skypc-Nonce: 00\r\nX-Skypc-Sig: 00\r\nConnection: close\r\n\r\n".to_vec()),
        ("bad Content-Length", b"POST /v1/register HTTP/1.1\r\nHost: x\r\nContent-Length: 12abc\r\n\r\n".to_vec()),
        ("two Content-Lengths", b"POST /v1/register HTTP/1.1\r\nHost: x\r\nContent-Length: 2\r\nContent-Length: 3\r\n\r\n{}".to_vec()),
    ];
    let mut chunked = b"POST /v1/register HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n".to_vec();
    for _ in 0..64 {
        chunked.extend_from_slice(format!("{:x}\r\n", 1 << 14).as_bytes());
        chunked.extend_from_slice(&big[..1 << 14]);
        chunked.extend_from_slice(b"\r\n");
    }
    chunked.extend_from_slice(b"0\r\n\r\n");
    cases.push(("1 MiB chunked body", chunked));
    let mut table = Vec::new();
    for (name, bytes) in &cases {
        let st = raw_tcp(h.api, bytes, Duration::from_secs(3)).await;
        assert!(st.is_none_or(|s| (400..500).contains(&s)), "{name}: {st:?}");
        table.push(format!("{name}: {}", st.map_or("closed".to_string(), |s| s.to_string())));
    }
    let ok = raw_tcp(h.api, b"GET /v1/register/challenge HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n", Duration::from_secs(3)).await;
    assert_eq!(ok, Some(200), "the server still answers");
    assert!(h.alive());
    row("garbage and oversized requests", &format!("{} kinds", cases.len()), "4xx or closed, never 5xx; server up",
        &table.join("; "));
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn slow_request_times_out() {
    let mut h = Harness::start(serving_cfg()).await;
    // Slow headers (one byte every 200 ms): cut after the 1 s header timeout.
    let t = Instant::now();
    let mut s = TcpStream::connect(h.api).await.unwrap();
    let mut cut_headers = None;
    for b in b"GET /v1/register/challenge HTTP/1.1\r\nHost: xxxxxxxxxxxxxxxxxxxxxxxx\r\n" {
        if s.write_all(&[*b]).await.is_err() {
            cut_headers = Some(t.elapsed());
            break;
        }
        tokio::time::sleep(Duration::from_millis(200)).await;
        let mut one = [0u8; 1];
        if let Ok(Ok(0) | Err(_)) = tokio::time::timeout(Duration::from_millis(1), s.read(&mut one)).await {
            cut_headers = Some(t.elapsed());
            break;
        }
    }
    let cut_headers = cut_headers.expect("slow headers were never cut off");
    // Deadlines are scaled by the box's load (harness::slack); the cut itself is asserted above.
    assert!(cut_headers < harness::scaled_ms(2500), "{cut_headers:?} (slack {:.2})", harness::slack());
    // Slow body (headers complete, 10 bytes every 200 ms): 408 after the 2 s request timeout.
    let t = Instant::now();
    let mut s = TcpStream::connect(h.api).await.unwrap();
    s.write_all(b"POST /v1/register HTTP/1.1\r\nHost: x\r\nContent-Length: 1000\r\n\r\n").await.unwrap();
    let mut got = Vec::new();
    for _ in 0..40 {
        if s.write_all(&[b'x'; 10]).await.is_err() {
            break;
        }
        let mut buf = [0u8; 512];
        if let Ok(Ok(n)) = tokio::time::timeout(Duration::from_millis(200), s.read(&mut buf)).await {
            got.extend_from_slice(&buf[..n]);
            if n == 0 || !got.is_empty() {
                break;
            }
        }
    }
    let body_cut = t.elapsed();
    let status = String::from_utf8_lossy(&got).get(9..12).map(str::to_string);
    assert_eq!(status.as_deref(), Some("408"), "{:?}", String::from_utf8_lossy(&got));
    assert!(body_cut < harness::scaled_ms(3500), "{body_cut:?} (slack {:.2})", harness::slack());
    // 300 slow connections held open; an honest request is still answered quickly.
    let mut slow = Vec::new();
    for _ in 0..300 {
        if let Ok(mut s) = TcpStream::connect(h.api).await {
            let _ = s.write_all(b"GET / HTTP/1.1\r\n").await;
            slow.push(s);
        }
    }
    let t = Instant::now();
    let st = raw_tcp(h.api, b"GET /v1/register/challenge HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n", Duration::from_secs(3)).await;
    let honest = t.elapsed();
    assert_eq!(st, Some(200));
    assert!(honest < harness::scaled_ms(500), "{honest:?} (slack {:.2})", harness::slack());
    drop(slow);
    assert!(h.alive());
    row("slow requests", "slow headers; slow body; 300 slow connections + honest",
        "headers cut <= 2.5 s; body 408 <= 3.5 s; honest 200 < 500 ms",
        &format!("headers cut {cut_headers:.1?}; body 408 after {body_cut:.1?}; honest {honest:.1?}"));
}

/// 2000 requests a second of garbage from many addresses for 3 s; every honest signed request is
/// answered, the median stays under 50 ms and at most one sample is over 200 ms (a p99 of about
/// 19 samples is just the maximum, which one scheduler hiccup on a shared box decides).
#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
async fn hostile_flood_does_not_starve_honest_client() {
    let mut h = Harness::start(serving_cfg()).await;
    let clock: Arc<dyn Clock> = h.clock.clone();
    let mut honest = testclient::Player::new(7, h.api, harness::AUD, clock.clone());
    honest.client_ip = Some("192.0.2.7".into());
    assert_eq!(honest.register("Ash").await.status, 200);
    let api = h.api;
    let stop = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let sent = Arc::new(std::sync::atomic::AtomicU64::new(0));
    let fivexx = Arc::new(std::sync::atomic::AtomicU64::new(0));
    let mut flood = Vec::new();
    // 40 attackers at 50 requests a second each.
    for a in 0..40u32 {
        let (stop, sent, fivexx) = (stop.clone(), sent.clone(), fivexx.clone());
        flood.push(tokio::spawn(async move {
            let mut tick = tokio::time::interval(Duration::from_millis(20));
            let mut i = 0u32;
            while !stop.load(std::sync::atomic::Ordering::Relaxed) {
                tick.tick().await;
                i += 1;
                let ip = format!("10.{}.{}.{}", a, i % 250, (i / 250) % 250);
                let req = match i % 4 {
                    0 => format!("GET /v1/friends HTTP/1.1\r\nHost: x\r\nX-Test-Client: {ip}\r\nConnection: close\r\n\r\n"),
                    1 => format!("GET /v1/friends HTTP/1.1\r\nHost: x\r\nX-Test-Client: {ip}\r\nX-Skypc-Key-Id: {}\r\nX-Skypc-Ts: 1\r\nX-Skypc-Nonce: {}\r\nX-Skypc-Sig: {}\r\nConnection: close\r\n\r\n", "ab".repeat(8), "cd".repeat(16), "ef".repeat(64)),
                    2 => format!("POST /v1/register HTTP/1.1\r\nHost: x\r\nX-Test-Client: {ip}\r\nContent-Length: 5\r\nConnection: close\r\n\r\n{{{{{{{{{{"),
                    _ => format!("GET /nope/{i} HTTP/1.1\r\nHost: x\r\nX-Test-Client: {ip}\r\nConnection: close\r\n\r\n"),
                };
                let st = raw_tcp(api, req.as_bytes(), Duration::from_secs(2)).await;
                sent.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                if st.is_some_and(|s| s >= 500) {
                    fivexx.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                }
            }
        }));
    }
    tokio::time::sleep(Duration::from_millis(300)).await;
    let t0 = Instant::now();
    let s0 = sent.load(std::sync::atomic::Ordering::Relaxed);
    let mut lat = Vec::new();
    let mut ok = 0;
    while t0.elapsed() < Duration::from_secs(3) {
        let t = Instant::now();
        if honest.signed("GET", "/v1/friends", None).await.status == 200 {
            ok += 1;
        }
        lat.push(t.elapsed());
        tokio::time::sleep(Duration::from_millis(150)).await;
    }
    let rate = (sent.load(std::sync::atomic::Ordering::Relaxed) - s0) as f64 / t0.elapsed().as_secs_f64();
    stop.store(true, std::sync::atomic::Ordering::Relaxed);
    for f in flood {
        let _ = f.await;
    }
    lat.sort();
    let n = lat.len();
    let p50 = lat[n / 2];
    let slow = lat.iter().filter(|l| **l >= harness::scaled_ms(200)).count();
    let max = lat[n - 1];
    assert!(n >= 10, "only {n} honest samples");
    assert_eq!(ok, n, "every honest request answered 200");
    assert!(rate >= 1000.0, "the flood only reached {rate:.0} req/s");
    assert!(p50 < harness::scaled_ms(50), "honest median {p50:?} under the flood (slack {:.2})", harness::slack());
    assert!(slow <= 1, "{slow} of {n} honest requests over 200 ms (x slack {:.2})", harness::slack());
    assert_eq!(fivexx.load(std::sync::atomic::Ordering::Relaxed), 0, "no 5xx for garbage");
    assert!(h.alive());
    row("hostile HTTP flood vs honest client", &format!("{rate:.0} req/s garbage from 40 tasks / many addresses, 3 s"),
        "honest all 200, median < 50 ms, at most 1 sample > 200 ms (x load slack); no 5xx", &format!("honest {ok}/{n}, p50 {p50:.1?}, max {max:.1?}, slow {slow}"));
}

/// A full scenario over real sockets with clients behind distinct addresses (trusted header),
/// then the store files and every log line are scanned for those addresses.
#[test]
fn no_address_ever_appears_in_logs_or_sqlite() {
    let dir = std::env::temp_dir().join(format!("skypc-abuse-addr-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let cfg = Config {
        store_path: dir.join("skypc.db"),
        relay_log_every_s: 1,
        drain_s: 1,
        ..serving_cfg()
    };
    let (logger, buf) = skypc_server::logging::LineLogger::capture();
    let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
    let relay_ports = tracing::subscriber::with_default(logger, || rt.block_on(full_scenario(cfg)));
    let logs = buf.lock().unwrap().clone();
    assert!(logs.contains("skypc::relay"), "the relay's counter line was captured: {logs}");
    let texts = ["198.51.100.77", "2001:db8:77::77", "2001:0db8:0077", "127.0.0.1", "::1", "::ffff:"];
    let raw: [&[u8]; 2] = [&[198, 51, 100, 77], &Ipv6Addr::new(0x2001, 0xdb8, 0x77, 0, 0, 0, 0, 0x77).octets()];
    for t in texts {
        assert!(!logs.contains(t), "address {t} in the logs:\n{logs}");
    }
    for p in &relay_ports {
        assert!(!logs.contains(&format!(":{p}")) && !logs.contains(&format!("port={p}")), "port {p} in the logs");
    }
    let mut scanned = 0;
    for f in ["skypc.db", "skypc.db-wal", "skypc.db-shm"] {
        let Ok(b) = std::fs::read(dir.join(f)) else { continue };
        scanned += b.len();
        for t in texts {
            assert!(!b.windows(t.len()).any(|w| w == t.as_bytes()), "{t} in {f}");
        }
        for r in raw {
            assert!(!b.windows(r.len()).any(|w| w == r), "raw address bytes in {f}");
        }
    }
    assert!(scanned > 0);
    let _ = std::fs::remove_dir_all(&dir);
    row("no address in logs or SQLite", "register, friends, presence, listing, join, room, relay, report, delete",
        "no address (text or raw) in logs, db, wal, shm", &format!("{} log bytes, {scanned} store bytes clean", logs.len()));
}

async fn full_scenario(cfg: Config) -> Vec<u16> {
    let h = Harness::start(cfg).await;
    let clock: Arc<dyn Clock> = h.clock.clone();
    let mut a = testclient::Player::new(1, h.api, harness::AUD, clock.clone());
    let mut b = testclient::Player::new(2, h.api, harness::AUD, clock.clone());
    a.client_ip = Some("198.51.100.77".into());
    b.client_ip = Some("2001:db8:77::77".into());
    a.build = Some(BUILD.into());
    b.build = Some(BUILD.into());
    assert_eq!(a.register("Ash").await.status, 200);
    assert_eq!(b.register("Misty").await.status, 200);
    h.clock.advance(31 * MIN);
    assert_eq!(a.friend("request", &b.tag.clone()).await.status, 200);
    assert_eq!(b.friend("accept", &a.tag.clone()).await.status, 200);
    assert_eq!(a.presence(json!("town")).await.status, 200);
    assert_eq!(b.presence(json!({"dungeon": 3})).await.status, 200);
    let lid = a.publish(listing(false)).await;
    let (_room, hticket) = a.create_room(&lid).await;
    let pending = b.join_listing(&lid).await;
    let _ = a.wait_event("join_request", 3).await;
    let ans = a.answer(&pending, true).await;
    assert_eq!(ans.status, 200, "{:?}", ans.json());
    let ticket = testclient::unhex16(b.wait_event("join_accepted", 3).await["ticket"].as_str().unwrap());
    let relay = h.relay.unwrap();
    let sa = Arc::new(tokio::net::UdpSocket::bind("127.0.0.1:0").await.unwrap());
    let sb = Arc::new(tokio::net::UdpSocket::bind("127.0.0.1:0").await.unwrap());
    let ports = vec![sa.local_addr().unwrap().port(), sb.local_addr().unwrap().port()];
    let mut ha = testclient::RelayClient::join(sa, relay, &a.key, &hticket).await.unwrap();
    let mut gb = testclient::RelayClient::join(sb, relay, &b.key, &ticket).await.unwrap();
    gb.data(0, b"hello host").await;
    assert!(ha.wait_for(|r| matches!(r, Relayed::Deliver { .. }), Duration::from_secs(2)).await.is_some());
    ha.data(wire::TO_ALL, b"hello guest").await;
    assert!(gb.wait_for(|r| matches!(r, Relayed::Deliver { .. }), Duration::from_secs(2)).await.is_some());
    // Let the relay log its counter line (every second).
    tokio::time::sleep(Duration::from_millis(1300)).await;
    assert_eq!(a.signed("POST", "/v1/reports", Some(json!({"tag": b.tag.clone(), "reason": 4}))).await.status, 200);
    assert_eq!(b.signed("DELETE", "/v1/me", None).await.status, 204);
    let Harness { mut r, tx, .. } = h;
    tx.send(true).unwrap();
    let _ = skypc_server::run::supervise(&mut r.tasks, tx.subscribe()).await;
    let _ = tokio::time::timeout(Duration::from_secs(10), skypc_server::run::finish(&mut r, 0)).await;
    ports
}

// ==========================================================================================
// Relay (state machine, fake time)

struct Member {
    addr: SocketAddr,
    conn: ConnId,
    slot: u8,
    mac: [u8; 32],
    ctr: u64,
    rx: Inbound,
}

struct Rel {
    relay: Relay,
    finder: Finder,
    now: u64,
}

fn rkey(seed: u32) -> SigningKey {
    let mut s = [0u8; 32];
    s[..4].copy_from_slice(&seed.to_be_bytes());
    s[31] = 0x77;
    SigningKey::from_bytes(&s)
}

fn eph_secret(seed: u32) -> [u8; 32] {
    let mut s = rkey(seed).to_bytes();
    s[0] ^= 0xA5;
    s
}

fn ip4(a: u8, b: u8, c: u8, d: u8, port: u16) -> SocketAddr {
    SocketAddr::new(IpAddr::V4(Ipv4Addr::new(a, b, c, d)), port)
}

fn ip6(a: u16, b: u16, c: u16, d: u16, port: u16) -> SocketAddr {
    SocketAddr::new(IpAddr::V6(Ipv6Addr::new(0x2001, a, b, c, d, 0, 0, 1)), port)
}

impl Rel {
    fn new(config: &Config) -> Self {
        let clock = Arc::new(TestClock::new(harness::T0));
        let hub = Arc::new(Hub::new(config, clock as Arc<dyn Clock>, Arc::new(MemoryKeys::default()), Arc::new(NoBans)));
        let finder = Finder::new(config, hub, Arc::new(NoBans));
        let relay = Relay::new(config, &finder, harness::T0);
        Self { relay, finder, now: harness::T0 }
    }

    fn send(&mut self, from: SocketAddr, d: &[u8]) -> Vec<Out> {
        let mut out = Vec::new();
        self.relay.handle(self.now, from, d, &mut out);
        out
    }

    fn cookie(&mut self, addr: SocketAddr) -> Option<[u8; 16]> {
        let o = self.send(addr, &client::hello());
        o.first().filter(|o| o.bytes[1] == ty::COOKIE).map(|o| o.bytes[2..18].try_into().unwrap())
    }

    /// HELLO + JOIN; the member if WELCOME came.
    fn join(&mut self, seed: u32, addr: SocketAddr, ticket: &Ticket) -> Option<Member> {
        let key = rkey(seed);
        let c = self.cookie(addr)?;
        let es = eph_secret(seed);
        let ep = x25519_public(&es);
        let sig = key.sign(&wire::join_signed_bytes(&c, ticket, &ep)).to_bytes();
        let out = self.send(addr, &client::join(&c, ticket, &pk(&key), &ep, &sig));
        let w = out.iter().find(|o| o.dst == addr && o.bytes[1] == ty::WELCOME)?;
        let s = client::accept_welcome(&w.bytes, &c, ticket, &es, &ep)?;
        Some(Member { addr, conn: s.conn, slot: s.slot, mac: s.up, ctr: 0, rx: s.inbound })
    }

    /// A room of host `seed` and `guests` guests on 203.0.`net`.x.
    fn room(&mut self, seed: u32, guests: u32, net: u8) -> (RoomId, Member, Vec<Member>) {
        let gpk: Vec<[u8; 32]> = (1..=guests).map(|i| pk(&rkey(seed + i))).collect();
        let (rid, ht, gts) = self.finder.room_with_tickets(&pk(&rkey(seed)), &gpk, IpAddr::V4(Ipv4Addr::new(203, 0, net, 1)), self.now).unwrap();
        let h = self.join(seed, ip4(203, 0, net, 1, 40_000), &ht).unwrap();
        let mut gs = Vec::new();
        for (i, (t, _)) in gts.iter().enumerate() {
            let i = u32::try_from(i).unwrap();
            gs.push(self.join(seed + 1 + i, ip4(203, 0, net, 10 + u8::try_from(i).unwrap(), 41_000), t).unwrap());
        }
        (rid, h, gs)
    }

    fn data(&mut self, m: &mut Member, to: u8, body: &[u8]) -> (Vec<u8>, Vec<Out>) {
        m.ctr += 1;
        let d = client::data(&m.mac, &m.conn, m.ctr, to, body);
        let out = self.send(m.addr, &d);
        (d, out)
    }

    fn tick_to(&mut self, t: u64) {
        let mut out = Vec::new();
        while self.now + 1000 <= t {
            self.now += 1000;
            self.relay.tick(self.now, &mut out);
        }
        self.now = t;
    }
}

fn open_delivers(out: &[Out], m: &mut Member) -> usize {
    out.iter().filter(|o| o.dst == m.addr).filter_map(|o| m.rx.open(&o.bytes)).filter(|r| matches!(r, Relayed::Deliver { .. })).count()
}

/// Bytes in and out per message type, from unproven or spoofed sources: out / in must stay
/// at or below 1 for every type, and nothing may go to anyone but the source.
#[test]
fn forged_source_udp_flood_has_no_amplification() {
    let config = Config::default();
    let mut e = Rel::new(&config);
    let (_rid, mut h, gs) = e.room(10, 3, 5);
    let before = e.relay.conn_count();
    let attacker = rkey(900);
    let ep = x25519_public(&eph_secret(900));
    let wrong = [0x11u8; 32];
    // A captured, valid host broadcast (on-path attacker) to replay from the host's address.
    let (captured, fan) = e.data(&mut h, wire::TO_ALL, &[0xAB; 200]);
    let fan_bytes: usize = fan.iter().map(|o| o.bytes.len()).sum();
    let mut rng = 0x9E37_79B9_7F4A_7C15u64;
    let mut next = move || {
        rng ^= rng >> 12;
        rng ^= rng << 25;
        rng ^= rng >> 27;
        rng.wrapping_mul(0x2545_F491_4F6C_DD1D)
    };
    let mut kinds: Vec<(&str, u64, u64, f64)> = Vec::new();
    let mut worst = 0f64;
    let kinds_list = [
        "HELLO", "HELLO dirty pad", "JOIN forged cookie", "JOIN own cookie bad ticket", "RESUME forged cookie",
        "RESUME own cookie junk", "REBIND spoofed", "DATA spoofed", "KEEP spoofed", "LEAVE spoofed", "KICK spoofed",
        "TRANSFER spoofed", "DATA replayed capture", "relay->client types", "REBIND fresh spoofed source",
        "random garbage",
    ];
    for (ki, name) in kinds_list.iter().enumerate() {
        let (mut bin, mut bout, mut pmax) = (0u64, 0u64, 0f64);
        for i in 0..2000u32 {
            // Fresh spoofed sources over many /16s (the sketch tiers answer per source).
            let [a, b, c, d] = i.wrapping_mul(2_654_435_761).to_be_bytes();
            let src = ip4(1 + a % 200, b, c, d, 1024 + u16::try_from(i % 60000).unwrap());
            let mem = if i % 2 == 0 { &h } else { &gs[usize::try_from(i).unwrap() % 3] };
            let cookie = [u8::try_from(i % 256).unwrap(); 16];
            let (from, d): (SocketAddr, Vec<u8>) = match ki {
                0 => (src, client::hello()),
                1 => {
                    let mut x = client::hello();
                    x[63] = 1;
                    (src, x)
                }
                2 => (src, client::join(&cookie, &[7; 16], &pk(&attacker), &ep, &[3; 64])),
                3 => {
                    // The attacker's own address (it can read the cookie): REFUSED only.
                    let own = ip6(0xdb8, u16::try_from(i % 4000).unwrap(), 1, 1, 5000);
                    let Some(c) = e.cookie(own) else { continue };
                    let t = [u8::try_from(i % 256).unwrap(); 16];
                    let sig = attacker.sign(&wire::join_signed_bytes(&c, &t, &ep)).to_bytes();
                    (own, client::join(&c, &t, &pk(&attacker), &ep, &sig))
                }
                4 => (src, client::resume(&cookie, &[0; skypc_server::relay::credential::CRED_LEN], &pk(&attacker), &ep, &[3; 64],
                    &[0; skypc_server::relay::credential::ROSTER_LEN], &[0; skypc_server::relay::credential::KICKED_LEN])),
                5 => {
                    let own = ip6(0xdb9, u16::try_from(i % 4000).unwrap(), 1, 1, 5000);
                    let Some(c) = e.cookie(own) else { continue };
                    (own, client::resume(&c, &[9; skypc_server::relay::credential::CRED_LEN], &pk(&attacker), &ep, &[3; 64],
                        &[0; skypc_server::relay::credential::ROSTER_LEN], &[0; skypc_server::relay::credential::KICKED_LEN]))
                }
                6 => (mem.addr, client::rebind(&wrong, &mem.conn, 1_000 + u64::from(i), &cookie)),
                7 => (mem.addr, client::data(&wrong, &mem.conn, 1_000 + u64::from(i), wire::TO_ALL, &[0xCD; 200])),
                8 => (mem.addr, client::keep(&wrong, &mem.conn, 1_000 + u64::from(i))),
                9 => (mem.addr, client::leave(&wrong, &mem.conn, 1_000 + u64::from(i))),
                10 => (mem.addr, client::kick(&wrong, &mem.conn, 1_000 + u64::from(i), 1)),
                11 => (mem.addr, client::transfer(&wrong, &mem.conn, 1_000 + u64::from(i))),
                12 => (h.addr, captured.clone()),
                13 => {
                    let t = [ty::COOKIE, ty::WELCOME, ty::REFUSED, ty::DELIVER, ty::KEEP_ACK, ty::PEER, ty::GONE, ty::REBOUND][i as usize % 8];
                    let mut x = vec![0u8; 18 + (i as usize % 200)];
                    x[0] = wire::VERSION;
                    x[1] = t;
                    (src, x)
                }
                // A member's conn id (sniffed) from a fresh spoofed address, half with a junk MAC
                // and half with the member's real MAC (an on-path capture re-sent from elsewhere)
                // and a cookie the spoofer cannot have read: no reply larger than the request,
                // and the member stays where it is.
                14 => {
                    let key = if i % 2 == 0 { &wrong } else { &mem.mac };
                    (src, client::rebind(key, &mem.conn, 100_000 + u64::from(i), &cookie))
                }
                _ => {
                    let len = usize::try_from(next() % 1400).unwrap();
                    let mut x: Vec<u8> = (0..len).map(|_| u8::try_from(next() & 0xFF).unwrap()).collect();
                    if len > 1 && i % 2 == 0 {
                        x[0] = wire::VERSION;
                    }
                    (if i % 3 == 0 { mem.addr } else { src }, x)
                }
            };
            let out = e.send(from, &d);
            let o: usize = out.iter().map(|x| x.bytes.len()).sum();
            assert!(out.iter().all(|x| x.dst == from), "{name}: a reply went to someone else");
            bin += d.len() as u64;
            bout += o as u64;
            pmax = pmax.max(ratio(o as u64, d.len() as u64));
            if i % 400 == 399 {
                e.now += 1000;
            }
        }
        let r = ratio(bout, bin);
        assert!(r <= 1.0 && pmax <= 1.0, "{name}: amplification {r:.3} (worst packet {pmax:.3})");
        worst = worst.max(pmax);
        kinds.push((name, bin, bout, pmax));
    }
    assert_eq!(e.relay.conn_count(), before, "no member moved, kicked or removed by forged packets");
    // Every member is still at its own address: the host's broadcast reaches all three guests.
    e.tick_to(e.now);
    let (_, fan) = e.data(&mut h, wire::TO_ALL, &[0xEF; 50]);
    let mut dsts: Vec<SocketAddr> = fan.iter().map(|o| o.dst).collect();
    dsts.sort();
    let mut want: Vec<SocketAddr> = gs.iter().map(|g| g.addr).collect();
    want.sort();
    assert_eq!(dsts, want, "a forged REBIND moved a member");
    for (name, bin, bout, pmax) in &kinds {
        row("UDP amplification (unproven/spoofed)", name, "out/in <= 1, replies only to the source",
            &format!("in {bin} B, out {bout} B, ratio {:.3}, worst packet {pmax:.3}", ratio(*bout, *bin)));
    }
    // For the record: an authenticated host broadcast fans out to its proven members only.
    row("UDP fan-out (authenticated host DATA to 3 guests)", "200 B body", "proven addresses only, room budget",
        &format!("in {} B, out {fan_bytes} B ({:.2}x)", captured.len(), ratio(fan_bytes as u64, captured.len() as u64)));
    println!("worst unproven ratio {worst:.3}");
}

/// HELLO and JOIN floods from one /64, one /48 (all its /64s), one /32 and many /32s: cookies
/// and verifies per tier, an honest source elsewhere, no state.
#[test]
fn hello_and_join_floods_from_many_sources_and_64s() {
    let config = Config::default();
    let mut e = Rel::new(&config);
    let honest = ip6(0xbeef, 1, 1, 1, 9);
    let mut lines = Vec::new();
    // (name, source of packet i, expected cookie bound per second)
    type Src = Box<dyn Fn(u32) -> SocketAddr>;
    let tiers: [(&str, Src, u64); 3] = [
        ("one /64", Box::new(|i| SocketAddr::new(IpAddr::V6(Ipv6Addr::new(0x2001, 0xdb8, 1, 1, 0, 0, u16::try_from(i >> 16).unwrap(), u16::try_from(i & 0xFFFF).unwrap())), 7)), u64::from(config.relay_hello_per_src_per_s)),
        ("one /48 (65536 /64s)", Box::new(|i| ip6(0xdb8, 2, u16::try_from(i % 65536).unwrap(), 1, 7)), u64::from(config.relay_hello_per_48_per_s)),
        ("one /32 (many /48s)", Box::new(|i| ip6(0xdb8, u16::try_from(i % 65536).unwrap(), 3, 1, 7)), u64::from(config.relay_hello_per_32_per_s)),
    ];
    let mut honest_ok = 0;
    for (name, src, bound) in &tiers {
        e.now += 2000;
        let sent = 100_000u32;
        let mut cookies = 0u64;
        for i in 0..sent {
            if !e.send(src(i), &client::hello()).is_empty() {
                cookies += 1;
            }
        }
        // The hash sketch may merge a few sources: a small slack above the configured rate.
        assert!(cookies <= bound + bound / 10 + 2, "{name}: {cookies} cookies in one second (bound {bound})");
        if e.cookie(honest).is_some() {
            honest_ok += 1;
        }
        lines.push(format!("{name}: {cookies}/{sent}"));
    }
    assert_eq!(honest_ok, 3, "an honest source in another /32 still gets a cookie");
    assert_eq!((e.relay.conn_count(), e.relay.room_count()), (0, 0));
    row("HELLO flood by prefix", "100k HELLO in 1 s per tier", "cookies <= tier rate (+10 %); honest elsewhere answered; no state",
        &format!("{}; honest {honest_ok}/3", lines.join("; ")));

    // JOIN with valid cookies (the attacker owns the addresses) and junk tickets: verifies are
    // bounded by the JOIN tiers and the global JOIN bucket.
    let mut e = Rel::new(&config);
    let attacker = rkey(901);
    let ep = x25519_public(&eph_secret(901));
    let mut cookies: Vec<(SocketAddr, [u8; 16])> = Vec::new();
    for i in 0..2000u16 {
        // 2000 /64s in 40 /48s of 8 /32s.
        let a = ip6(0xd00 + (i % 8), i % 40, i, 1, 9);
        if let Some(c) = e.cookie(a) {
            cookies.push((a, c));
        }
        if i % 300 == 299 {
            e.now += 1000;
        }
    }
    e.now += 1000;
    let before = e.relay.stats().refused;
    let mut sent = 0u64;
    for round in 0..10u8 {
        for (a, c) in &cookies {
            let t = [round; 16];
            let sig = attacker.sign(&wire::join_signed_bytes(c, &t, &ep)).to_bytes();
            let _ = e.send(*a, &client::join(c, &t, &pk(&attacker), &ep, &sig));
            sent += 1;
        }
    }
    let verifies = e.relay.stats().refused - before;
    let bound = u64::from(config.relay_join_global_burst);
    assert!(verifies <= bound, "{verifies} signature checks in one second from 8 /32s (bound {bound})");
    // An honest joiner on another /32 in the next second.
    e.now += 1000;
    let gk = pk(&rkey(950));
    let (_rid, _ht, gts) = e.finder.room_with_tickets(&pk(&rkey(949)), &[gk], IpAddr::V4(Ipv4Addr::new(203, 0, 9, 1)), e.now).unwrap();
    let joined = e.join(950, ip4(203, 0, 9, 10, 5), &gts[0].0).is_some();
    assert!(joined, "an honest JOIN right after the flood");
    row("JOIN flood, valid cookies, junk tickets", &format!("{sent} JOINs from 2000 /64s of 8 /32s in 1 s"),
        &format!("signature checks <= {bound}/s; honest JOIN next second"),
        &format!("checks {verifies} ({:.3} per attacker JOIN); honest joined {joined}", ratio(verifies, sent)));
}

/// Random 128-bit tickets: never a hit; every guess costs one bounded signature check.
#[test]
fn ticket_guessing_is_hopeless_and_bounded() {
    let config = Config::default();
    let mut e = Rel::new(&config);
    // Real rooms with live tickets to guess.
    for r in 0..50u32 {
        let g: Vec<[u8; 32]> = (1..=3).map(|i| pk(&rkey(10_000 + r * 4 + i))).collect();
        e.finder.room_with_tickets(&pk(&rkey(10_000 + r * 4)), &g, IpAddr::V4(Ipv4Addr::new(203, 1, u8::try_from(r).unwrap(), 1)), e.now).unwrap();
    }
    let attacker = rkey(902);
    let ep = x25519_public(&eph_secret(902));
    let src = ip4(198, 18, 0, 1, 7);
    let (mut sent, mut joined, mut checked) = (0u64, 0u64, 0u64);
    let mut seed = 0x1234_5678_9abc_def0u64;
    for _sec in 0..60 {
        e.now += 1000;
        let Some(c) = e.cookie(src) else { continue };
        for _ in 0..100 {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            let mut t = [0u8; 16];
            t[..8].copy_from_slice(&seed.to_be_bytes());
            t[8..].copy_from_slice(&seed.rotate_left(17).to_be_bytes());
            let sig = attacker.sign(&wire::join_signed_bytes(&c, &t, &ep)).to_bytes();
            let before = e.relay.stats().refused;
            let out = e.send(src, &client::join(&c, &t, &pk(&attacker), &ep, &sig));
            checked += e.relay.stats().refused - before;
            joined += u64::from(out.iter().any(|o| o.bytes[1] == ty::WELCOME));
            sent += 1;
        }
    }
    let bound = u64::from(config.relay_join_per_src_per_s) * 60 + 5;
    assert_eq!(joined, 0);
    assert!(checked <= bound, "{checked} guesses checked from one address in 60 s (bound {bound})");
    row("ticket guessing", &format!("{sent} random tickets from one address in 60 s, 200 live tickets"),
        &format!("0 hits; checked <= {bound}"), &format!("hits {joined}; checked {checked}; p(hit) per guess <= 200/2^128"));
}

/// A guest floods max-size DATA at 2000/s; the host and the other guest keep >= 90 % of their
/// 20 packets/s of 200 B.
#[test]
fn member_flood_inside_a_room_keeps_others_served() {
    let config = Config::default();
    let mut e = Rel::new(&config);
    let (_rid, mut h, mut gs) = e.room(10, 2, 1);
    let mut b = gs.pop().unwrap();
    let mut a = gs.pop().unwrap();
    let (mut b_sent, mut b_got, mut h_sent, mut h_got, mut a_sent, mut a_fwd) = (0, 0, 0, 0, 0, 0);
    let start = e.now;
    for step in 0..1000u64 {
        // 10 ms steps, 10 s in all.
        e.tick_to(start + step * 10);
        for _ in 0..20 {
            let (_, out) = e.data(&mut a, 0, &[0xAA; 1100]);
            a_sent += 1;
            a_fwd += out.len();
        }
        if step % 5 == 0 {
            let (_, out) = e.data(&mut b, 0, &[0xBB; 200]);
            b_sent += 1;
            b_got += open_delivers(&out, &mut h);
            let to = b.slot;
            let (_, out) = e.data(&mut h, to, &[0xCC; 200]);
            h_sent += 1;
            h_got += open_delivers(&out, &mut b);
        }
    }
    let (rb, rh) = (ratio(b_got as u64, b_sent as u64), ratio(h_got as u64, h_sent as u64));
    assert!(rb >= 0.9 && rh >= 0.9, "honest delivery under a member flood: guest {rb:.3}, host {rh:.3}");
    row("member flood inside a room", &format!("guest A: {a_sent} x 1100 B in 10 s (2000/s)"),
        "other guest and host keep >= 90 %",
        &format!("guest B {b_got}/{b_sent}, host {h_got}/{h_sent}; A forwarded {a_fwd} ({:.1} %)", 100.0 * ratio(a_fwd as u64, a_sent)));
}

/// Oversized, truncated and random datagrams: no answer, no state, one parse each.
#[test]
fn large_truncated_and_garbage_datagram_floods() {
    let config = Config::default();
    let mut e = Rel::new(&config);
    let (_rid, h, gs) = e.room(10, 2, 1);
    let before = (e.relay.conn_count(), e.relay.room_count());
    let m0 = e.relay.stats().malformed;
    let valid = [client::hello(), client::keep(&h.mac, &h.conn, 5), client::data(&gs[0].mac, &gs[0].conn, 5, 0, &[1; 300]), client::leave(&gs[1].mac, &gs[1].conn, 5)];
    let mut sent = 0u64;
    let mut answered = 0usize;
    let t = Instant::now();
    // Every truncation of valid messages, from the members' own addresses.
    for v in &valid {
        for cut in 0..v.len() {
            if v[1] == ty::DATA && cut >= wire::DATA_OVERHEAD {
                continue;
            }
            answered += e.send(gs[1].addr, &v[..cut]).len();
            sent += 1;
        }
    }
    // Oversized: 1201 .. 65507 bytes.
    for len in (wire::MAX_DATAGRAM + 1..=65_507).step_by(397) {
        let mut d = vec![0u8; len];
        d[0] = wire::VERSION;
        d[1] = ty::DATA;
        answered += e.send(h.addr, &d).len();
        sent += 1;
    }
    // 200k random datagrams.
    let mut s = 0x2545_F491_4F6C_DD1Du64;
    for i in 0..200_000u32 {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        let len = usize::try_from(s % 1300).unwrap();
        let mut d: Vec<u8> = (0..len).map(|j| u8::try_from((s >> (j % 56)) & 0xFF).unwrap()).collect();
        if len > 1 {
            d[0] = wire::VERSION;
        }
        let src = if i % 2 == 0 { h.addr } else { ip4(9, 9, u8::try_from(i % 250).unwrap(), 1, 9) };
        answered += e.send(src, &d).iter().filter(|o| o.bytes[1] != ty::COOKIE).count();
        sent += 1;
    }
    let per = t.elapsed() / u32::try_from(sent).unwrap();
    assert_eq!(answered, 0, "no answer to malformed datagrams");
    assert_eq!((e.relay.conn_count(), e.relay.room_count()), before);
    let malformed = e.relay.stats().malformed - m0;
    assert!(malformed >= sent * 9 / 10, "{malformed} of {sent} counted malformed");
    row("oversized / truncated / garbage datagrams", &format!("{sent} datagrams"), "no answer, no state change",
        &format!("answers {answered}; malformed {malformed}; {per:.1?} per datagram (this build)"));
}
