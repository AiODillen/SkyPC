//! End to end: the real HTTP router and the real UDP relay on ephemeral ports, driven by the
//! Rust test client (`tests/testclient`), plus the drain and the wire document's test vectors.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing, clippy::panic)]

mod testclient;

use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::path::PathBuf;
use std::sync::Arc;
use std::time::Duration;

use ed25519_dalek::{Signer, SigningKey};
use serde_json::{Value, json};
use skypc_server::auth::{canonical, key_id};
use skypc_server::finder::key_hash;
use skypc_server::relay::credential::{Credential, roster};
use skypc_server::relay::session::{Transcript, down_key, mac_key, x25519, x25519_public};
use skypc_server::relay::wire::client::Relayed;
use skypc_server::relay::wire::{self, client, gone, peer};
use skypc_server::run::{self, Running};
use skypc_server::{Clock, Config};
use testclient::{E2e, JumpClock, Player, RelayClient, Tap, hex, unhex};
use tokio::net::UdpSocket;
use tokio::sync::watch;

const T0: u64 = 1_800_000_000_000;
const AUD: &str = "online.skypc.test";
const ROM: &str = "eu-c838a5adf1ed32d2da8454976e5b1a1aa189c139";
const WAIT: Duration = Duration::from_secs(5);

fn scratch(name: &str) -> PathBuf {
    let d = std::env::temp_dir().join(format!("skypc-e2e-{}-{name}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).unwrap();
    d
}

fn config(dir: &std::path::Path) -> Config {
    Config {
        audience: AUD.into(),
        http_bind: "127.0.0.1:0".into(),
        relay_bind: "127.0.0.1:0".into(),
        relay_enabled: true,
        store_path: dir.join("skypc.db"),
        resume_secret_path: Some(dir.join("resume.key")),
        pow_base_difficulty: 4,
        pow_max_difficulty: 4,
        drain_s: 1,
        allow_shared_client_address: true,
        ..Config::default()
    }
}

struct Server {
    r: Running,
    tx: watch::Sender<bool>,
    rx: watch::Receiver<bool>,
    api: SocketAddr,
    relay: SocketAddr,
}

async fn boot(config: &Config, clock: Arc<dyn Clock>) -> Server {
    let (tx, rx) = watch::channel(false);
    let r = run::start(config, clock, rx.clone()).await.unwrap();
    let (api, relay) = (r.http_addr, r.relay_addr.unwrap());
    Server { r, tx, rx, api, relay }
}

impl Server {
    /// Start the drain in the background (as a SIGTERM would); the task ends when it is done.
    fn drain_bg(self, drain_s: u64) -> tokio::task::JoinHandle<()> {
        tokio::spawn(self.drain(drain_s))
    }

    /// SIGTERM's drain, without a signal: shutdown, supervision, then [`run::finish`].
    async fn drain(mut self, drain_s: u64) {
        self.tx.send(true).unwrap();
        assert_eq!(run::supervise(&mut self.r.tasks, self.rx.clone()).await, Ok(()));
        tokio::time::timeout(Duration::from_secs(drain_s + 10), run::finish(&mut self.r, drain_s)).await.unwrap().unwrap();
    }
}

/// Two players, friends, in one relayed room with an end-to-end session key.
struct Game {
    server: Option<Server>,
    clock: Arc<JumpClock>,
    host: Player,
    guest: Player,
    hc: RelayClient,
    gc: RelayClient,
    he: E2e,
    ge: E2e,
    htap: Tap,
    gtap: Tap,
    dir: PathBuf,
    lid: String,
    /// The guest's X25519 key pair for this room (fresh per room).
    gx: ([u8; 32], [u8; 32]),
    /// The first SESS (epoch 1), for replays.
    sess1: Vec<u8>,
}

async fn game(name: &str) -> Game {
    let dir = scratch(name);
    let clock = Arc::new(JumpClock::new(T0));
    let server = boot(&config(&dir), clock.clone()).await;
    // Signed requests are refused for one skew after a start.
    clock.advance(61_000);
    let mut host = Player::new(1, server.api, AUD, clock.clone());
    let mut guest = Player::new(2, server.api, AUD, clock.clone());
    assert_eq!(host.register("Ash").await.status, 200);
    assert_eq!(guest.register("Misty").await.status, 200);
    // New keys wait 30 minutes before friend requests and public listings.
    clock.advance(31 * 60_000);

    // Friends.
    let r = host.friend("request", &guest.tag.clone()).await;
    assert_eq!((r.status, r.json()["status"].clone()), (200, json!("pending")));
    assert_eq!(guest.wait_event("friend_request", 5).await["tag"], json!(host.tag));
    assert_eq!(guest.friend("accept", &host.tag.clone()).await.status, 200);
    assert_eq!(host.wait_event("friend_accepted", 5).await["tag"], json!(guest.tag));
    // Presence.
    assert_eq!(host.presence(json!("online")).await.status, 200);
    assert_eq!(guest.presence(json!({"dungeon": 3})).await.status, 200);
    let f = host.friends().await;
    assert_eq!(f[0]["tag"], json!(guest.tag), "{f}");
    assert_ne!(f[0]["status"], json!("offline"), "{f}");

    // The party finder: listing, join request, host consent, tickets.
    let lid = host
        .publish(json!({"preset": 0, "tags": [0], "place": 3, "slots": 1, "build": "120-1a2b3c", "rom": ROM,
                        "show_tag": true, "friends_only": false}))
        .await;
    assert!(guest.listings().await.iter().any(|l| l["id"] == json!(lid)));
    let pending = guest.join_listing(&lid).await;
    let (_room, host_ticket) = host.create_room(&lid).await;
    let jr = host.wait_event("join_request", 5).await;
    assert_eq!((jr["id"].clone(), jr["tag"].clone()), (json!(pending), json!(guest.tag)));
    // The server names the asker's key hash (the one PEER later announces for its slot).
    assert_eq!(jr["key_hash"], json!(testclient::hex(&testclient::sha256(&guest.key.verifying_key().to_bytes()))), "{jr}");
    assert_eq!(host.answer(&pending, true).await.status, 200);
    let ja = guest.wait_event("join_accepted", 5).await;
    // ... and the request the ticket answers (a client takes a ticket only for a request of its own).
    assert_eq!(ja["id"], json!(pending), "{ja}");
    let guest_ticket = testclient::unhex16(ja["ticket"].as_str().unwrap());
    // The server names the host's key hash (the one PEER later announces for slot 0): the guest's anchor.
    assert_eq!(ja["host_key_hash"], json!(testclient::hex(&host.key_hash())), "{ja}");

    // The relay, each player through a tap that records what the relay sees.
    let (htap, gtap) = (Tap::new(server.relay).await, Tap::new(server.relay).await);
    let hs = Arc::new(UdpSocket::bind("127.0.0.1:0").await.unwrap());
    let gs = Arc::new(UdpSocket::bind("127.0.0.1:0").await.unwrap());
    let mut hc = RelayClient::join(hs, htap.front, &host.key, &host_ticket).await.unwrap();
    let mut gc = RelayClient::join(gs, gtap.front, &guest.key, &guest_ticket).await.unwrap();
    assert_eq!((hc.slot(), gc.slot()), (0, 1));
    hc.wait_for(|r| matches!(r, Relayed::Peer { slot: 1, event: peer::JOINED, .. }), WAIT).await.unwrap();
    gc.wait_for(|r| matches!(r, Relayed::Peer { slot: 0, event: peer::JOINED, .. }), WAIT).await.unwrap();
    assert_eq!(hc.peers[&1], guest.key_hash(), "PEER carries the key hash the host checks");
    assert_eq!(gc.peers[&0], host.key_hash());
    assert_eq!(testclient::hex(&gc.peers[&0]), ja["host_key_hash"].as_str().unwrap(), "relay PEER agrees with the server's answer");
    assert_eq!(testclient::hex(&hc.peers[&1]), jr["key_hash"].as_str().unwrap(), "relay PEER agrees with the join request");

    // End-to-end key exchange through the relay: KEYX up, SESS down.
    let xsk = testclient::sha256(b"guest x25519 secret");
    let xpk = x25519_public(&xsk);
    gc.data(0, &testclient::keyx(&guest.key, &xpk)).await;
    let Some(Relayed::Deliver { from: 1, body, .. }) = hc.wait_for(|r| matches!(r, Relayed::Deliver { .. }), WAIT).await else {
        panic!("no KEYX");
    };
    let gxpk = testclient::open_keyx(&body, &hc.peers[&1]).expect("KEYX signed by the guest's key");
    let session_key = testclient::sha256(b"host session key");
    hc.data(1, &testclient::sess(&host.key, 1, &hc.peers[&1], &gxpk, &session_key, &testclient::sha256(b"eph"))).await;
    let Some(Relayed::Deliver { from: 0, body, .. }) = gc.wait_for(|r| matches!(r, Relayed::Deliver { .. }), WAIT).await else {
        panic!("no SESS");
    };
    let (epoch, key) = testclient::open_sess(&body, &gc.peers[&0], &guest.key_hash(), &xsk, &xpk).expect("SESS for me");
    assert_eq!((epoch, key), (1, session_key));
    let (he, ge) = (E2e::new(0, session_key, 1), E2e::new(1, key, 1));
    Game { server: Some(server), clock, host, guest, hc, gc, he, ge, htap, gtap, dir, lid, gx: (xsk, xpk), sess1: body }
}

/// The host makes a new session key (next epoch) and sends the guest its SESS; the guest
/// takes it. The SESS body.
async fn rekey(g: &mut Game) -> Vec<u8> {
    let key = skypc_server::relay::session::random32();
    let epoch = g.he.rekey(key).expect("an epoch left");
    let body = testclient::sess(&g.host.key, epoch, &g.guest.key_hash(), &g.gx.1, &key, &skypc_server::relay::session::random32());
    g.hc.data(1, &body).await;
    let got = deliver_sess(g).await;
    assert_eq!(got, Some(true), "the guest takes the new epoch");
    assert_eq!((g.ge.epoch, g.ge.key), (epoch, key));
    body
}

/// The guest receives the next SESS: Some(taken).
async fn deliver_sess(g: &mut Game) -> Option<bool> {
    let Some(Relayed::Deliver { from: 0, body, .. }) = g.gc.wait_for(|r| matches!(r, Relayed::Deliver { .. }), WAIT).await else {
        return None;
    };
    let (epoch, key) = testclient::open_sess(&body, &g.gc.peers[&0], &g.guest.key_hash(), &g.gx.0, &g.gx.1)?;
    Some(g.ge.accept_sess(epoch, key))
}

/// `pt` from `a` to `b` through the relay, end-to-end encrypted.
async fn exchange(from: &mut RelayClient, fe: &mut E2e, to: &mut RelayClient, te: &mut E2e, to_slot: u8, pt: &[u8]) {
    from.data(to_slot, &fe.seal(pt)).await;
    let Some(Relayed::Deliver { from: s, body, .. }) = to.wait_for(|r| matches!(r, Relayed::Deliver { .. }), WAIT).await else {
        panic!("nothing delivered");
    };
    assert_eq!(te.open(s, &body).as_deref(), Some(pt), "decrypts");
    assert!(te.open(s, &body).is_none(), "a replay is refused");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn e2e_two_clients_exchange_encrypted_packets_through_relay() {
    let mut g = game("exchange").await;
    let (a, b) = (b"PLAINTEXT host->guest: dungeon seed 4711".to_vec(), b"PLAINTEXT guest->host: move north".to_vec());
    exchange(&mut g.hc, &mut g.he, &mut g.gc, &mut g.ge, 1, &a).await;
    exchange(&mut g.gc, &mut g.ge, &mut g.hc, &mut g.he, 0, &b).await;
    // The relay saw the packets, never the plaintext, nor the session key.
    assert!(g.htap.count() > 4 && g.gtap.count() > 4);
    for t in [&g.htap, &g.gtap] {
        assert!(!t.saw(&a) && !t.saw(&b) && !t.saw(b"PLAINTEXT"));
        assert!(!t.saw(&g.he.key));
    }
    g.hc.keep().await;
    assert!(g.hc.wait_for(|r| matches!(r, Relayed::KeepAck), WAIT).await.is_some());
    let _ = std::fs::remove_dir_all(&g.dir);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn two_players_exchange_encrypted_packets_through_relay_and_server_cannot_read_them() {
    let mut g = game("blind").await;
    let pt = b"the server must never read this".to_vec();
    exchange(&mut g.hc, &mut g.he, &mut g.gc, &mut g.ge, 1, &pt).await;
    // The relay forwards the body as it is: the DATA body the host sent is byte for byte the
    // DELIVER body the guest got (DATA: 27 header bytes, DELIVER: 19, both end in a 16-byte MAC).
    let sent: Vec<Vec<u8>> = g.htap.seen.lock().unwrap().iter().filter(|d| d[1] == wire::ty::DATA).map(|d| d[27..d.len() - 16].to_vec()).collect();
    let got: Vec<Vec<u8>> = g.gtap.seen.lock().unwrap().iter().filter(|d| d[1] == wire::ty::DELIVER).map(|d| d[19..d.len() - 16].to_vec()).collect();
    let app = sent.last().unwrap().clone();
    assert_eq!(app[0], testclient::APP);
    assert_eq!(got.last(), Some(&app), "bytes in == bytes out");
    // A relay that flips a bit of it (five positions tried: the type byte, the epoch, two in the
    // counter, the last bit of the tag) is caught by the receiver: the AEAD tag, or the epoch check.
    let mut fresh = E2e::new(1, g.ge.key, g.ge.epoch);
    for bit in [0usize, 8, 40, 100, 8 * app.len() - 1] {
        let mut f = app.clone();
        f[bit / 8] ^= 1 << (bit % 8);
        assert!(fresh.open(0, &f).is_none(), "bit {bit}");
    }
    assert!(fresh.open(0, &app).is_some(), "the unaltered body opens");
    // A relay that alters a byte or the sender slot breaks the AEAD.
    let mut sealed = g.he.seal(&pt);
    assert!(g.ge.open(1, &sealed).is_none(), "another from slot");
    sealed[20] ^= 1;
    assert!(g.ge.open(0, &sealed).is_none(), "an altered byte");
    assert!(!g.htap.saw(&pt) && !g.gtap.saw(&pt));
    let _ = std::fs::remove_dir_all(&g.dir);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn invite_answer_key_hash_is_what_the_relay_announces() {
    let mut g = game("invitehash").await;
    let mut pal = Player::new(3, g.host.api, AUD, g.clock.clone());
    assert_eq!(pal.register("Brock").await.status, 200);
    g.clock.advance(31 * 60_000);
    assert_eq!(pal.friend("request", &g.host.tag.clone()).await.status, 200);
    assert_eq!(g.host.friend("accept", &pal.tag.clone()).await.status, 200);
    // A second room of the host, for the friend.
    let r = g.host.signed("POST", "/v1/rooms", Some(json!({ "invite_tag": pal.tag }))).await;
    assert_eq!(r.status, 201, "{:?}", r.json());
    let room = r.json()["room"].as_str().unwrap().to_string();
    let host_ticket = testclient::unhex16(r.json()["ticket"].as_str().unwrap());
    let at_create = (r.json()["tag"].clone(), r.json()["key_hash"].clone());
    let r = g.host.signed("POST", &format!("/v1/rooms/{room}/invite"), Some(json!({ "tag": pal.tag }))).await;
    assert_eq!(r.status, 200, "{:?}", r.json());
    let named = r.json()["key_hash"].as_str().unwrap().to_string();
    assert_eq!(named, testclient::hex(&testclient::sha256(&pal.key.verifying_key().to_bytes())));
    assert_eq!(at_create, (json!(pal.tag), json!(named)), "the create answer names the invitee the same way");
    let r = pal.signed("POST", &format!("/v1/rooms/{room}/invite/accept"), None).await;
    let guest_ticket = testclient::unhex16(r.json()["ticket"].as_str().unwrap());
    let hs = Arc::new(UdpSocket::bind("127.0.0.1:0").await.unwrap());
    let gs = Arc::new(UdpSocket::bind("127.0.0.1:0").await.unwrap());
    let relay = g.server.as_ref().unwrap().relay;
    let mut hc = RelayClient::join(hs, relay, &g.host.key, &host_ticket).await.unwrap();
    let _gc = RelayClient::join(gs, relay, &pal.key, &guest_ticket).await.unwrap();
    hc.wait_for(|r| matches!(r, Relayed::Peer { slot: 1, event: peer::JOINED, .. }), WAIT).await.unwrap();
    assert_eq!(testclient::hex(&hc.peers[&1]), named, "relay PEER agrees with the invite answer");
    let _ = std::fs::remove_dir_all(&g.dir);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn e2e_block_kicks_guest() {
    let mut g = game("block").await;
    // The host's credential from before the block still lists the guest.
    for c in [&mut g.hc, &mut g.gc] {
        c.keep().await;
        c.wait_for(|r| matches!(r, Relayed::KeepAck), WAIT).await.unwrap();
    }
    let stale = g.hc.cred.unwrap();
    assert_eq!(skypc_server::relay::credential::roster_entries(&stale.1).unwrap(), vec![(1, g.guest.key_hash())]);
    let gcred = g.gc.cred.unwrap();
    let tag = g.guest.tag.clone();
    assert_eq!(g.host.friend("block", &tag).await.status, 200);
    // The relay takes the finder's kick within about a second.
    let r = g.gc.wait_for(|r| matches!(r, Relayed::Gone(_)), WAIT).await;
    assert_eq!(r, Some(Relayed::Gone(gone::KICKED)));
    let p = g.hc.wait_for(|r| matches!(r, Relayed::Peer { .. }), WAIT).await;
    assert!(matches!(p, Some(Relayed::Peer { slot: 1, event: peer::KICKED, .. })), "{p:?}");
    // The guest's packets go nowhere now.
    g.gc.data(0, &g.ge.seal(b"still there?")).await;
    assert!(g.hc.wait_for(|r| matches!(r, Relayed::Deliver { .. }), Duration::from_millis(500)).await.is_none());
    // Across a restart: even the stale host credential (and no kicked list) cannot bring the
    // guest back, the block in the store is checked again.
    let cfg = config(&g.dir);
    g.server.take().unwrap().drain(cfg.drain_s).await;
    let server = boot(&cfg, g.clock.clone()).await;
    g.htap.retarget(server.relay);
    g.gtap.retarget(server.relay);
    let hc = RelayClient::resume_retry(g.hc.sock.clone(), g.htap.front, &g.host.key, &stale, &[], g.clock.as_ref()).await.unwrap();
    assert_eq!(hc.slot(), 0);
    let back = RelayClient::resume(g.gc.sock.clone(), g.gtap.front, &g.guest.key, &gcred, &[]).await;
    assert_eq!(back.err(), Some(testclient::RelayError::Refused), "the blocked guest stays out");
    server.drain(cfg.drain_s).await;
    let _ = std::fs::remove_dir_all(&g.dir);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn e2e_restart_resume() {
    let mut g = game("restart").await;
    exchange(&mut g.hc, &mut g.he, &mut g.gc, &mut g.ge, 1, b"before the restart").await;
    exchange(&mut g.gc, &mut g.ge, &mut g.hc, &mut g.he, 0, b"guest before the restart").await;
    let cfg = config(&g.dir);
    g.server.take().unwrap().drain(cfg.drain_s).await;
    // The drain: a DRAIN notice and a fresh credential, then GONE(restart).
    for c in [&mut g.hc, &mut g.gc] {
        assert!(c.wait_for(|r| matches!(r, Relayed::Drain(_)), WAIT).await.is_some());
        assert_eq!(c.wait_for(|r| matches!(r, Relayed::Gone(_)), WAIT).await, Some(Relayed::Gone(gone::RESTART)));
        assert!(c.cred.is_some());
    }
    // The new process: same store, same resume secret; nothing else survived.
    let server = boot(&cfg, g.clock.clone()).await;
    g.htap.retarget(server.relay);
    g.gtap.retarget(server.relay);
    let (hcred, gcred) = (g.hc.cred.unwrap(), g.gc.cred.unwrap());
    // The guest first: refused until the host has re-made the room.
    let early = RelayClient::resume(g.gc.sock.clone(), g.gtap.front, &g.guest.key, &gcred, &[]).await;
    assert_eq!(early.err(), Some(testclient::RelayError::Refused));
    g.hc = RelayClient::resume_retry(g.hc.sock.clone(), g.htap.front, &g.host.key, &hcred, &g.hc.kicked.clone(), g.clock.as_ref()).await.unwrap();
    g.gc = RelayClient::resume_retry(g.gc.sock.clone(), g.gtap.front, &g.guest.key, &gcred, &[], g.clock.as_ref()).await.unwrap();
    assert_eq!((g.hc.slot(), g.gc.slot()), (0, 1));
    g.hc.wait_for(|r| matches!(r, Relayed::Peer { slot: 1, event: peer::JOINED, .. }), WAIT).await.unwrap();
    g.gc.wait_for(|r| matches!(r, Relayed::Peer { slot: 0, event: peer::JOINED, .. }), WAIT).await.unwrap();
    assert_eq!(g.hc.peers[&1], g.guest.key_hash());
    // A replayed old SESS right after the resume changes nothing.
    let old = g.sess1.clone();
    g.hc.data(1, &old).await;
    assert_eq!(deliver_sess(&mut g).await, Some(false));
    // The membership changed (a re-attach): the host rekeys, every sender counts from 1 under
    // the new epoch only. The relay is blind and was never part of it.
    rekey(&mut g).await;
    exchange(&mut g.hc, &mut g.he, &mut g.gc, &mut g.ge, 1, b"after the restart").await;
    exchange(&mut g.gc, &mut g.ge, &mut g.hc, &mut g.he, 0, b"guest after the restart").await;
    assert!(!g.htap.saw(b"after the restart") && !g.gtap.saw(b"after the restart"));
    // No (key, epoch, counter) twice, across the restart.
    for t in [&g.htap, &g.gtap] {
        let sent = testclient::app_sent(t);
        let unique: std::collections::HashSet<_> = sent.iter().collect();
        assert_eq!(unique.len(), sent.len(), "a nonce repeated: {sent:?}");
        assert!(sent.iter().any(|(e, _)| *e == 1) && sent.iter().any(|(e, _)| *e == 2), "{sent:?}");
    }
    server.drain(cfg.drain_s).await;
    let _ = std::fs::remove_dir_all(&g.dir);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn drain_finishes_inflight_requests_and_notifies_relay_members() {
    let dir = scratch("drain");
    let clock = Arc::new(JumpClock::new(T0));
    let cfg = Config { drain_s: 3, ..config(&dir) };
    let server = boot(&cfg, clock.clone()).await;
    clock.advance(61_000);
    let mut p = Player::new(3, server.api, AUD, clock.clone());
    assert_eq!(p.register("Brock").await.status, 200);
    // A relay member.
    let (host, guest) = (
        SigningKey::from_bytes(&[7; 32]),
        SigningKey::from_bytes(&[8; 32]),
    );
    // Rooms admit registered keys only (a deleted key cannot redeem; final review C1).
    for k in [&host, &guest] {
        server
            .r
            .state
            .store()
            .assign_tag_async(k.verifying_key().to_bytes(), "Relay", clock.now_ms())
            .await
            .unwrap();
    }
    let finder = server.r.state.finder();
    let (_rid, ht, _gt) = finder
        .room_with_tickets(&host.verifying_key().to_bytes(), &[guest.verifying_key().to_bytes()], IpAddr::V4(Ipv4Addr::LOCALHOST), clock.now_ms())
        .unwrap();
    let mut hc = RelayClient::join(Arc::new(UdpSocket::bind("127.0.0.1:0").await.unwrap()), server.relay, &host, &ht).await.unwrap();
    // A long-poll in flight (it would hold 25 s).
    let hub = server.r.state.hub();
    let poll = tokio::spawn(async move {
        let t = std::time::Instant::now();
        let r = p.signed("GET", "/v1/events?wait=25", None).await;
        (r, t.elapsed())
    });
    for _ in 0..200 {
        if hub.waiters() == 1 {
            break;
        }
        tokio::time::sleep(Duration::from_millis(10)).await;
    }
    assert_eq!(hub.waiters(), 1);
    let api = server.api;
    let started = std::time::Instant::now();
    server.drain(cfg.drain_s).await;
    // The relay keeps the announced 3 s, nothing holds the drain beyond them.
    assert!(started.elapsed() < Duration::from_secs(6), "the drain ran over: {:?}", started.elapsed());
    // The in-flight request finished normally, early (not after its 25 s).
    let (r, took) = poll.await.unwrap();
    assert_eq!((r.status, r.json()), (200, json!([])));
    assert!(took < Duration::from_secs(2), "{took:?}");
    // The relay member heard DRAIN (with a fresh credential), then GONE(restart).
    let d = hc.wait_for(|r| matches!(r, Relayed::Drain(_)), WAIT).await;
    assert_eq!(d, Some(Relayed::Drain(3)));
    assert!(hc.cred.is_some(), "a credential to resume with");
    assert_eq!(hc.wait_for(|r| matches!(r, Relayed::Gone(_)), WAIT).await, Some(Relayed::Gone(gone::RESTART)));
    // Nothing accepts any more.
    assert!(tokio::net::TcpStream::connect(api).await.is_err());
    let _ = std::fs::remove_dir_all(&dir);
}

// ------------------------------------------------------------------------------------------
// The wire document's test vectors.

fn doc_path() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../docs/superpowers/specs/online-wire.md")
}

/// Every vector, from fixed inputs, as `(name, lowercase hex)`.
fn vectors() -> Vec<(&'static str, String)> {
    let mut v: Vec<(&'static str, String)> = Vec::new();
    let seed: [u8; 32] = std::array::from_fn(|i| u8::try_from(i).unwrap());
    let id = SigningKey::from_bytes(&seed);
    let pk = id.verifying_key().to_bytes();
    v.push(("ed25519.seed", hex(&seed)));
    v.push(("ed25519.public", hex(&pk)));
    v.push(("key_id", hex(&key_id(&pk))));
    v.push(("key_hash", hex(&key_hash(&pk))));
    // A signed request.
    let body = br#"{"tag":"Misty#1234"}"#;
    let nonce: [u8; 16] = std::array::from_fn(|i| u8::try_from(i).unwrap());
    let c = canonical(AUD, "POST", "/v1/friends/request", body, 1_800_000_000_000, &nonce, &key_id(&pk));
    v.push(("http.body_sha256", hex(&testclient::sha256(body))));
    v.push(("http.canonical", hex(&c)));
    v.push(("http.sig", hex(&id.sign(&c).to_bytes())));
    // JOIN.
    let (cookie, ticket) = ([0x11u8; 16], [0x22u8; 16]);
    let (ces, res) = ([0x33u8; 32], [0x44u8; 32]);
    let (cep, rep) = (x25519_public(&ces), x25519_public(&res));
    let signed = wire::join_signed_bytes(&cookie, &ticket, &cep);
    let sig = id.sign(&signed).to_bytes();
    v.push(("relay.client_eph", hex(&cep)));
    v.push(("relay.join_signed", hex(&signed)));
    v.push(("relay.join", hex(&client::join(&cookie, &ticket, &pk, &cep, &sig))));
    // Keys and WELCOME.
    let conn = [0x55u8; 16];
    let shared = x25519(&ces, &rep).unwrap();
    let t = Transcript { cookie: &cookie, ticket: &ticket, client_eph: &cep, relay_eph: &rep, conn: &conn, slot: 1 };
    let (up, down) = (mac_key(&shared, &t), down_key(&shared, &t));
    v.push(("relay.relay_eph", hex(&rep)));
    v.push(("relay.shared", hex(&shared)));
    v.push(("relay.up_key", hex(&up)));
    v.push(("relay.down_key", hex(&down)));
    v.push(("relay.welcome", hex(&wire::welcome(&conn, 1, &rep, &down))));
    v.push(("relay.keep", hex(&client::keep(&up, &conn, 1))));
    v.push(("relay.data", hex(&client::data(&up, &conn, 2, 0, b"ct"))));
    v.push(("relay.keep_ack", hex(&wire::keep_ack(&down, 1))));
    v.push(("relay.deliver", hex(&wire::deliver(&down, 2, 1, 2, b"ct"))));
    // A credential.
    let ros = roster(&[(1, [0x88; 32])]).unwrap();
    let cred = Credential::mint(&[0x66; 32], &[0x77; 16], 0, 3, false, &key_hash(&pk), &ros, 1_800_000_600_000);
    let listed = Credential::mint(&[0x66; 32], &[0x77; 16], 0, 3, true, &key_hash(&pk), &ros, 1_800_000_600_000);
    let kicked = skypc_server::relay::credential::kicked(&[[0xBB; 32]]);
    v.push(("cred.roster", hex(&ros)));
    v.push(("cred.credential", hex(&cred)));
    v.push(("cred.credential_listing", hex(&listed)));
    v.push(("cred.kicked", hex(&kicked)));
    let rsigned = wire::resume_signed_bytes(&cookie, &cred, &cep, &ros, &kicked);
    v.push(("relay.resume_signed", hex(&rsigned)));
    v.push(("relay.resume_ticket", hex(&client::resume_ticket(&cred))));
    // End to end.
    v.push(("e2e.app", hex(&testclient::app_seal(&[0x99; 32], 1, 1, 1, b"hello"))));
    let alice_sk = unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    let bob_pk = unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
    let (a, b): ([u8; 32], [u8; 32]) = (alice_sk.try_into().unwrap(), bob_pk.try_into().unwrap());
    v.push(("e2e.box_key", hex(&testclient::box_key(&a, &b).unwrap())));
    let sealed = testclient::seal(&b, b"session key here 32 bytes long!!", &[0xAA; 32]);
    v.push(("e2e.sealed", hex(&sealed)));
    v
}

#[test]
fn wire_doc_vectors_match_implementation() {
    let doc = std::fs::read_to_string(doc_path()).expect("the wire document");
    let mut want = std::collections::HashMap::new();
    for line in doc.lines() {
        let Some((k, val)) = line.split_once(" = ") else { continue };
        let (k, val) = (k.trim(), val.trim());
        if k.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '.' || c == '_')
            && !val.is_empty()
            && val.chars().all(|c| c.is_ascii_hexdigit())
        {
            want.insert(k.to_string(), val.to_string());
        }
    }
    let got = vectors();
    let listing: String = got.iter().map(|(k, v)| format!("{k} = {v}\n")).collect();
    for (k, v) in &got {
        assert_eq!(want.get(*k), Some(v), "vector {k} differs from the document; the implementation's vectors:\n{listing}");
    }
    assert_eq!(want.len(), got.len(), "the document has vectors the test does not check");
}

#[test]
fn sealed_box_matches_nacl() {
    // NaCl's crypto_box test keys (RFC 7748 section 6.1): X25519 and the HSalsa20 key.
    let a: [u8; 32] = unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a").try_into().unwrap();
    let b: [u8; 32] = unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f").try_into().unwrap();
    assert_eq!(hex(&x25519(&a, &b).unwrap()), "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
    assert_eq!(hex(&testclient::box_key(&a, &b).unwrap()), "1b27556473e985d462cd51197a9a46c76009549eac6474f206c4ee0844f68389");
    // A sealed box opens with the recipient's pair only.
    let bsk = [0x42u8; 32];
    let bpk = x25519_public(&bsk);
    let c = testclient::seal(&bpk, b"key", &[0x24; 32]);
    assert_eq!(c.len(), 32 + 16 + 3);
    assert_eq!(testclient::seal_open(&bsk, &bpk, &c).as_deref(), Some(&b"key"[..]));
    assert!(testclient::seal_open(&[0x43; 32], &bpk, &c).is_none());
    // A box sealed by libsodium itself (crypto_box_seal of PyNaCl 1.6.2, random ephemeral key)
    // to the X25519 secret 0x42 x 32: the test client opens it.
    assert_eq!(hex(&bpk), "132c442be010fbd57e72603328aa76e71fccc1503aae219327d14d9c9993f472");
    let sodium = unhex(
        "b2d1cff46653b52affdb4b6d06b4262b1d7f9b51831335e14780bd68f48f2a3bede24745fbfdd5529dba814edc488ee935c1abf5962ec1c3006c22d9ecc149a0f6c58a3377738a5f9aa003",
    );
    assert_eq!(testclient::seal_open(&bsk, &bpk, &sodium).as_deref(), Some(&b"libsodium sealed box vector"[..]));
    let _: Value = json!(null);
}

// ------------------------------------------------------------------------------------------
// Fix round 1.

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn drain_announces_truthfully_and_keeps_relaying() {
    let dir = scratch("truthful");
    let clock = Arc::new(JumpClock::new(T0));
    let cfg = Config { drain_s: 2, ..config(&dir) };
    let server = boot(&cfg, clock.clone()).await;
    let (host, guest, late) = (
        SigningKey::from_bytes(&[7; 32]),
        SigningKey::from_bytes(&[8; 32]),
        SigningKey::from_bytes(&[9; 32]),
    );
    for k in [&host, &guest, &late] {
        server
            .r
            .state
            .store()
            .assign_tag_async(k.verifying_key().to_bytes(), "Relay", clock.now_ms())
            .await
            .unwrap();
    }
    let finder = server.r.state.finder();
    let lo = IpAddr::V4(Ipv4Addr::LOCALHOST);
    let pk = |k: &SigningKey| k.verifying_key().to_bytes();
    let (_rid, ht, gt) = finder.room_with_tickets(&pk(&host), &[pk(&guest)], lo, clock.now_ms()).unwrap();
    let (_rid2, lt, _) = finder.room_with_tickets(&pk(&late), &[pk(&guest)], lo, clock.now_ms()).unwrap();
    let relay = server.relay;
    let sock = || async { Arc::new(UdpSocket::bind("127.0.0.1:0").await.unwrap()) };
    let mut hc = RelayClient::join(sock().await, relay, &host, &ht).await.unwrap();
    let mut gc = RelayClient::join(sock().await, relay, &guest, &gt[0].0).await.unwrap();
    hc.wait_for(|r| matches!(r, Relayed::Peer { slot: 1, .. }), WAIT).await.unwrap();
    let job = server.drain_bg(cfg.drain_s);
    // DRAIN first, telling the truth about the time left.
    let started = std::time::Instant::now();
    assert_eq!(hc.wait_for(|r| matches!(r, Relayed::Drain(_) | Relayed::Gone(_)), WAIT).await, Some(Relayed::Drain(2)));
    assert_eq!(gc.wait_for(|r| matches!(r, Relayed::Drain(_) | Relayed::Gone(_)), WAIT).await, Some(Relayed::Drain(2)));
    // During the announced window the room keeps relaying, and nobody new gets in.
    tokio::time::sleep(Duration::from_millis(800)).await;
    hc.data(1, b"still relaying").await;
    let d = gc.wait_for(|r| matches!(r, Relayed::Deliver { .. } | Relayed::Gone(_)), WAIT).await;
    assert!(matches!(&d, Some(Relayed::Deliver { body, .. }) if body == b"still relaying"), "{d:?}");
    assert!(matches!(RelayClient::join(sock().await, relay, &late, &lt).await, Err(testclient::RelayError::Refused)));
    // GONE(restart) only once the announced time is up.
    assert_eq!(hc.wait_for(|r| matches!(r, Relayed::Gone(_)), WAIT).await, Some(Relayed::Gone(gone::RESTART)));
    assert!(started.elapsed() >= Duration::from_millis(1_500), "GONE came early: {:?}", started.elapsed());
    job.await.unwrap();
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn resumed_room_relinks_to_its_listing() {
    let mut g = game("relink").await;
    let (room, _) = g.host.create_room(&g.lid.clone()).await;
    let cfg = config(&g.dir);
    g.server.take().unwrap().drain(cfg.drain_s).await;
    g.hc.wait_for(|r| matches!(r, Relayed::Gone(_)), WAIT).await.unwrap();
    let server = boot(&cfg, g.clock.clone()).await;
    g.clock.advance(61_000);
    g.htap.retarget(server.relay);
    g.host.api = server.api;
    let hcred = g.hc.cred.unwrap();
    let _hc = RelayClient::resume_retry(g.hc.sock.clone(), g.htap.front, &g.host.key, &hcred, &[], g.clock.as_ref()).await.unwrap();
    // The host publishes again (listings do not survive a restart): the resumed room follows it.
    let lid = g
        .host
        .publish(json!({"preset": 0, "tags": [0], "place": 3, "slots": 1, "build": "120-1a2b3c", "rom": ROM,
                        "show_tag": true, "friends_only": false}))
        .await;
    let (again, _) = g.host.create_room(&lid).await;
    assert_eq!(again, room, "the listing is linked to the resumed room, not a second one");
    assert_eq!(server.r.state.finder().rooms().len(), 1);
    server.drain(cfg.drain_s).await;
    let _ = std::fs::remove_dir_all(&g.dir);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn resume_secret_defaults_next_to_the_store() {
    let dir = scratch("secretdefault");
    let cfg = Config { resume_secret_path: None, ..config(&dir) };
    let server = boot(&cfg, Arc::new(JumpClock::new(T0))).await;
    let f = dir.join("resume.key");
    let meta = std::fs::metadata(&f).expect("resume.key next to the store");
    assert_eq!(meta.len(), 32);
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        assert_eq!(meta.permissions().mode() & 0o777, 0o600);
    }
    server.drain(cfg.drain_s).await;
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn e2e_replayed_sess_is_ignored() {
    let mut g = game("sessreplay").await;
    exchange(&mut g.gc, &mut g.ge, &mut g.hc, &mut g.he, 0, b"epoch 1").await;
    rekey(&mut g).await;
    exchange(&mut g.gc, &mut g.ge, &mut g.hc, &mut g.he, 0, b"epoch 2").await;
    let (epoch, ctr, key) = (g.ge.epoch, g.ge.ctr, g.ge.key);
    // A relay (or anyone with the down key) replays the old SESS: the guest must not go back.
    let old = g.sess1.clone();
    g.hc.data(1, &old).await;
    assert_eq!(deliver_sess(&mut g).await, Some(false), "an old epoch is refused");
    assert_eq!((g.ge.epoch, g.ge.ctr, g.ge.key), (epoch, ctr, key), "nothing reset");
    exchange(&mut g.gc, &mut g.ge, &mut g.hc, &mut g.he, 0, b"still epoch 2").await;
    let sent = testclient::app_sent(&g.gtap);
    let unique: std::collections::HashSet<_> = sent.iter().collect();
    assert_eq!(unique.len(), sent.len(), "a nonce repeated: {sent:?}");
    let _ = std::fs::remove_dir_all(&g.dir);
}


#[test]
fn e2e_state_is_restored_whole_or_the_visit_starts_over() {
    use testclient::Visit;
    let host = SigningKey::from_bytes(&[5; 32]);
    let guest_kh = [6u8; 32];
    let mut v = Visit::new();
    let key = [0x77; 32];
    let sess = testclient::sess(&host, 3, &guest_kh, &v.xpk, &key, &[0x11; 32]);
    let host_kh = testclient::sha256(&host.verifying_key().to_bytes());
    let (epoch, k) = testclient::open_sess(&sess, &host_kh, &guest_kh, &v.xsk, &v.xpk).unwrap();
    let mut e = E2e::new(1, [0; 32], 0);
    assert!(e.accept_sess(epoch, k));
    e.seal(b"one");
    e.seal(b"two");
    v.e2e = Some(e);
    let blob = v.persist();
    // Whole: the same key pair, epoch, session key and counter; the next packet continues.
    let mut back = Visit::restore(&blob).expect("whole state");
    assert_eq!(back.xpk, v.xpk);
    let be = back.e2e.as_mut().unwrap();
    assert_eq!((be.epoch, be.key, be.ctr), (3, key, 2));
    be.seal(b"three");
    assert_eq!(be.ctr, 3);
    // Without its epoch and counter (cut short), or altered: not restored at all. The client
    // starts a new visit with a new key pair, which the old SESS cannot reach.
    for bad in [blob[..32 + 32].to_vec(), blob[..32].to_vec(), { let mut b = blob.clone(); b[70] ^= 1; b }] {
        assert!(Visit::restore(&bad).is_none(), "partial or altered state must not come back");
    }
    let fresh = Visit::new();
    assert_ne!(fresh.xpk, v.xpk);
    assert!(testclient::open_sess(&sess, &host_kh, &guest_kh, &fresh.xsk, &fresh.xpk).is_none(), "the old key is gone");
    // At the last epoch the host cannot rekey: it makes a new room (no panic).
    let mut last = E2e::new(0, key, u32::MAX);
    assert_eq!(last.rekey([1; 32]), None);
}

#[test]
fn e2e_counter_is_persisted_ahead_of_use() {
    use testclient::Visit;
    let mut v = Visit::new();
    v.e2e = Some(E2e::new(1, [0x42; 32], 7));
    let mut disk = v.persist();
    let ctr_of = |b: &[u8]| u64::from_be_bytes(b[5..13].try_into().unwrap());
    // Packets go out, then the client crashes without writing anything more.
    let mut sent: Vec<u64> = (0..3).map(|i| ctr_of(&v.seal(&mut disk, &[i]))).collect();
    let mut back = Visit::restore(&disk).expect("whole state");
    let next = ctr_of(&back.seal(&mut disk, b"after the crash"));
    assert!(next > *sent.iter().max().unwrap(), "counter {next} reused after {sent:?}");
    // Past the first reserve, crash again: still ahead of everything sent.
    sent.extend((0..1100u32).map(|i| ctr_of(&back.seal(&mut disk, &i.to_be_bytes()))));
    let mut again = Visit::restore(&disk).expect("whole state");
    let next = ctr_of(&again.seal(&mut disk, b"after the second crash"));
    assert!(next > *sent.iter().max().unwrap(), "counter {next} reused");
}
