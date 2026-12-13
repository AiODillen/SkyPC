//! A Rust client for both protocols of `docs/superpowers/specs/online-wire.md`: the signed HTTP
//! API (register, friends, presence, events, the party finder) and the UDP relay (HELLO,
//! COOKIE, JOIN, WELCOME, RESUME, DATA, KEEP, KICK, LEAVE, REBIND, sealed inbound), plus the
//! end-to-end encryption the clients run between them (the relay never sees it).
//!
//! It is the reference the game client follows and the driver of the end-to-end tests. Test
//! code: unwraps and panics are fine here.
#![allow(dead_code, clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing, clippy::panic)]

use std::collections::{HashMap, VecDeque};
use std::net::SocketAddr;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use chacha20poly1305::aead::{Aead, KeyInit, Payload};
use chacha20poly1305::{XChaCha20Poly1305, XNonce};
use ed25519_dalek::{Signature, Signer, SigningKey, VerifyingKey};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use skypc_server::auth::{canonical, key_id};
use skypc_server::finder::key_hash;
use skypc_server::register::{Challenge, solve_pow};
use skypc_server::relay::credential::{self, CRED_LEN, ROSTER_LEN};
use skypc_server::relay::replay::ReplayWindow;
use skypc_server::relay::session::{random32, x25519, x25519_public};
use skypc_server::relay::wire::client::{self, Relayed, Session};
use skypc_server::relay::wire::{self, ty};
use skypc_server::Clock;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpStream, UdpSocket};

pub fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

pub fn unhex(s: &str) -> Vec<u8> {
    assert!(s.len().is_multiple_of(2), "{s}");
    (0..s.len()).step_by(2).map(|i| u8::from_str_radix(&s[i..i + 2], 16).unwrap()).collect()
}

pub fn unhex16(s: &str) -> [u8; 16] {
    unhex(s).try_into().unwrap()
}

// ------------------------------------------------------------------------------------------
// HTTP/1.1 over a plain TCP connection (TLS ends at the reverse proxy in production).

/// An HTTP answer.
#[derive(Debug, Clone)]
pub struct Resp {
    pub status: u16,
    pub headers: Vec<(String, String)>,
    pub body: Vec<u8>,
}

impl Resp {
    pub fn json(&self) -> Value {
        serde_json::from_slice(&self.body).unwrap_or(Value::Null)
    }

    pub fn header(&self, name: &str) -> Option<&str> {
        self.headers.iter().find(|(k, _)| k.eq_ignore_ascii_case(name)).map(|(_, v)| v.as_str())
    }
}

fn dechunk(mut b: &[u8]) -> Vec<u8> {
    let mut out = Vec::new();
    loop {
        let Some(i) = b.windows(2).position(|w| w == b"\r\n") else { return out };
        let n = usize::from_str_radix(std::str::from_utf8(&b[..i]).unwrap().trim(), 16).unwrap();
        if n == 0 {
            return out;
        }
        out.extend_from_slice(&b[i + 2..i + 2 + n]);
        b = &b[i + 2 + n + 2..];
    }
}

/// One request on its own connection (`Connection: close`).
pub async fn http(addr: SocketAddr, method: &str, path: &str, headers: &[(&str, String)], body: &[u8]) -> Resp {
    let mut s = TcpStream::connect(addr).await.unwrap();
    let mut req = format!("{method} {path} HTTP/1.1\r\nHost: skypc\r\nConnection: close\r\nContent-Length: {}\r\n", body.len());
    if !body.is_empty() {
        req.push_str("Content-Type: application/json\r\n");
    }
    for (k, v) in headers {
        req.push_str(&format!("{k}: {v}\r\n"));
    }
    req.push_str("\r\n");
    s.write_all(req.as_bytes()).await.unwrap();
    s.write_all(body).await.unwrap();
    let mut raw = Vec::new();
    s.read_to_end(&mut raw).await.unwrap();
    let split = raw.windows(4).position(|w| w == b"\r\n\r\n").expect("no header end");
    let head = String::from_utf8_lossy(&raw[..split]).to_string();
    let mut lines = head.split("\r\n");
    let status = lines.next().unwrap().split(' ').nth(1).unwrap().parse().unwrap();
    let headers: Vec<(String, String)> = lines
        .filter_map(|l| l.split_once(':').map(|(k, v)| (k.trim().to_ascii_lowercase(), v.trim().to_string())))
        .collect();
    let rest = &raw[split + 4..];
    let chunked = headers.iter().any(|(k, v)| k == "transfer-encoding" && v.contains("chunked"));
    Resp { status, headers, body: if chunked { dechunk(rest) } else { rest.to_vec() } }
}

/// The four signature headers of a signed request (see the wire document, "Signed requests").
pub fn sign_headers(
    key: &SigningKey,
    audience: &str,
    method: &str,
    path: &str,
    body: &[u8],
    ts_ms: u64,
    nonce: &[u8; 16],
) -> Vec<(&'static str, String)> {
    let kid = key_id(&key.verifying_key().to_bytes());
    let msg = canonical(audience, method, path, body, ts_ms, nonce, &kid);
    let sig = key.sign(&msg).to_bytes();
    vec![
        ("X-Skypc-Key-Id", hex(&kid)),
        ("X-Skypc-Ts", ts_ms.to_string()),
        ("X-Skypc-Nonce", hex(nonce)),
        ("X-Skypc-Sig", hex(&sig)),
    ]
}

/// A player: an Ed25519 identity and the API.
pub struct Player {
    pub key: SigningKey,
    pub api: SocketAddr,
    pub audience: String,
    pub clock: Arc<dyn Clock>,
    pub tag: String,
    /// Server time minus local time, from `X-Server-Time` (clients correct their clock with it).
    pub offset_ms: i64,
    pub build: Option<String>,
    /// Sent as `X-Test-Client` (a server configured to trust that header takes it as the
    /// client's address; the abuse suite uses it to give each client its own address).
    pub client_ip: Option<String>,
    nonces: u64,
}

impl Player {
    pub fn new(seed: u8, api: SocketAddr, audience: &str, clock: Arc<dyn Clock>) -> Self {
        let mut s = [seed; 32];
        s[31] = 0xC1;
        Self {
            key: SigningKey::from_bytes(&s),
            api,
            audience: audience.to_string(),
            clock,
            tag: String::new(),
            offset_ms: 0,
            build: None,
            client_ip: None,
            nonces: 0,
        }
    }

    pub fn public(&self) -> [u8; 32] {
        self.key.verifying_key().to_bytes()
    }

    pub fn key_hash(&self) -> [u8; 32] {
        key_hash(&self.public())
    }

    fn now(&self) -> u64 {
        self.clock.now_ms().saturating_add_signed(self.offset_ms)
    }

    /// A signed request. A `401 clock` with `X-Server-Time` is retried once with the corrected
    /// offset (not during the start-up warm-up, which also sends `Retry-After`).
    pub async fn signed(&mut self, method: &str, path: &str, body: Option<Value>) -> Resp {
        let body = body.map(|b| serde_json::to_vec(&b).unwrap()).unwrap_or_default();
        for attempt in 0..2 {
            self.nonces += 1;
            let mut nonce = [0u8; 16];
            nonce[..8].copy_from_slice(&self.nonces.to_be_bytes());
            nonce[8..].copy_from_slice(&self.public()[..8]);
            let mut h = sign_headers(&self.key, &self.audience, method, path, &body, self.now(), &nonce);
            if let Some(b) = &self.build {
                h.push(("X-Skypc-Build", b.clone()));
            }
            if let Some(ip) = &self.client_ip {
                h.push(("X-Test-Client", ip.clone()));
            }
            let r = http(self.api, method, path, &h, &body).await;
            let clock_err = r.status == 401 && r.json()["error"] == "clock" && r.header("retry-after").is_none();
            if attempt == 0 && clock_err && let Some(t) = r.header("x-server-time").and_then(|t| t.parse::<i64>().ok()) {
                self.offset_ms = t - i64::try_from(self.clock.now_ms()).unwrap();
                continue;
            }
            return r;
        }
        unreachable!()
    }

    /// `GET /v1/register/challenge`, the proof of work, `POST /v1/register`.
    pub async fn register(&mut self, name: &str) -> Resp {
        let via: Vec<(&str, String)> = self.client_ip.iter().map(|ip| ("X-Test-Client", ip.clone())).collect();
        let ch = http(self.api, "GET", "/v1/register/challenge", &via, b"").await;
        assert_eq!(ch.status, 200, "{:?}", ch.json());
        let ch: Challenge = serde_json::from_slice(&ch.body).unwrap();
        let pow = solve_pow(&ch, &self.public());
        let body = json!({"public_key": hex(&self.public()), "name": name, "region": "eu", "challenge": ch, "pow": pow});
        let r = self.signed("POST", "/v1/register", Some(body)).await;
        if r.status == 200 {
            self.tag = r.json()["tag"].as_str().unwrap().to_string();
        }
        r
    }

    pub async fn friend(&mut self, action: &str, tag: &str) -> Resp {
        self.signed("POST", &format!("/v1/friends/{action}"), Some(json!({ "tag": tag }))).await
    }

    pub async fn friends(&mut self) -> Value {
        self.signed("GET", "/v1/friends", None).await.json()
    }

    pub async fn presence(&mut self, status: Value) -> Resp {
        self.signed("POST", "/v1/presence", Some(json!({ "status": status, "hidden": false }))).await
    }

    /// One long-poll of up to `wait_s` seconds.
    pub async fn events(&mut self, wait_s: u64) -> Vec<Value> {
        let r = self.signed("GET", &format!("/v1/events?wait={wait_s}"), None).await;
        assert_eq!(r.status, 200, "{:?}", r.json());
        r.json().as_array().cloned().unwrap_or_default()
    }

    /// Poll until an event of `kind` arrives (at most `tries` polls of one second).
    pub async fn wait_event(&mut self, kind: &str, tries: usize) -> Value {
        for _ in 0..tries {
            for e in self.events(1).await {
                if e["type"] == kind {
                    return e;
                }
            }
        }
        panic!("no {kind} event");
    }

    pub async fn publish(&mut self, listing: Value) -> String {
        let r = self.signed("POST", "/v1/listings", Some(listing)).await;
        assert_eq!(r.status, 201, "{:?}", r.json());
        r.json()["id"].as_str().unwrap().to_string()
    }

    pub async fn listings(&mut self) -> Vec<Value> {
        self.signed("GET", "/v1/listings", None).await.json().as_array().cloned().unwrap_or_default()
    }

    /// `POST /v1/listings/{id}/join`: the pending join id.
    pub async fn join_listing(&mut self, id: &str) -> String {
        let r = self.signed("POST", &format!("/v1/listings/{id}/join"), None).await;
        assert_eq!(r.status, 202, "{:?}", r.json());
        r.json()["pending_id"].as_str().unwrap().to_string()
    }

    pub async fn answer(&mut self, pending: &str, accept: bool) -> Resp {
        self.signed("POST", &format!("/v1/joins/{pending}/answer"), Some(json!({ "accept": accept }))).await
    }

    /// `POST /v1/rooms {listing_id}`: room id and the host's ticket.
    pub async fn create_room(&mut self, listing: &str) -> ([u8; 16], [u8; 16]) {
        let r = self.signed("POST", "/v1/rooms", Some(json!({ "listing_id": listing }))).await;
        assert_eq!(r.status, 201, "{:?}", r.json());
        let j = r.json();
        (unhex16(j["room"].as_str().unwrap()), unhex16(j["ticket"].as_str().unwrap()))
    }
}

// ------------------------------------------------------------------------------------------
// The relay.

/// Why a relay handshake gave up.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RelayError {
    /// No COOKIE after the HELLO retries.
    NoCookie,
    /// REFUSED (a hint: it is not authenticated).
    Refused,
    /// No (valid) WELCOME in time: the ticket may be spent; get a new one.
    Lost,
}

/// A host's RESUME retries, milliseconds: the guest's schedule (a REFUSED may be temporary).
pub const HOST_RETRY_MS: [u64; 8] = GUEST_RETRY_MS;
/// A guest's RESUME retries, milliseconds: about 60 s in all, the time its slot is kept.
pub const GUEST_RETRY_MS: [u64; 8] = [500, 1_000, 2_000, 4_000, 8_000, 15_000, 15_000, 15_000];

/// `ms` +-25 %, random.
pub fn jitter(ms: u64) -> u64 {
    let r = u64::from(random32()[0]); // 0..=255
    ms * (192 + r / 2) / 256 // 75 % .. 125 %
}

/// HELLO until a COOKIE comes: 5 tries, waiting 250 ms, 500 ms, 1 s, 2 s, 4 s.
pub async fn hello(sock: &UdpSocket, relay: SocketAddr) -> Result<[u8; 16], RelayError> {
    let mut buf = [0u8; 1500];
    for i in 0..5 {
        sock.send_to(&client::hello(), relay).await.unwrap();
        let wait = Duration::from_millis(250 << i);
        let deadline = tokio::time::Instant::now() + wait;
        while let Ok(Ok((n, from))) = tokio::time::timeout_at(deadline, sock.recv_from(&mut buf)).await {
            if from == relay && n == wire::COOKIE_LEN && buf[..2] == [wire::VERSION, ty::COOKIE] {
                return Ok(buf[2..18].try_into().unwrap());
            }
        }
    }
    Err(RelayError::NoCookie)
}

/// A relay connection.
pub struct RelayClient {
    pub sock: Arc<UdpSocket>,
    pub relay: SocketAddr,
    pub key: SigningKey,
    pub sess: Session,
    pub ctr: u64,
    /// The newest resume credential and its roster.
    pub cred: Option<([u8; CRED_LEN], [u8; ROSTER_LEN])>,
    /// Key hash of each member's slot, from PEER.
    pub peers: HashMap<u8, [u8; 32]>,
    /// (Host) key hashes kicked from this room, newest last: the next RESUME lists them.
    pub kicked: Vec<[u8; 32]>,
    /// Opened messages not taken yet.
    pub inbox: VecDeque<Relayed>,
}

async fn handshake(
    sock: Arc<UdpSocket>,
    relay: SocketAddr,
    key: &SigningKey,
    make: impl Fn(&[u8; 16], &[u8; 32]) -> (Vec<u8>, [u8; 16]),
) -> Result<RelayClient, RelayError> {
    let cookie = hello(&sock, relay).await?;
    let es = random32();
    let ep = x25519_public(&es);
    let (datagram, ticket) = make(&cookie, &ep);
    sock.send_to(&datagram, relay).await.unwrap();
    let mut buf = [0u8; 1500];
    let deadline = tokio::time::Instant::now() + Duration::from_secs(2);
    let mut early = Vec::new();
    while let Ok(Ok((n, from))) = tokio::time::timeout_at(deadline, sock.recv_from(&mut buf)).await {
        let d = &buf[..n];
        if from != relay {
            continue;
        }
        if d == wire::refused() {
            return Err(RelayError::Refused);
        }
        // PEERs may race the WELCOME: keep them for after.
        if d.get(1) != Some(&ty::WELCOME) {
            early.push(d.to_vec());
            continue;
        }
        // A forged or blind WELCOME fails its MAC: ignore it and keep waiting.
        let Some(sess) = client::accept_welcome(d, &cookie, &ticket, &es, &ep) else { continue };
        let mut c = RelayClient {
            sock: sock.clone(),
            relay,
            key: key.clone(),
            sess,
            ctr: 0,
            cred: None,
            peers: HashMap::new(),
            kicked: Vec::new(),
            inbox: VecDeque::new(),
        };
        c.peers.insert(c.sess.slot, key_hash(&key.verifying_key().to_bytes()));
        for e in early {
            c.absorb(&e);
        }
        return Ok(c);
    }
    Err(RelayError::Lost)
}

impl RelayClient {
    /// HELLO, COOKIE, JOIN with a finder ticket, WELCOME. A lost WELCOME cannot be helped by
    /// sending the JOIN again (the ticket is single use): get a new ticket.
    pub async fn join(sock: Arc<UdpSocket>, relay: SocketAddr, key: &SigningKey, ticket: &[u8; 16]) -> Result<Self, RelayError> {
        let pk = key.verifying_key().to_bytes();
        handshake(sock, relay, key, |cookie, ep| {
            let sig = key.sign(&wire::join_signed_bytes(cookie, ticket, ep)).to_bytes();
            (client::join(cookie, ticket, &pk, ep, &sig), *ticket)
        })
        .await
    }

    /// HELLO, COOKIE, RESUME with a credential, WELCOME (after a relay restart). A host lists
    /// the key hashes it kicked (`kicked`, newest last; a guest passes none).
    pub async fn resume(
        sock: Arc<UdpSocket>,
        relay: SocketAddr,
        key: &SigningKey,
        cred: &([u8; CRED_LEN], [u8; ROSTER_LEN]),
        kicked: &[[u8; 32]],
    ) -> Result<Self, RelayError> {
        let pk = key.verifying_key().to_bytes();
        let (c, r) = cred;
        let k = credential::kicked(kicked);
        let mut me = handshake(sock, relay, key, |cookie, ep| {
            let sig = key.sign(&wire::resume_signed_bytes(cookie, c, ep, r, &k)).to_bytes();
            (client::resume(cookie, c, &pk, ep, &sig, r, &k), client::resume_ticket(c))
        })
        .await?;
        me.cred = Some(*cred);
        me.kicked = kicked.to_vec();
        Ok(me)
    }

    /// Resume with retries (wire document section 4): host and guest alike wait 0.5, 1, 2, 4,
    /// 8, 15, 15, 15 s, each +-25 % random, about 60 s in all (a guest's slot is kept 60 s; a
    /// host's REFUSED may be temporary, e.g. the relay's lookup cap), and stop early once the
    /// credential expires on `clock` (the one the relay uses; tests pass their fake clock).
    pub async fn resume_retry(
        sock: Arc<UdpSocket>,
        relay: SocketAddr,
        key: &SigningKey,
        cred: &([u8; CRED_LEN], [u8; ROSTER_LEN]),
        kicked: &[[u8; 32]],
        clock: &dyn Clock,
    ) -> Result<Self, RelayError> {
        let waits: &[u64] = if cred.0[1] == 0 { &HOST_RETRY_MS } else { &GUEST_RETRY_MS };
        let mut last = RelayError::Refused;
        for (i, w) in std::iter::once(&0).chain(waits.iter()).enumerate() {
            if i > 0 {
                tokio::time::sleep(Duration::from_millis(jitter(*w))).await;
            }
            let expiry = u64::from_be_bytes(cred.0[8..16].try_into().unwrap());
            // The expiry is judged by the same clock the relay uses (never the wall clock).
            if clock.now_ms() >= expiry {
                break;
            }
            match Self::resume(sock.clone(), relay, key, cred, kicked).await {
                Ok(c) => return Ok(c),
                Err(e) => last = e,
            }
        }
        Err(last)
    }

    pub fn slot(&self) -> u8 {
        self.sess.slot
    }

    async fn member(&mut self, t: u8, fields: &[u8], body: &[u8]) {
        self.ctr += 1;
        let d = client::member(&self.sess.up, t, &self.sess.conn, self.ctr, fields, body);
        self.sock.send_to(&d, self.relay).await.unwrap();
    }

    pub async fn data(&mut self, to: u8, body: &[u8]) {
        self.member(ty::DATA, &[to], body).await;
    }

    pub async fn keep(&mut self) {
        self.member(ty::KEEP, &[], &[]).await;
    }

    /// KICK the guest at `slot`; its key hash goes on the kicked list at once (a crash right
    /// after must not bring it back).
    pub async fn kick(&mut self, slot: u8) {
        if let Some(kh) = self.peers.get(&slot) {
            self.kicked.push(*kh);
        }
        self.member(ty::KICK, &[slot], &[]).await;
    }

    pub async fn leave(&mut self) {
        self.member(ty::LEAVE, &[], &[]).await;
    }

    pub async fn transfer(&mut self) {
        self.member(ty::TRANSFER, &[], &[]).await;
    }

    /// REBIND from a new socket (a NAT rebinding): HELLO there for its cookie, then the MAC'd
    /// REBIND; true on a sealed REBOUND.
    pub async fn rebind(&mut self, new: Arc<UdpSocket>) -> bool {
        let Ok(cookie) = hello(&new, self.relay).await else { return false };
        self.sock = new;
        self.member(ty::REBIND, &cookie, &[]).await;
        self.wait_for(|r| matches!(r, Relayed::Rebound(_)), Duration::from_secs(2)).await.is_some()
    }

    /// Check and keep one datagram (sealed: length, MAC, counter, then act).
    fn absorb(&mut self, d: &[u8]) {
        let Some(r) = self.sess.inbound.open(d) else { return };
        match &r {
            Relayed::Credential { cred, roster } => {
                // Keep the newest only (credentials from one relay only ever get later expiries).
                let newer = self.cred.is_none_or(|(c, _)| cred[8..16] >= c[8..16]);
                if newer {
                    self.cred = Some((*cred, *roster));
                }
            }
            Relayed::Peer { slot, event: wire::peer::JOINED, key_hash } => {
                self.peers.insert(*slot, *key_hash);
            }
            Relayed::Peer { slot, event, key_hash } => {
                if *event == wire::peer::KICKED && self.sess.slot == 0 && !self.kicked.contains(key_hash) {
                    self.kicked.push(*key_hash);
                }
                self.peers.remove(slot);
            }
            _ => {}
        }
        self.inbox.push_back(r);
    }

    /// The next accepted relay message, waiting up to `wait`.
    pub async fn recv(&mut self, wait: Duration) -> Option<Relayed> {
        if let Some(r) = self.inbox.pop_front() {
            return Some(r);
        }
        let deadline = tokio::time::Instant::now() + wait;
        let mut buf = [0u8; 1500];
        while let Ok(Ok((n, from))) = tokio::time::timeout_at(deadline, self.sock.recv_from(&mut buf)).await {
            if from != self.relay {
                continue;
            }
            self.absorb(&buf[..n]);
            if let Some(r) = self.inbox.pop_front() {
                return Some(r);
            }
        }
        None
    }

    /// Wait for a message `pred` accepts (others are dropped; credentials and peers are kept).
    pub async fn wait_for(&mut self, pred: impl Fn(&Relayed) -> bool, wait: Duration) -> Option<Relayed> {
        let deadline = tokio::time::Instant::now() + wait;
        loop {
            let left = deadline.saturating_duration_since(tokio::time::Instant::now());
            let r = self.recv(left).await?;
            if pred(&r) {
                return Some(r);
            }
        }
    }

    /// Point at a relay that moved (a test restart binds a new port).
    pub fn retarget(&mut self, relay: SocketAddr) {
        self.relay = relay;
    }
}

// ------------------------------------------------------------------------------------------
// End-to-end encryption between the clients (the server neither sees nor checks any of it).

/// `crypto_box_seal`: an anonymous sealed box to the X25519 key `pk`
/// (`epk || XSalsa20-Poly1305(key = HSalsa20(X25519(esk, pk), 0), nonce = BLAKE2b-192(epk || pk))`).
pub fn seal(pk: &[u8; 32], m: &[u8], esk: &[u8; 32]) -> Vec<u8> {
    use crypto_secretbox::aead::{Aead as _, KeyInit as _};
    let epk = x25519_public(esk);
    let k = box_key(esk, pk).unwrap();
    let nonce = seal_nonce(&epk, pk);
    let c = crypto_secretbox::XSalsa20Poly1305::new(&k.into()).encrypt(&nonce.into(), m).unwrap();
    [epk.as_slice(), &c].concat()
}

/// `crypto_box_seal_open` with the recipient's key pair.
pub fn seal_open(sk: &[u8; 32], pk: &[u8; 32], c: &[u8]) -> Option<Vec<u8>> {
    use crypto_secretbox::aead::{Aead as _, KeyInit as _};
    let epk: [u8; 32] = c.get(..32)?.try_into().ok()?;
    let k = box_key(sk, &epk)?;
    let nonce = seal_nonce(&epk, pk);
    crypto_secretbox::XSalsa20Poly1305::new(&k.into()).decrypt(&nonce.into(), c.get(32..)?).ok()
}

/// `crypto_box_beforenm`: HSalsa20 of the X25519 result with a zero input.
pub fn box_key(sk: &[u8; 32], pk: &[u8; 32]) -> Option<[u8; 32]> {
    let s = x25519(sk, pk)?;
    let k = salsa20::hsalsa::<salsa20::cipher::consts::U10>(&s.into(), &[0u8; 16].into());
    Some(k.into())
}

fn seal_nonce(epk: &[u8; 32], pk: &[u8; 32]) -> [u8; 24] {
    use blake2::Digest as _;
    let mut h = blake2::Blake2b::<blake2::digest::consts::U24>::new();
    h.update(epk);
    h.update(pk);
    h.finalize().into()
}

pub const KEYX: u8 = 0x01;
pub const SESS: u8 = 0x02;
pub const APP: u8 = 0x03;
pub const KEYX_DOMAIN: &[u8] = b"SKYPC-E2E-KEYX\0";
pub const SESS_DOMAIN: &[u8] = b"SKYPC-E2E-SESS\0";

/// KEYX (guest to host): `0x01 || Ed25519 key 32 || X25519 key 32 || Ed25519 sig 64` over
/// `"SKYPC-E2E-KEYX\0" || X25519 key`.
pub fn keyx(id: &SigningKey, xpk: &[u8; 32]) -> Vec<u8> {
    let sig = id.sign(&[KEYX_DOMAIN, xpk].concat()).to_bytes();
    [&[KEYX][..], &id.verifying_key().to_bytes(), xpk, &sig].concat()
}

/// The guest's X25519 key from a KEYX, if signed by the key whose hash the relay announced for
/// that slot (PEER).
pub fn open_keyx(body: &[u8], expect_kh: &[u8; 32]) -> Option<[u8; 32]> {
    if body.len() != 129 || body[0] != KEYX {
        return None;
    }
    let ed: [u8; 32] = body[1..33].try_into().ok()?;
    let xpk: [u8; 32] = body[33..65].try_into().ok()?;
    let sig = Signature::from_bytes(&body[65..129].try_into().ok()?);
    if key_hash(&ed) != *expect_kh {
        return None;
    }
    VerifyingKey::from_bytes(&ed).ok()?.verify_strict(&[KEYX_DOMAIN, &xpk].concat(), &sig).ok()?;
    Some(xpk)
}

/// SESS (host to one guest): `0x02 || epoch u32 || host Ed25519 key 32 || sealed 80 || sig 64`,
/// sealed = `crypto_box_seal(session key 32, guest X25519 key)`, sig over
/// `"SKYPC-E2E-SESS\0" || epoch || guest key hash || guest X25519 key || sealed`.
pub fn sess(host: &SigningKey, epoch: u32, guest_kh: &[u8; 32], guest_xpk: &[u8; 32], key: &[u8; 32], esk: &[u8; 32]) -> Vec<u8> {
    let sealed = seal(guest_xpk, key, esk);
    let msg = [SESS_DOMAIN, &epoch.to_be_bytes(), guest_kh, guest_xpk, &sealed].concat();
    let sig = host.sign(&msg).to_bytes();
    [&[SESS][..], &epoch.to_be_bytes(), &host.verifying_key().to_bytes(), &sealed, &sig].concat()
}

/// The session key and epoch of a SESS, if signed by the host (the key hash of slot 0) for me.
pub fn open_sess(body: &[u8], host_kh: &[u8; 32], my_kh: &[u8; 32], xsk: &[u8; 32], xpk: &[u8; 32]) -> Option<(u32, [u8; 32])> {
    if body.len() != 1 + 4 + 32 + 80 + 64 || body[0] != SESS {
        return None;
    }
    let epoch = u32::from_be_bytes(body[1..5].try_into().ok()?);
    let ed: [u8; 32] = body[5..37].try_into().ok()?;
    let sealed = &body[37..117];
    let sig = Signature::from_bytes(&body[117..181].try_into().ok()?);
    if key_hash(&ed) != *host_kh {
        return None;
    }
    let msg = [SESS_DOMAIN, &epoch.to_be_bytes(), my_kh, xpk, sealed].concat();
    VerifyingKey::from_bytes(&ed).ok()?.verify_strict(&msg, &sig).ok()?;
    let key: [u8; 32] = seal_open(xsk, xpk, sealed)?.try_into().ok()?;
    Some((epoch, key))
}

/// The XChaCha20-Poly1305 nonce: `from slot || epoch u32 || zero 11 || counter u64`.
pub fn app_nonce(from: u8, epoch: u32, ctr: u64) -> [u8; 24] {
    let mut n = [0u8; 24];
    n[0] = from;
    n[1..5].copy_from_slice(&epoch.to_be_bytes());
    n[16..].copy_from_slice(&ctr.to_be_bytes());
    n
}

/// The additional data: `version 0x01 || 0x03 || from slot || epoch u32 || counter u64`.
pub fn app_ad(from: u8, epoch: u32, ctr: u64) -> Vec<u8> {
    [&[wire::VERSION, APP, from][..], &epoch.to_be_bytes(), &ctr.to_be_bytes()].concat()
}

/// One APP packet: `0x03 || epoch u32 || counter u64 || ciphertext and tag`.
pub fn app_seal(key: &[u8; 32], from: u8, epoch: u32, ctr: u64, pt: &[u8]) -> Vec<u8> {
    let aead = XChaCha20Poly1305::new(key.into());
    let ad = app_ad(from, epoch, ctr);
    let ct = aead.encrypt(XNonce::from_slice(&app_nonce(from, epoch, ctr)), Payload { msg: pt, aad: &ad }).unwrap();
    [&[APP][..], &epoch.to_be_bytes(), &ctr.to_be_bytes(), &ct].concat()
}

/// A member's end-to-end state: the session key, its epoch, its own counter and a replay
/// window per sender slot.
pub struct E2e {
    pub slot: u8,
    pub key: [u8; 32],
    pub epoch: u32,
    pub ctr: u64,
    windows: HashMap<u8, (u32, ReplayWindow)>,
}

impl E2e {
    pub fn new(slot: u8, key: [u8; 32], epoch: u32) -> Self {
        Self { slot, key, epoch, ctr: 0, windows: HashMap::new() }
    }

    /// A SESS for `epoch` with `key` came (signature and box already checked). Only a strictly
    /// newer epoch is taken: an old or repeated SESS (a replay) would bring back a (key, epoch)
    /// whose counters were already used, so the XChaCha20 nonces would repeat. The counter goes
    /// back to 0 only together with a new epoch.
    pub fn accept_sess(&mut self, epoch: u32, key: [u8; 32]) -> bool {
        if epoch <= self.epoch {
            return false;
        }
        self.key = key;
        self.epoch = epoch;
        self.ctr = 0;
        self.windows.clear();
        true
    }

    /// The host's new session key: the next epoch, counters from 1 again. `None` at the last
    /// epoch (`u32::MAX`): the host must make a new room (fresh keys everywhere).
    pub fn rekey(&mut self, key: [u8; 32]) -> Option<u32> {
        let next = self.epoch.checked_add(1)?;
        self.accept_sess(next, key).then_some(next)
    }

    pub fn seal(&mut self, pt: &[u8]) -> Vec<u8> {
        self.ctr += 1;
        app_seal(&self.key, self.slot, self.epoch, self.ctr, pt)
    }

    /// Open an APP body the relay delivered from slot `from` (the relay's `from` is part of
    /// the AD, so a relay that rewrites it breaks the tag).
    pub fn open(&mut self, from: u8, body: &[u8]) -> Option<Vec<u8>> {
        if body.len() < 13 + 16 || body[0] != APP {
            return None;
        }
        let epoch = u32::from_be_bytes(body[1..5].try_into().ok()?);
        let ctr = u64::from_be_bytes(body[5..13].try_into().ok()?);
        if epoch != self.epoch {
            return None;
        }
        let aead = XChaCha20Poly1305::new((&self.key).into());
        let ad = app_ad(from, epoch, ctr);
        let pt = aead.decrypt(XNonce::from_slice(&app_nonce(from, epoch, ctr)), Payload { msg: &body[13..], aad: &ad }).ok()?;
        let w = self.windows.entry(from).or_insert_with(|| (epoch, ReplayWindow::new(1024)));
        if w.0 != epoch {
            *w = (epoch, ReplayWindow::new(1024));
        }
        w.1.accept(ctr).then_some(pt)
    }
}

/// A guest's end-to-end state for one visit (one JOIN or RESUME chain of one room): its fresh
/// X25519 key pair and, once a SESS came, the session. Persisted all together or not at all.
pub struct Visit {
    pub xsk: [u8; 32],
    pub xpk: [u8; 32],
    pub e2e: Option<E2e>,
    /// The sender counter on disk: sends up to it are covered.
    pub mark: u64,
}

/// Counters persisted ahead of use at a time.
pub const CTR_AHEAD: u64 = 1024;

impl Visit {
    /// A new visit: a fresh X25519 key pair, no session yet (send KEYX).
    pub fn new() -> Self {
        let xsk = random32();
        Self { xsk, xpk: x25519_public(&xsk), e2e: None, mark: 0 }
    }

    /// Seal `pt` for sending. When the next counter is not covered by the persisted mark, the
    /// state is written to `disk` first with the mark [`CTR_AHEAD`] further: a crash after
    /// sending can then never bring back a counter that was used (restore starts at the mark).
    pub fn seal(&mut self, disk: &mut Vec<u8>, pt: &[u8]) -> Vec<u8> {
        let next = self.e2e.as_ref().unwrap().ctr + 1;
        if next > self.mark {
            self.mark = next - 1 + CTR_AHEAD;
            *disk = self.persist();
        }
        self.e2e.as_mut().unwrap().seal(pt)
    }

    /// `xsk || slot || key || epoch u32 || counter mark u64`, then SHA-256 of all that. The
    /// counter written is the mark (at least the counter used so far), never less.
    pub fn persist(&self) -> Vec<u8> {
        let mut v = self.xsk.to_vec();
        if let Some(e) = &self.e2e {
            v.push(e.slot);
            v.extend_from_slice(&e.key);
            v.extend_from_slice(&e.epoch.to_be_bytes());
            v.extend_from_slice(&self.mark.max(e.ctr).to_be_bytes());
        }
        let sum = sha256(&v);
        v.extend_from_slice(&sum);
        v
    }

    /// Back from [`Visit::persist`]: all of it (checksum right, exactly a key pair alone or a
    /// key pair with the whole session) or nothing. `None`: the caller discards the key pair and
    /// starts a new visit (fresh JOIN or RESUME, [`Visit::new`], KEYX), so no (key, epoch,
    /// counter) can come back half-remembered.
    pub fn restore(b: &[u8]) -> Option<Self> {
        let (body, sum) = b.split_at_checked(b.len().checked_sub(32)?)?;
        if sha256(body) != *sum {
            return None;
        }
        let xsk: [u8; 32] = body.get(..32)?.try_into().ok()?;
        let e2e = match body.len() {
            32 => None,
            77 => {
                let slot = body[32];
                let key: [u8; 32] = body[33..65].try_into().ok()?;
                let epoch = u32::from_be_bytes(body[65..69].try_into().ok()?);
                let ctr = u64::from_be_bytes(body[69..77].try_into().ok()?);
                let mut e = E2e::new(slot, key, epoch);
                e.ctr = ctr;
                Some(e)
            }
            _ => return None,
        };
        let mark = e2e.as_ref().map_or(0, |e| e.ctr);
        Some(Self { xsk, xpk: x25519_public(&xsk), e2e, mark })
    }
}

/// SHA-256, for the tests.
pub fn sha256(b: &[u8]) -> [u8; 32] {
    Sha256::digest(b).into()
}

/// (epoch, counter) of every APP packet a client sent through `tap` (client-to-relay DATA).
pub fn app_sent(tap: &Tap) -> Vec<(u32, u64)> {
    tap.seen
        .lock()
        .unwrap()
        .iter()
        .filter(|d| d.len() > 27 + 16 + 13 && d[1] == ty::DATA && d[27] == APP)
        .map(|d| (u32::from_be_bytes(d[28..32].try_into().unwrap()), u64::from_be_bytes(d[32..40].try_into().unwrap())))
        .collect()
}

// ------------------------------------------------------------------------------------------
// A tap between one client and the relay: records every datagram the relay received from and
// sent to that client.

pub struct Tap {
    pub front: SocketAddr,
    pub target: Arc<Mutex<SocketAddr>>,
    pub seen: Arc<Mutex<Vec<Vec<u8>>>>,
    task: tokio::task::JoinHandle<()>,
}

impl Tap {
    pub async fn new(relay: SocketAddr) -> Self {
        let front = UdpSocket::bind("127.0.0.1:0").await.unwrap();
        let back = UdpSocket::bind("127.0.0.1:0").await.unwrap();
        let addr = front.local_addr().unwrap();
        let target = Arc::new(Mutex::new(relay));
        let seen = Arc::new(Mutex::new(Vec::new()));
        let (t, s) = (target.clone(), seen.clone());
        let task = tokio::spawn(async move {
            let mut client: Option<SocketAddr> = None;
            let (mut a, mut b) = ([0u8; 2048], [0u8; 2048]);
            loop {
                tokio::select! {
                    Ok((n, from)) = front.recv_from(&mut a) => {
                        client = Some(from);
                        s.lock().unwrap().push(a[..n].to_vec());
                        let to = *t.lock().unwrap();
                        let _ = back.send_to(&a[..n], to).await;
                    }
                    Ok((n, _)) = back.recv_from(&mut b) => {
                        s.lock().unwrap().push(b[..n].to_vec());
                        if let Some(c) = client {
                            let _ = front.send_to(&b[..n], c).await;
                        }
                    }
                }
            }
        });
        Self { front: addr, target, seen, task }
    }

    pub fn retarget(&self, relay: SocketAddr) {
        *self.target.lock().unwrap() = relay;
    }

    /// Does any recorded datagram contain `needle`?
    pub fn saw(&self, needle: &[u8]) -> bool {
        self.seen.lock().unwrap().iter().any(|d| d.windows(needle.len()).any(|w| w == needle))
    }

    pub fn count(&self) -> usize {
        self.seen.lock().unwrap().len()
    }
}

impl Drop for Tap {
    fn drop(&mut self) {
        self.task.abort();
    }
}

/// A clock that follows real time (so the relay's once-a-second work runs) and can jump ahead
/// (key ages, warm-up).
pub struct JumpClock {
    base_ms: u64,
    start: std::time::Instant,
    extra: std::sync::atomic::AtomicU64,
}

impl JumpClock {
    pub fn new(base_ms: u64) -> Self {
        Self { base_ms, start: std::time::Instant::now(), extra: std::sync::atomic::AtomicU64::new(0) }
    }

    pub fn advance(&self, ms: u64) {
        self.extra.fetch_add(ms, std::sync::atomic::Ordering::SeqCst);
    }
}

impl Clock for JumpClock {
    fn now_ms(&self) -> u64 {
        let real = u64::try_from(self.start.elapsed().as_millis()).unwrap();
        self.base_ms + real + self.extra.load(std::sync::atomic::Ordering::SeqCst)
    }
}
