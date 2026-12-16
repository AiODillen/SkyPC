// The carrier of online play (game/src/skyonline/relay_link.cpp): UDP sockets + relay session + E2E as a netplay::Session::Carrier.
// Everything runs in-process: an in-memory datagram network (FakeNet/FakeSock, injected as the socket factory), a fake relay that
// routes a star between a host and two guests (FakeServer, built on the FakeRelay of online_fake_relay.hpp, with its OWN
// implementation of the key schedule), a fake clock and temp folders. No real sleeping, no threads, no network.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <thread>
#include <chrono>
#include <string>
#include <vector>

#include "netplay.hpp"
#include "online_fake_relay.hpp"
#include "skyonline/crypto.hpp"
#include "skyonline/e2e.hpp"
#include "skyonline/env.hpp"
#include "skyonline/identity.hpp"
#include "skyonline/relay_link.hpp"
#include "skyonline/wire.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace skyonline;
using namespace skyonline_fake;
namespace fs = std::filesystem;
using Kind = LinkEvent::Kind;

namespace {

constexpr std::uint64_t T0 = 1'800'000'000'000ull;

// The E2E overhead is 29 bytes: the Session's datagram size must leave room for it in a relay DATA body (1157 bytes).
static_assert(netplay::kMaxDatagram + kAppOverhead <= kMaxBody, "netplay::kMaxDatagram must fit an APP body");
static_assert(netplay::kMaxDatagram == 1100, "the Session's datagram size for the relay carrier");
static_assert(RelayLink::kMaxPayload == 1128, "1157 minus the E2E overhead");

std::uint64_t ep_key(const Endpoint& e) { return (std::uint64_t(e.ip) << 16) | e.port; }

// ---- the in-memory datagram network --------------------------------------------------------------------------------------

struct FakeServer;
struct FakeNet;

struct FakeSock : UdpSocket {
    FakeNet& net;
    Endpoint self;
    std::deque<std::pair<Endpoint, Bytes>> in;
    std::uint64_t recv_calls = 0, sends = 0;
    std::vector<Endpoint> sent_to;
    bool fail_send = false;
    bool deaf = false;  // the network eats everything addressed to this socket
    std::function<void(const Bytes&)> on_send;  // sees every datagram the moment the link sends it
    FakeSock(FakeNet& n, Endpoint e);
    ~FakeSock() override;
    bool send_to(const Endpoint& to, const std::uint8_t* d, std::size_t n) override;
    int recv_from(std::uint8_t* buf, std::size_t cap, Endpoint& from) override {
        recv_calls++;
        if (in.empty()) return kRecvNothing;
        auto [f, d] = std::move(in.front());
        in.pop_front();
        from = f;
        const std::size_t k = std::min(cap, d.size());
        std::memcpy(buf, d.data(), k);
        return int(k);
    }
};

struct FakeNet {
    Endpoint relay{0x0A000001, 4000};
    std::map<std::uint64_t, FakeSock*> socks;
    FakeServer* server = nullptr;
    std::uint64_t moved = 0;
    std::uint32_t next_ip = 0x0A000100;
    std::deque<Endpoint> reserved;  // endpoints the next sockets will get
    SocketFactory factory() {
        return [this]() -> std::unique_ptr<UdpSocket> {
            Endpoint e{next_ip++, 5000};
            if (!reserved.empty()) {
                e = reserved.front();
                reserved.pop_front();
            }
            return std::make_unique<FakeSock>(*this, e);
        };
    }
    void to_client(const Endpoint& to, const Bytes& d, const Endpoint& from) {
        const auto it = socks.find(ep_key(to));
        if (it == socks.end()) return;
        moved++;
        if (!it->second->deaf) it->second->in.emplace_back(from, d);
    }
    bool route(const Endpoint& from, const Endpoint& to, const Bytes& d);
};

FakeSock::FakeSock(FakeNet& n, Endpoint e) : net(n), self(e) { net.socks[ep_key(e)] = this; }
FakeSock::~FakeSock() { net.socks.erase(ep_key(self)); }
bool FakeSock::send_to(const Endpoint& to, const std::uint8_t* d, std::size_t n) {
    sends++;
    sent_to.push_back(to);
    if (on_send) on_send(Bytes(d, d + n));
    if (fail_send) return false;
    return net.route(self, to, Bytes(d, d + n));
}

// ---- the fake relay: a star between up to four members -------------------------------------------------------------------------

struct Conn {
    Endpoint addr;
    std::unique_ptr<FakeRelay> fr;
    std::uint8_t slot = 0;
    Key32 kh{};
    bool cred_sent = false;
};

struct FakeServer {
    FakeNet& net;
    std::uint64_t* clock;
    ScriptRng rng{99};
    std::map<std::uint64_t, std::unique_ptr<FakeRelay>> pending;  // by source: the relay half with the cookie it issued
    std::map<std::uint64_t, Conn> conns;                           // by source
    struct Ticket {
        std::uint8_t slot;
        Key32 kh;
    };
    std::map<Id16, Ticket> tickets;
    struct Issued {
        std::uint8_t slot;
        Key32 kh;
    };
    std::map<Bytes, Issued> issued;
    std::set<Key32> kicked;
    std::deque<std::pair<Endpoint, Bytes>> inbox;
    bool mute = false;                  // swallow everything the clients send
    bool suppress_gone_on_kick = false; // the kicked guest "missed" its GONE
    bool suppress_peer_on_kick = false; // the host's PEER(kicked) does not arrive (lost, late)
    bool host_back = true;              // after restart(): guests are refused until the host resumed
    int serial = 0;
    struct Seen {
        std::uint8_t from, to;
        Bytes body;
    };
    std::vector<Seen> seen;  // every DATA body that passed
    int counter_serial = 0;
    int leaves = 0;                     // LEAVE messages that reached the relay
    int lose_leaves = 0;                // this many LEAVE datagrams get lost on the way
    bool park_peers = false;            // hold back the roster PEERs a connecting host gets (released by release_parked)
    std::vector<std::pair<Endpoint, Bytes>> parked;

    FakeServer(FakeNet& n, std::uint64_t* c) : net(n), clock(c) { net.server = this; }
    ~FakeServer() { net.server = nullptr; }

    void to(const Endpoint& e, const Bytes& d) { net.to_client(e, d, net.relay); }
    Conn* at_slot(std::uint8_t s) {
        for (auto& [k, c] : conns)
            if (c.slot == s) return &c;
        return nullptr;
    }
    Bytes roster_of_host() {
        Bytes r(100, 0);
        int n = 0;
        for (auto& [k, c] : conns)
            if (c.slot != 0 && n < 3) {
                r[1 + n * 33] = c.slot;
                std::copy(c.kh.begin(), c.kh.end(), r.begin() + 2 + n * 33);
                n++;
            }
        r[0] = std::uint8_t(n);
        return r;
    }
    void send_credential(Conn& c) {
        Bytes c48 = cred48(c.slot, *clock + 600'000, 0x40);
        const int s = ++serial;
        for (int i = 0; i < 4; i++) c48[16 + i] = std::uint8_t(s >> (8 * i));
        for (int i = 32; i < 48; i++) c48[i] = std::uint8_t(i * 7 + s);
        const Bytes roster = c.slot == 0 ? roster_of_host() : Bytes(100, 0);
        Credential cr;
        if (!parse_credential(c48, roster, cr)) std::abort();
        issued[c48] = {c.slot, c.kh};
        c.cred_sent = true;
        to(c.addr, c.fr->credential(cr));
    }
    // Tells the member at `to_slot` something about slot `about` (as the relay's PEER would).
    void peer(std::uint8_t to_slot, std::uint8_t about, std::uint8_t event, const Key32& kh) {
        if (Conn* c = at_slot(to_slot)) to(c->addr, c->fr->peer(about, event, kh));
    }
    void peer_to_others(const Conn& who, std::uint8_t event) {
        for (auto& [k, o] : conns)
            if (&o != &who) to(o.addr, o.fr->peer(who.slot, event, who.kh));
    }
    void welcome(Conn& c) {
        to(c.addr, c.fr->welcome());
        for (auto& [k, o] : conns)
            if (&o != &c) {
                if (park_peers && c.slot == 0) parked.emplace_back(c.addr, c.fr->peer(o.slot, 1, o.kh));
                else to(c.addr, c.fr->peer(o.slot, 1, o.kh));
            }
        for (auto& [k, o] : conns)
            if (&o != &c) to(o.addr, o.fr->peer(c.slot, 1, c.kh));
        if (c.slot != 0)
            if (Conn* h = at_slot(0)) send_credential(*h);  // the host's roster changed
    }
    // Replace whoever holds `slot` or this key (same key joining again).
    void replace(std::uint8_t slot, const Key32& kh, const Endpoint& newcomer) {
        std::vector<std::uint64_t> drop;
        for (auto& [k, c] : conns)
            if ((c.slot == slot || c.kh == kh)) drop.push_back(k);
        for (auto k : drop) {
            Conn old = std::move(conns[k]);
            conns.erase(k);
            for (auto& [k2, o] : conns) to(o.addr, o.fr->peer(old.slot, 5, old.kh));
            if (old.addr != newcomer) to(old.addr, old.fr->gone(5));
        }
    }
    void release_parked() {
        for (auto& [e, d] : parked) to(e, d);
        parked.clear();
    }
    void restart() {
        for (auto& [k, c] : conns) to(c.addr, c.fr->gone(7));
        conns.clear();
        pending.clear();
        host_back = false;
    }
    void close_room() {
        for (auto& [k, c] : conns) to(c.addr, c.fr->gone(6));
        conns.clear();
    }
    void drain_all(std::uint16_t seconds) {
        for (auto& [k, c] : conns) to(c.addr, c.fr->drain(seconds));
    }
    void inject_deliver(std::uint8_t to_slot, std::uint8_t from, const Bytes& body) {
        if (Conn* c = at_slot(to_slot)) to(c->addr, c->fr->sealed(0x07, FakeRelay::f_deliver(from, 77, body)));
    }

    void handle(const Endpoint& from, const Bytes& d) {
        if (mute) return;
        const std::uint64_t key = ep_key(from);
        if (d.size() == 64 && d[0] == 1 && d[1] == 0x01) {  // HELLO
            auto fr = std::make_unique<FakeRelay>(0);
            for (auto& b : fr->cookie) rng.bytes(&b, 1);
            for (auto& b : fr->conn) rng.bytes(&b, 1);
            rng.bytes(fr->sec.data(), 32);
            fr->pub = x25519_public(fr->sec);
            to(from, fr->cookie_msg());
            pending[key] = std::move(fr);
            return;
        }
        if (d.size() == 248 && d[1] == 3) {  // JOIN
            auto it = pending.find(key);
            if (it == pending.end()) return;
            Id16 tk;
            std::copy(d.begin() + 18, d.begin() + 34, tk.begin());
            const auto t = tickets.find(tk);
            if (t == tickets.end()) return to(from, FakeRelay::refused());
            Key32 ed;
            std::copy(d.begin() + 34, d.begin() + 66, ed.begin());
            if (key_hash_of(ed) != t->second.kh || kicked.count(t->second.kh)) return to(from, FakeRelay::refused());
            auto fr = std::move(it->second);
            pending.erase(it);
            fr->slot = t->second.slot;
            if (!fr->on_join(d, &tk)) return;
            tickets.erase(t);  // single use
            replace(fr->slot, t->second.kh, from);
            Conn c;
            c.addr = from;
            c.slot = fr->slot;
            c.kh = key_hash_of(ed);
            c.fr = std::move(fr);
            Conn& ref = conns[key] = std::move(c);
            welcome(ref);
            return;
        }
        if (d.size() == 551 && d[1] == 0x12) {  // RESUME
            auto it = pending.find(key);
            if (it == pending.end()) return;
            const Bytes c48(d.begin() + 18, d.begin() + 66);
            const auto is = issued.find(c48);
            Key32 ed;
            std::copy(d.begin() + 66, d.begin() + 98, ed.begin());
            if (is == issued.end() || key_hash_of(ed) != is->second.kh || kicked.count(is->second.kh)) return to(from, FakeRelay::refused());
            Credential cr;
            if (!parse_credential(c48, Bytes(d.begin() + 194, d.begin() + 294), cr) || cr.expiry_ms <= *clock) return to(from, FakeRelay::refused());
            if (is->second.slot != 0 && !host_back) return to(from, FakeRelay::refused());
            auto fr = std::move(it->second);
            pending.erase(it);
            fr->slot = is->second.slot;
            if (!fr->on_resume(d, cr)) return;
            if (fr->slot == 0) host_back = true;
            replace(fr->slot, is->second.kh, from);
            Conn c;
            c.addr = from;
            c.slot = fr->slot;
            c.kh = is->second.kh;
            c.fr = std::move(fr);
            Conn& ref = conns[key] = std::move(c);
            welcome(ref);
            return;
        }
        // Member messages.
        auto ci = conns.find(key);
        if (ci == conns.end()) return;
        Conn& c = ci->second;
        if (lose_leaves > 0 && d.size() > 1 && d[1] == 0x0A) {  // (lost on the way: the relay never sees its counter)
            lose_leaves--;
            return;
        }
        Up u;
        if (!c.fr->accept_up(d, &u)) return;
        if (!c.cred_sent) send_credential(c);
        switch (u.type) {
            case 0x08: to(c.addr, c.fr->keep_ack()); break;
            case 0x06: {
                seen.push_back({c.slot, u.to, u.body});
                const Bytes f = FakeRelay::f_deliver(c.slot, u.counter, u.body);
                if (c.slot == 0) {
                    for (auto& [k, o] : conns)
                        if (o.slot != 0 && (u.to == 0xFF || u.to == o.slot)) to(o.addr, o.fr->sealed(0x07, f));
                } else if (u.to == 0) {
                    if (Conn* h = at_slot(0)) to(h->addr, h->fr->sealed(0x07, f));
                }
                break;
            }
            case 0x0B:
                if (c.slot == 0) {
                    if (Conn* g = at_slot(u.to)) {
                        kicked.insert(g->kh);
                        Conn gone = std::move(*g);
                        conns.erase(ep_key(gone.addr));
                        if (!suppress_gone_on_kick) to(gone.addr, gone.fr->gone(3));
                        for (auto& [k, o] : conns)
                            if (!(suppress_peer_on_kick && o.slot == 0)) to(o.addr, o.fr->peer(gone.slot, 3, gone.kh));
                        send_credential(*at_slot(0));
                    }
                }
                break;
            case 0x0A: {
                leaves++;
                Conn gone = std::move(c);
                conns.erase(ci);
                to(gone.addr, gone.fr->gone(2));
                if (gone.slot == 0) {
                    close_room();
                } else {
                    for (auto& [k, o] : conns) to(o.addr, o.fr->peer(gone.slot, 2, gone.kh));
                    if (Conn* h = at_slot(0)) send_credential(*h);
                }
                break;
            }
            default: break;
        }
    }
    void run() {
        while (!inbox.empty()) {
            auto [from, d] = std::move(inbox.front());
            inbox.pop_front();
            handle(from, d);
        }
    }
};

bool FakeNet::route(const Endpoint& from, const Endpoint& to, const Bytes& d) {
    moved++;
    if (to == relay && server) {
        server->inbox.emplace_back(from, d);
        return true;
    }
    const auto it = socks.find(ep_key(to));
    if (it != socks.end() && !it->second->deaf) it->second->in.emplace_back(from, d);
    return true;
}

// ---- players and the world ----------------------------------------------------------------------------------------------------

struct Player {
    std::string name, tag;
    Ed25519Keys id;
    Key32 hash{};
    fs::path dir;
    std::unique_ptr<Pins> pins;
    Player(const std::string& dir_root, const std::string& n, const std::string& t, std::uint8_t seed) : name(n), tag(t) {
        id = ed25519_from_seed(filled<32>(seed));
        hash = key_hash_of(id.pub);
        dir = fs::path(dir_root) / n;
        fs::create_directories(dir);
        pins = std::make_unique<Pins>(dir);
    }
};

struct World {
    std::string root;
    std::uint64_t t = T0;
    FakeNet net;
    FakeServer server;
    Player host, g1, g2;
    std::map<Key32, std::string> tags;
    std::vector<RelayLink*> links;
    ScriptRng rng{5};
    std::map<RelayLink*, std::vector<LinkEvent>> ev;

    explicit World(const std::string& name)
        : root(std::string(ONLINE_LINK_TMP) + "/" + name),
          server(net, &t),
          host(prepare(root), "host", "Host#0001", 0x11),
          g1(root, "g1", "Alice#0002", 0x12),
          g2(root, "g2", "Bob#0003", 0x13) {
        for (Player* p : {&host, &g1, &g2}) tags[p->hash] = p->tag;
    }
    static std::string prepare(const std::string& r) {
        fs::remove_all(r);
        fs::create_directories(r);
        return r;
    }
    Id16 ticket_for(const Player& p, std::uint8_t slot, std::uint8_t tagbyte) {
        const Id16 tk = filled<16>(tagbyte);
        server.tickets[tk] = {slot, p.hash};
        return tk;
    }
    LinkDeps deps(Player& p, const std::string& room = "room1") {
        LinkDeps d;
        d.identity = p.id;
        d.pins = p.pins.get();
        d.tag_of = [this](const Key32& h) {
            const auto it = tags.find(h);
            return it == tags.end() ? std::string() : it->second;
        };
        d.relay = "relay.test:4000";
        d.resolve = [this](const std::string&, Endpoint& e) {
            resolves++;
            e = net.relay;
            return true;
        };
        d.open_socket = net.factory();
        d.dir = p.dir;
        d.room = room;
        d.server_ms = [this]() { return std::int64_t(t); };
        d.rng = &rng;
        return d;
    }
    int resolves = 0;

    void add(RelayLink* l) { links.push_back(l); }
    void drop(RelayLink* l) { links.erase(std::remove(links.begin(), links.end(), l), links.end()); }
    void collect() {
        for (RelayLink* l : links)
            for (auto& e : l->take_events()) ev[l].push_back(e);
    }
    // Rounds of: every link pumps, the server answers; time moves `ms` per round. Stops when a whole round moved nothing.
    void settle(int max_rounds = 60, std::uint64_t ms = 5) {
        for (int r = 0; r < max_rounds; r++) {
            const std::uint64_t before = net.moved;
            t += ms;
            for (RelayLink* l : links) l->pump(t);
            server.run();
            for (RelayLink* l : links) l->pump(t);
            collect();
            if (net.moved == before && r > 1) return;
        }
    }
    void advance(std::uint64_t total_ms, std::uint64_t step = 100) {
        for (std::uint64_t d = 0; d < total_ms; d += step) {
            t += step;
            for (RelayLink* l : links) l->pump(t);
            server.run();
            for (RelayLink* l : links) l->pump(t);
            collect();
        }
    }
    bool saw(RelayLink* l, Kind k) {
        for (auto& e : ev[l])
            if (e.kind == k) return true;
        return false;
    }
    int count(RelayLink* l, Kind k) {
        int n = 0;
        for (auto& e : ev[l])
            if (e.kind == k) n++;
        return n;
    }
};

// Host + guest 1 (+ guest 2), settled and keyed.
struct Room {
    World w;
    std::unique_ptr<RelayLink> h, a, b;
    explicit Room(const std::string& name, bool two = true) : w(name) {
        h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
        w.add(h.get());
        w.settle();
        a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
        w.add(a.get());
        w.settle();
        if (two) {
            b = RelayLink::join(w.deps(w.g2), w.ticket_for(w.g2, 2, 0xA2), w.host.tag, w.host.hash);
            w.add(b.get());
            w.settle();
        }
    }
    bool ready() const { return h->state() == LinkState::Ready && a->state() == LinkState::Ready && (!b || b->state() == LinkState::Ready); }
};

Bytes payload(int i, int n = 40) {
    Bytes p(n);
    for (int k = 0; k < n; k++) p[k] = std::uint8_t(i * 31 + k * 7);
    return p;
}

// All messages waiting at a link.
std::vector<std::pair<std::uint64_t, Bytes>> drain(RelayLink& l) {
    std::vector<std::pair<std::uint64_t, Bytes>> v;
    std::uint64_t peer;
    Bytes m;
    while (l.receive(peer, m)) v.emplace_back(peer, m);
    return v;
}

// The SESS of a new epoch counted at the relay: from the host (slot 0) to `to`.
int sess_to(World& w, std::uint8_t to) {
    int n = 0;
    for (auto& s : w.server.seen)
        if (s.from == 0 && s.to == to && !s.body.empty() && s.body[0] == 2) n++;
    return n;
}

std::uint32_t app_epoch(const Bytes& body) {
    return body.size() >= 5 ? (std::uint32_t(body[1]) << 24 | std::uint32_t(body[2]) << 16 | std::uint32_t(body[3]) << 8 | body[4]) : 0;
}
std::uint64_t app_counter(const Bytes& body) { return body.size() >= 13 ? get_u64(body.data() + 5) : 0; }

// ---------------------------------------------------------------------------------------------------------------------------

void test_handshake_and_keying() {
    Room r("handshake");
    CHECK(r.h->state() == LinkState::Ready && r.h->slot() == 0);
    CHECK(r.a->state() == LinkState::Ready && r.a->slot() == 1);
    CHECK(r.b->state() == LinkState::Ready && r.b->slot() == 2);
    // The guests are Ready only after a SESS; both hold the host's epoch, which is newer than the first SESS.
    CHECK(r.a->epoch() >= 1 && r.b->epoch() == r.h->epoch() && r.a->epoch() == r.h->epoch());
    CHECK(r.w.saw(r.a.get(), Kind::Ready) && r.w.saw(r.b.get(), Kind::Ready));
    // Members: the host sees both guests with their tags (from tag_of) keyed; a guest sees the host.
    auto hm = r.h->members();
    CHECK(hm.size() == 2 && hm[0].slot == 1 && hm[0].tag == "Alice#0002" && hm[0].keyed && hm[1].slot == 2 && hm[1].tag == "Bob#0003" && hm[1].keyed);
    auto am = r.a->members();
    bool host_seen = false;
    for (auto& m : am) host_seen = host_seen || (m.slot == 0 && m.tag == "Host#0001" && m.keyed);
    CHECK(host_seen);
    // The pins are set by the accepted KEYX / SESS and by nothing else.
    CHECK(r.w.host.pins->pinned("Alice#0002") && *r.w.host.pins->pinned("Alice#0002") == r.w.g1.id.pub);
    CHECK(r.w.g1.pins->pinned("Host#0001") && *r.w.g1.pins->pinned("Host#0001") == r.w.host.id.pub);
    // A PEER alone pins nothing: a third member the relay announces (and the tag table knows) that never sends a KEYX stays unpinned.
    {
        const Ed25519Keys carol = ed25519_from_seed(filled<32>(0x14));
        r.w.tags[key_hash_of(carol.pub)] = "Carol#0004";
        Conn* hc = r.w.server.at_slot(0);
        CHECK(hc != nullptr);
        const std::size_t pins_before = r.w.host.pins->size();
        r.w.server.to(hc->addr, hc->fr->peer(3, 1, key_hash_of(carol.pub)));
        r.w.settle();
        CHECK(r.h->members().size() == 3 && !r.w.host.pins->pinned("Carol#0004") && r.w.host.pins->size() == pins_before);
        r.w.server.to(hc->addr, hc->fr->peer(3, 2, key_hash_of(carol.pub)));
        r.w.settle();
    }
    // Every socket sent to the relay and to nobody else.
    for (auto& [k, s] : r.w.net.socks)
        for (const Endpoint& e : s->sent_to) CHECK(e == r.w.net.relay);
    // One name resolution per link.
    CHECK(r.w.resolves == 3);
}

void test_exchange_500() {
    Room r("exchange");
    CHECK(r.ready());
    netplay::Session::Carrier ch = r.h->carrier(), ca = r.a->carrier(), cb = r.b->carrier();
    // Each guest to the host and back, 500 packets each way, in order, through the carrier interface.
    for (int i = 0; i < 500; i++) {
        ca.send(0, payload(i));
        cb.send(0, payload(1000 + i, 90));
        ch.send(1, payload(2000 + i, 200));
        ch.send(2, payload(3000 + i, 1100));  // the biggest datagram the Session makes
        if (i % 50 == 49) r.w.settle();
    }
    r.w.settle();
    auto at_h = drain(*r.h), at_a = drain(*r.a), at_b = drain(*r.b);
    CHECK(at_h.size() == 1000 && at_a.size() == 500 && at_b.size() == 500);
    int na = 0, nb = 0;
    bool in_order = true;
    for (auto& [peer, m] : at_h) {
        if (peer == 1) in_order = in_order && m == payload(na++);
        else if (peer == 2) in_order = in_order && m == payload(1000 + nb++, 90);
        else in_order = false;
    }
    CHECK(in_order && na == 500 && nb == 500);
    for (int i = 0; i < 500; i++) {
        CHECK(at_a[i].first == 0 && at_a[i].second == payload(2000 + i, 200));
        CHECK(at_b[i].first == 0 && at_b[i].second == payload(3000 + i, 1100));
    }
    // The relay saw ciphertext only: no plaintext run of the payloads is in any body it routed.
    const Bytes needle = payload(2003, 200);
    bool leaked = false;
    for (auto& s : r.w.server.seen)
        if (std::search(s.body.begin(), s.body.end(), needle.begin(), needle.begin() + 32) != s.body.end()) leaked = true;
    CHECK(!leaked);
    // Counters: 1..n in order per sender, one epoch.
    std::uint64_t last_a = 0;
    bool counters_ok = true;
    for (auto& s : r.w.server.seen)
        if (s.from == 1 && s.body.size() > 13 && s.body[0] == 3) {
            counters_ok = counters_ok && app_counter(s.body) == last_a + 1;
            last_a = app_counter(s.body);
        }
    CHECK(counters_ok && last_a == 500);
}

void test_oversize_and_closed_send() {
    Room r("oversize", false);
    CHECK(r.ready());
    CHECK(!r.a->send(0, Bytes(RelayLink::kMaxPayload + 1, 1)));
    CHECK(r.a->stats().oversize_rejected == 1);
    const std::size_t queued = r.w.server.inbox.size();
    CHECK(r.a->send(0, Bytes(RelayLink::kMaxPayload, 1)));  // exactly the limit: one DATA body of 1157 bytes
    CHECK(r.w.server.inbox.size() == queued + 1);  // it left at once: send() polls the relay client itself
    r.w.settle();
    auto got = drain(*r.h);
    CHECK(got.size() == 1 && got[0].second.size() == RelayLink::kMaxPayload);
    bool full_body = false;
    for (auto& s : r.w.server.seen) full_body = full_body || s.body.size() == kMaxBody;
    CHECK(full_body);
    // The carrier's send has no result: oversize is dropped without a crash; a peer that does not exist is dropped too.
    netplay::Session::Carrier c = r.a->carrier();
    c.send(0, Bytes(5000, 1));
    c.send(2, Bytes(10, 1));  // a guest only talks to the host
    CHECK(r.h->send(3, Bytes(10, 1)) == false);  // no guest 3
    CHECK(r.h->send(0, Bytes(10, 1)) == false);  // not to itself
    r.w.settle();
    CHECK(drain(*r.h).empty());
}

void test_kick() {
    Room r("kick");
    CHECK(r.ready());
    r.w.server.suppress_gone_on_kick = true;  // guest 2 "missed" its GONE: it must not read on, whatever it is sent
    const std::uint32_t before = r.h->epoch();
    CHECK(r.h->kick(2));
    r.w.settle();
    CHECK(r.h->epoch() > before);          // rekeyed without the kicked guest
    CHECK(r.a->epoch() == r.h->epoch());   // guest 1 got the new key
    CHECK(r.b->epoch() == before);         // guest 2 did not
    // The host's next packets are readable by guest 1 only.
    r.h->send(1, payload(1));
    r.w.settle();
    CHECK(drain(*r.a).size() == 1);
    // What the host seals after the kick, handed to guest 2 by the relay (anyone holding its down key can inject it), is noise.
    Bytes last_app;
    for (auto& s : r.w.server.seen)
        if (s.from == 0 && s.to == 1) last_app = s.body;
    CHECK(!last_app.empty());
    r.w.server.inject_deliver(2, 0, last_app);
    r.w.settle();
    CHECK(drain(*r.b).empty());
    // The kicked list holds its key; the host's blob does not list it as a guest any more.
    auto blob = [&]() {
        Bytes b;
        CHECK(read_file(r.w.host.dir / "online_e2e_room1.bin", b, 4096));
        Blob bl;
        bl.bytes = b;
        return HostE2E::restore(bl, r.w.host.id);
    }();
    CHECK(blob && blob->guests().size() == 1 && blob->guests()[0].slot == 1 && blob->epoch() == r.h->epoch());
    // The host's PEER(kicked) arrives: no second rekey for a guest that is already out.
    const std::uint32_t e = r.h->epoch();
    r.w.advance(500);
    CHECK(r.h->epoch() == e);
    // Not the host, or an unknown slot: refused.
    CHECK(!r.a->kick(2));
    CHECK(!r.h->kick(3));
}

void test_pin_changed_blocks_sess() {
    // Guest 1's tag is pinned on the host to ANOTHER key: PinChanged, no SESS for it; guest 2 is unaffected.
    World w("pinchanged");
    CHECK(w.host.pins->check("Alice#0002", ed25519_from_seed(filled<32>(0x77)).pub) == Pins::PinResult::New);
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    auto b = RelayLink::join(w.deps(w.g2), w.ticket_for(w.g2, 2, 0xA2), w.host.tag, w.host.hash);
    w.add(b.get());
    w.settle();
    w.advance(3000);
    CHECK(w.saw(h.get(), Kind::PinChanged));
    int changed = 0;
    for (auto& e : w.ev[h.get()])
        if (e.kind == Kind::PinChanged) {
            changed++;
            CHECK(e.slot == 1 && e.tag == "Alice#0002");
        }
    CHECK(changed == 1);  // reported once, not on every KEYX retry
    CHECK(a->state() == LinkState::Keying && b->state() == LinkState::Ready);
    CHECK(h->send(1, payload(1)) == false);  // no session for the blocked member
    CHECK(h->send(2, payload(2)));
    bool blocked = false;
    for (auto& m : h->members()) blocked = blocked || (m.slot == 1 && m.blocked && !m.keyed);
    CHECK(blocked);
    // The old pin is untouched (never overwritten without the player's decision).
    CHECK(*w.host.pins->pinned("Alice#0002") == ed25519_from_seed(filled<32>(0x77)).pub);
    // The player decides to trust the new key: the next KEYX (the guest retries) gets its SESS.
    CHECK(w.host.pins->accept_change("Alice#0002", w.g1.id.pub));
    w.advance(3000);
    CHECK(a->state() == LinkState::Ready && h->send(1, payload(3)));

    // Guest side: the host's key differs from the pin for the host's tag.
    World v("pinchanged2");
    CHECK(v.g1.pins->check("Host#0001", ed25519_from_seed(filled<32>(0x78)).pub) == Pins::PinResult::New);
    auto h2 = RelayLink::host(v.deps(v.host), v.ticket_for(v.host, 0, 0xA0));
    v.add(h2.get());
    v.settle();
    // A hash from the service that contradicts the pin is not a join at all (the player settles it in the pins first).
    CHECK(RelayLink::join(v.deps(v.g1), v.ticket_for(v.g1, 1, 0xA9), v.host.tag, v.host.hash)->state() == LinkState::Failed);
    // Without one the pin is the expectation: the relay announces the real host key, which is not the pinned one: refused, no KEYX.
    auto a2 = RelayLink::join(v.deps(v.g1), v.ticket_for(v.g1, 1, 0xA1), v.host.tag);
    v.add(a2.get());
    v.advance(3000);
    CHECK(v.saw(a2.get(), Kind::PinChanged) && a2->state() == LinkState::Keying);
    CHECK(a2->send(0, payload(1)) == false);
    CHECK(h2->stats().keyx_limited == 0 && !v.host.pins->pinned("Alice#0002"));  // (the host never saw a KEYX)

    // The player accepted a change known only by its hash: a server naming another key for the next join is not followed.
    CHECK(v.g2.pins->accept_hash("Host#0001", key_hash_of(ed25519_from_seed(filled<32>(0x79)).pub)));
    CHECK(RelayLink::join(v.deps(v.g2), v.ticket_for(v.g2, 2, 0xAA), v.host.tag, v.host.hash)->state() == LinkState::Failed);
    CHECK(v.g2.pins->accept_hash("Host#0001", v.host.hash));  // ... and the accepted key is
    auto b2 = RelayLink::join(v.deps(v.g2), v.ticket_for(v.g2, 2, 0xA2), v.host.tag, v.host.hash);
    v.add(b2.get());
    v.settle();
    v.advance(3000);
    CHECK(b2->state() == LinkState::Ready && *v.g2.pins->pinned("Host#0001") == v.host.id.pub);
}

void test_pin_refused_unknown_full_invalid() {
    // A member whose key hash maps to no tag, or to a tag that cannot be stored, gets no SESS and is never pinned.
    World w("pinrefused");
    w.tags.erase(w.g1.hash);
    w.tags[w.g2.hash] = std::string("Bad\tTag#0003");  // a control character: not storable
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    auto b = RelayLink::join(w.deps(w.g2), w.ticket_for(w.g2, 2, 0xA2), w.host.tag, w.host.hash);
    w.add(a.get());
    w.add(b.get());
    w.advance(3000);
    CHECK(w.count(h.get(), Kind::PinRefused) == 2);
    CHECK(a->state() == LinkState::Keying && b->state() == LinkState::Keying);
    CHECK(w.host.pins->size() == 0);
    for (auto& m : h->members()) CHECK(m.tag.empty() && m.blocked);  // the invalid tag is never handed out either
}

// The service may learn a guest's name after its PEER arrived (the invite answer still on its way): the host asks again instead
// of keeping "unknown" for the life of the member.
void test_tag_learned_after_the_peer() {
    World w("late_tag");
    w.tags.erase(w.g1.hash);
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    w.settle();
    CHECK(w.saw(h.get(), Kind::PinRefused));
    CHECK(a->state() == LinkState::Keying);
    CHECK(h->members().size() == 1 && h->members()[0].tag.empty() && h->members()[0].blocked && !h->members()[0].keyed);
    w.tags[w.g1.hash] = w.g1.tag;
    w.advance(RelayLink::kKeyxRetryMs + 500);  // the guest asks again with its next KEYX
    w.settle();
    CHECK(a->state() == LinkState::Ready);
    CHECK(h->members().size() == 1 && h->members()[0].tag == w.g1.tag && !h->members()[0].blocked && h->members()[0].keyed);
    CHECK(w.host.pins->pinned(w.g1.tag) && *w.host.pins->pinned(w.g1.tag) == w.g1.id.pub);
    CHECK(w.count(h.get(), Kind::PinRefused) == 1);
}

// A name learned late may belong to a pin that does not match: the "unknown player" refusal reported before must not swallow
// the key-change warning (without it the player could never accept the new key).
void test_late_tag_with_a_changed_key_still_warns() {
    World w("late_tag_changed");
    w.tags.erase(w.g1.hash);
    Key32 old_key = w.g1.id.pub;
    old_key[0] ^= 1;
    CHECK(w.host.pins->check(w.g1.tag, old_key) == Pins::PinResult::New);
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    w.settle();
    CHECK(w.count(h.get(), Kind::PinRefused) == 1 && w.count(h.get(), Kind::PinChanged) == 0);
    w.tags[w.g1.hash] = w.g1.tag;
    w.advance(3 * RelayLink::kKeyxRetryMs + 500);  // several KEYX retries: the warning comes once
    w.settle();
    CHECK(w.count(h.get(), Kind::PinChanged) == 1);
    CHECK(w.count(h.get(), Kind::PinRefused) == 1);
    CHECK(a->state() == LinkState::Keying);
    CHECK(h->members().size() == 1 && h->members()[0].tag == w.g1.tag && h->members()[0].blocked && !h->members()[0].keyed);
    CHECK(w.host.pins->pinned(w.g1.tag) && *w.host.pins->pinned(w.g1.tag) == old_key);
}

void test_duplicate_slot_and_own_slot_in_peer() {
    Room r("dupslot", false);
    CHECK(r.ready());
    // The relay announces slot 1 again with another key (no left/replaced in between): inconsistent, the newcomer gets no SESS.
    Conn* host_conn = r.w.server.at_slot(0);
    Conn* g1c = r.w.server.at_slot(1);
    CHECK(host_conn && g1c);
    const Key32 other = key_hash_of(r.w.g2.id.pub);
    r.w.server.to(host_conn->addr, host_conn->fr->peer(1, 1, other));
    r.w.settle();
    CHECK(r.w.saw(r.h.get(), Kind::Inconsistent));
    bool still_alice = false;
    for (auto& m : r.h->members()) still_alice = still_alice || (m.slot == 1 && m.key_hash == key_hash_of(r.w.g1.id.pub) && m.blocked);
    CHECK(still_alice);  // the slot is blocked until it is cleared by a leave, not handed to the newcomer
    // Our own slot, our own key under another slot, and slots outside 0..3 are inconsistent too.
    const std::size_t before = r.w.ev[r.h.get()].size();
    r.w.server.to(host_conn->addr, host_conn->fr->peer(0, 1, other));
    r.w.server.to(host_conn->addr, host_conn->fr->peer(2, 1, key_hash_of(r.w.host.id.pub)));
    r.w.server.to(host_conn->addr, host_conn->fr->peer(9, 1, other));
    r.w.settle();
    int bad = 0;
    for (std::size_t i = before; i < r.w.ev[r.h.get()].size(); i++) bad += r.w.ev[r.h.get()][i].kind == Kind::Inconsistent;
    CHECK(bad == 3);
    CHECK(r.h->members().size() == 1);
}

void test_keyx_rate_limit() {
    Room r("ratelimit", false);
    CHECK(r.ready());
    // A replayed KEYX would burn an epoch and rekey the room each time: 3 in a burst, then one per second.
    Bytes keyx;
    for (auto& s : r.w.server.seen)
        if (s.from == 1 && !s.body.empty() && s.body[0] == 1) keyx = s.body;
    CHECK(keyx.size() == kKeyxLen);
    const std::uint32_t before = r.h->epoch();
    for (int i = 0; i < 100; i++) r.w.server.inject_deliver(0, 1, keyx);
    r.w.settle();
    CHECK(r.h->epoch() - before <= 3);
    CHECK(r.h->stats().keyx_limited >= 90);
    // A second later one more goes through.
    r.w.advance(1100);
    const std::uint32_t mid = r.h->epoch();
    r.w.server.inject_deliver(0, 1, keyx);
    r.w.settle();
    CHECK(r.h->epoch() == mid + 1);
    // The guest has the newest epoch (its SESS were sent, and it took them in order).
    CHECK(r.a->epoch() == r.h->epoch());
}

void test_sess_for_all_and_host_blob_persisted() {
    Room r("sessall", false);
    CHECK(r.ready());
    const std::uint32_t e1 = r.h->epoch();
    // A second guest joins: its KEYX rekeys the room; guest 1 must get the new SESS too (take_other_sess), and the host's blob
    // is on disk with the new epoch and both guests.
    r.b = RelayLink::join(r.w.deps(r.w.g2), r.w.ticket_for(r.w.g2, 2, 0xA2), r.w.host.tag, r.w.host.hash);
    r.w.add(r.b.get());
    r.w.settle();
    CHECK(r.b->state() == LinkState::Ready);
    CHECK(r.h->epoch() > e1 && r.a->epoch() == r.h->epoch() && r.b->epoch() == r.h->epoch());
    Bytes b;
    CHECK(read_file(r.w.host.dir / "online_e2e_room1.bin", b, 4096));
    Blob bl;
    bl.bytes = b;
    auto restored = HostE2E::restore(bl, r.w.host.id);
    CHECK(restored && restored->epoch() == r.h->epoch() && restored->guests().size() == 2);
    // Both guests talk to the host and read the host's answer under the new epoch.
    r.a->send(0, payload(1));
    r.b->send(0, payload(2));
    r.h->send(1, payload(3));
    r.h->send(2, payload(4));
    r.w.settle();
    CHECK(drain(*r.h).size() == 2 && drain(*r.a).size() == 1 && drain(*r.b).size() == 1);
    // A guest leaves: the host rekeys without it (the remaining guest follows) and persists.
    const std::uint32_t e2 = r.h->epoch();
    CHECK(r.b->leave());
    r.w.settle();
    r.w.advance(2500);
    CHECK(r.h->epoch() > e2 && r.a->epoch() == r.h->epoch());
    CHECK(read_file(r.w.host.dir / "online_e2e_room1.bin", b, 4096));
    bl.bytes = b;
    restored = HostE2E::restore(bl, r.w.host.id);
    CHECK(restored && restored->guests().size() == 1 && restored->guests()[0].slot == 1);
}

void test_lost_sess_is_resent_and_keyx_retried() {
    Room r("lostsess", false);
    CHECK(r.ready());
    // Guest 2 joins but the SESS to it is lost (the network eats everything the relay sends to it for a moment): it asks again.
    r.b = RelayLink::join(r.w.deps(r.w.g2), r.w.ticket_for(r.w.g2, 2, 0xA2), r.w.host.tag, r.w.host.hash);
    r.w.add(r.b.get());
    r.w.settle(8);
    const Endpoint b_addr = r.w.server.at_slot(2) ? r.w.server.at_slot(2)->addr : Endpoint{};
    CHECK(b_addr.ip != 0);
    r.w.advance(200);
    FakeSock* bs = r.w.net.socks[ep_key(b_addr)];
    // Wipe what is queued for it and keep wiping for 1 s.
    for (int i = 0; i < 10; i++) {
        bs->in.clear();
        r.w.advance(100);
    }
    bs->in.clear();
    // (settled or not, the retry every 1.5 s gets through now)
    r.w.advance(4000);
    CHECK(r.b->state() == LinkState::Ready);
}

// A guest that keeps an OLD epoch and sends APP: the host sends its last SESS again, at most once per 500 ms, and the guest catches up.
void test_sess_resent_and_rate_limited() {
    Room r("resend", false);
    CHECK(r.ready());
    const Endpoint a_addr = r.w.server.at_slot(1)->addr;
    FakeSock* as = r.w.net.socks[ep_key(a_addr)];
    const std::uint32_t old = r.a->epoch();
    // The SESS of the next epoch (guest 2 joins) never reaches guest 1.
    as->deaf = true;
    r.b = RelayLink::join(r.w.deps(r.w.g2), r.w.ticket_for(r.w.g2, 2, 0xA2), r.w.host.tag, r.w.host.hash);
    r.w.add(r.b.get());
    r.w.settle();
    CHECK(r.b->state() == LinkState::Ready && r.h->epoch() > old && r.a->epoch() == old);
    const int first_sess = sess_to(r.w, 1);
    CHECK(first_sess >= 1);
    CHECK(r.h->stats().sess_resent == 0);
    // Two seconds of guest 1 sending under the old epoch (20 packets): the host answers with a SESS at most every 500 ms.
    for (int i = 0; i < 20; i++) {
        r.a->send(0, payload(i, 10));
        r.w.advance(100);
    }
    const std::uint64_t resent = r.h->stats().sess_resent;
    CHECK(resent >= 3 && resent <= 5);
    CHECK(sess_to(r.w, 1) == first_sess + int(resent));
    CHECK(drain(*r.h).empty());  // (nothing of the old epoch was delivered)
    // The network is back: the next old-epoch packet brings the SESS again and the guest catches up.
    as->deaf = false;
    for (int i = 0; i < 10 && r.a->epoch() != r.h->epoch(); i++) {
        r.a->send(0, payload(i, 10));
        r.w.advance(100);
    }
    CHECK(r.a->epoch() == r.h->epoch());
    r.a->send(0, payload(77, 10));
    r.w.settle();
    auto got = drain(*r.h);
    CHECK(!got.empty() && got.back().second == payload(77, 10));
}

void test_restart_persisted_guest_continues() {
    World w("restart");
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    w.settle();
    CHECK(a->state() == LinkState::Ready);
    // 1500 packets: the counter mark moves ahead (0 -> 1024 -> 2048) and is on disk before the packet that needs it.
    std::size_t at_host = 0;
    for (int i = 0; i < 1500; i++) {
        CHECK(a->send(0, payload(i, 20)));
        if (i % 100 == 99) {
            w.settle();
            at_host += drain(*h).size();
        }
    }
    w.settle();
    at_host += drain(*h).size();
    CHECK(at_host == 1500);
    std::uint64_t max_counter = 0;
    std::uint32_t epoch_before = a->epoch();
    for (auto& s : w.server.seen)
        if (s.from == 1 && s.body.size() > 13 && s.body[0] == 3) max_counter = std::max(max_counter, app_counter(s.body));
    CHECK(max_counter == 1500);
    // The marks written: the file holds a mark at least as high as every counter sent.
    {
        Bytes b;
        CHECK(read_file(w.g1.dir / "online_e2e_room1.bin", b, 4096));
        Blob bl;
        bl.bytes = b;
        auto g = GuestE2E::restore(bl, w.g1.id);
        CHECK(g && g->epoch() == epoch_before);
        CHECK(g && g->counter_mark_due(1500) == false && g->counter_mark_due(2048) == false && g->counter_mark_due(2049));
    }
    // "Crash": the game is killed (no leave). The files stay.
    w.drop(a.get());
    a.reset();
    CHECK(fs::exists(w.g1.dir / "online_e2e_room1.bin") && fs::exists(w.g1.dir / "online_relay_room1.bin"));
    // A new process: resume from the files. It re-attaches its slot, asks for a SESS, and the host answers with a newer epoch.
    w.server.kicked.clear();
    auto a2 = RelayLink::resume_join(w.deps(w.g1), w.host.tag, w.host.hash);
    CHECK(a2->state() != LinkState::Failed);
    w.add(a2.get());
    // Before a newer SESS arrives, the restored session is not used for anything: nothing sent, nothing read.
    CHECK(a2->send(0, payload(1)) == false);
    w.settle();
    w.advance(2000);
    CHECK(a2->state() == LinkState::Ready && a2->slot() == 1);
    CHECK(a2->epoch() > epoch_before && a2->epoch() == h->epoch());
    // Every (epoch, counter) the relay ever saw from the guest is unique, and after the restart the epoch is newer.
    CHECK(a2->send(0, payload(77, 20)));
    w.settle();
    std::set<std::pair<std::uint32_t, std::uint64_t>> seen_pairs;
    bool unique = true;
    std::uint64_t first_new_counter = 0;
    for (auto& s : w.server.seen)
        if (s.from == 1 && s.body.size() > 13 && s.body[0] == 3) {
            unique = unique && seen_pairs.insert({app_epoch(s.body), app_counter(s.body)}).second;
            if (app_epoch(s.body) > epoch_before && !first_new_counter) first_new_counter = app_counter(s.body);
        }
    CHECK(unique && first_new_counter == 1);
    CHECK(drain(*h).size() == 1);
    // The host's answer reaches the restarted guest.
    h->send(1, payload(5));
    w.settle();
    auto got = drain(*a2);
    CHECK(got.size() == 1 && got[0].second == payload(5));
}

void test_restart_with_damaged_blob_starts_new_visit() {
    World w("flipped");
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    w.settle();
    for (int i = 0; i < 30; i++) CHECK(a->send(0, payload(i, 20)));
    w.settle();
    Bytes first_keyx;
    for (auto& s : w.server.seen)
        if (s.from == 1 && !s.body.empty() && s.body[0] == 1) first_keyx = s.body;
    CHECK(first_keyx.size() == kKeyxLen);
    const std::uint32_t epoch_before = a->epoch();
    w.drop(a.get());
    a.reset();
    // One flipped byte anywhere in the blob (the X25519 secret, say): the checksum refuses it.
    Bytes blob;
    CHECK(read_file(w.g1.dir / "online_e2e_room1.bin", blob, 4096));
    blob[blob.size() / 2] ^= 0x01;
    CHECK(write_atomic(w.g1.dir / "online_e2e_room1.bin", blob, true));
    auto a2 = RelayLink::resume_join(w.deps(w.g1), w.host.tag, w.host.hash);
    CHECK(a2->state() != LinkState::Failed);
    w.add(a2.get());
    w.settle();
    w.advance(2000);
    CHECK(a2->state() == LinkState::Ready);
    // A NEW visit: a new X25519 key in its KEYX, and a newer epoch from the host.
    Bytes second_keyx;
    for (auto& s : w.server.seen)
        if (s.from == 1 && !s.body.empty() && s.body[0] == 1) second_keyx = s.body;
    CHECK(second_keyx.size() == kKeyxLen && second_keyx != first_keyx);
    CHECK(Bytes(second_keyx.begin() + 33, second_keyx.begin() + 65) != Bytes(first_keyx.begin() + 33, first_keyx.begin() + 65));
    CHECK(a2->epoch() > epoch_before);
    CHECK(a2->send(0, payload(1)));
    w.settle();
    CHECK(drain(*h).size() == 31);

    // Wrong role, truncated and empty files are refused the same way, and a missing credential file is a clean Failed.
    for (int variant = 0; variant < 3; variant++) {
        w.drop(a2.get());
        a2.reset();
        Bytes b;
        CHECK(read_file(w.g1.dir / "online_e2e_room1.bin", b, 4096));
        if (variant == 0) b.resize(b.size() - 1);
        if (variant == 1) b.clear();
        if (variant == 2) b[5] = 2;  // a host blob's role byte
        CHECK(write_atomic(w.g1.dir / "online_e2e_room1.bin", b, true));
        auto a3 = RelayLink::resume_join(w.deps(w.g1), w.host.tag, w.host.hash);
        CHECK(a3->state() != LinkState::Failed);
        w.add(a3.get());
        w.settle();
        w.advance(2000);
        CHECK(a3->state() == LinkState::Ready);
        w.drop(a3.get());
    }
    fs::remove(w.g1.dir / "online_relay_room1.bin");
    auto a4 = RelayLink::resume_join(w.deps(w.g1), w.host.tag, w.host.hash);
    CHECK(a4->state() == LinkState::Failed && !a4->error().empty());
}

void test_host_restart_from_blob() {
    Room r("hostrestart");
    CHECK(r.ready());
    for (int i = 0; i < 50; i++) r.h->send(1, payload(i));
    r.w.settle();
    drain(*r.a);
    const std::uint32_t epoch_before = r.h->epoch();
    // The host's game crashes. The guests keep their relay connections; the relay sees the host's slot replaced when it resumes.
    r.w.drop(r.h.get());
    r.h.reset();
    r.h = RelayLink::resume_host(r.w.deps(r.w.host));
    CHECK(r.h->state() != LinkState::Failed);
    r.w.add(r.h.get());
    r.w.settle();
    r.w.advance(3000);
    CHECK(r.h->state() == LinkState::Ready && r.h->slot() == 0);
    // The restored host continued above its persisted epoch (never reusing one), rekeyed on the resume, and the guests follow.
    CHECK(r.h->epoch() > epoch_before);
    CHECK(r.a->epoch() == r.h->epoch() && r.b->epoch() == r.h->epoch());
    std::set<std::pair<std::uint32_t, std::uint64_t>> pairs;
    bool unique = true;
    r.h->send(1, payload(1));
    r.h->send(2, payload(2));
    r.w.settle();
    for (auto& s : r.w.server.seen)
        if (s.from == 0 && s.to != 0xFF && s.body.size() > 13 && s.body[0] == 3 && s.to == 1)
            unique = unique && pairs.insert({app_epoch(s.body), app_counter(s.body)}).second;
    CHECK(unique);
    CHECK(drain(*r.a).size() == 1 && drain(*r.b).size() == 1);

    // The same host with a LOST blob: a new random key and an epoch above every epoch the guests hold (read from their APP
    // headers in the first moments), then the guests, which key again when the host's PEER comes back, follow.
    r.a->send(0, payload(9));
    r.w.settle();
    drain(*r.h);
    const std::uint32_t guests_epoch = r.a->epoch();
    r.w.drop(r.h.get());
    r.h.reset();
    fs::remove(r.w.host.dir / "online_e2e_room1.bin");
    r.h = RelayLink::resume_host(r.w.deps(r.w.host));
    r.w.add(r.h.get());
    r.w.settle();
    // The guests keep sending during the recovery window (a few packets each).
    for (int i = 0; i < 10; i++) {
        r.a->send(0, payload(i));
        r.b->send(0, payload(i));
        r.w.advance(100);
    }
    r.w.advance(4000);
    CHECK(r.h->state() == LinkState::Ready);
    CHECK(r.h->epoch() > guests_epoch);
    CHECK(r.a->epoch() == r.h->epoch() && r.b->epoch() == r.h->epoch());
    r.h->send(1, payload(100));
    r.w.settle();
    auto got = drain(*r.a);
    CHECK(!got.empty() && got.back().second == payload(100));
}

void test_clean_leave_deletes_files() {
    Room r("leave", false);
    CHECK(r.ready());
    r.a->send(0, payload(1));
    r.w.settle();
    CHECK(fs::exists(r.w.g1.dir / "online_e2e_room1.bin") && fs::exists(r.w.g1.dir / "online_relay_room1.bin"));
    CHECK(fs::exists(r.w.host.dir / "online_e2e_room1.bin"));
    CHECK(r.a->leave());
    r.w.settle();
    r.w.advance(2500);
    CHECK(r.a->state() == LinkState::Closed);
    CHECK(!fs::exists(r.w.g1.dir / "online_e2e_room1.bin") && !fs::exists(r.w.g1.dir / "online_relay_room1.bin"));
    // The host leaving closes the room: GONE(closed) for everyone, files gone.
    CHECK(r.h->leave());
    r.w.settle();
    r.w.advance(2500);
    CHECK(r.h->state() == LinkState::Closed);
    CHECK(!fs::exists(r.w.host.dir / "online_e2e_room1.bin") && !fs::exists(r.w.host.dir / "online_relay_room1.bin"));
    CHECK(!r.h->send(1, payload(1)));
    // A kicked guest and a closed room delete their files as well.
    Room k("leave2");
    CHECK(k.ready());
    k.w.server.close_room();
    k.w.settle();
    k.w.advance(300);
    CHECK(k.a->state() == LinkState::Closed && k.b->state() == LinkState::Closed);
    bool closed6 = false;
    for (auto& e : k.w.ev[k.a.get()]) closed6 = closed6 || (e.kind == Kind::Closed && e.reason == 6);
    CHECK(closed6);
    CHECK(!fs::exists(k.w.g1.dir / "online_e2e_room1.bin"));
}

void test_resolve_and_socket_failures() {
    World w("failures");
    // A resolver that fails: a clean Failed, no socket, and it is asked exactly once.
    int asked = 0;
    LinkDeps d = w.deps(w.g1);
    d.resolve = [&](const std::string&, Endpoint&) {
        asked++;
        return false;
    };
    auto l = RelayLink::join(d, w.ticket_for(w.g1, 1, 0xA1), "Host#0001", w.host.hash);
    CHECK(l->state() == LinkState::Failed && !l->error().empty() && asked == 1);
    l->pump(w.t);
    l->pump(w.t + 100000);
    CHECK(asked == 1 && l->state() == LinkState::Failed);
    CHECK(!l->send(0, Bytes(3, 1)));
    std::uint64_t peer;
    Bytes m;
    CHECK(!l->receive(peer, m));
    // A pre-resolved endpoint is never resolved again.
    asked = 0;
    LinkDeps d2 = w.deps(w.g1);
    d2.resolve = [&](const std::string&, Endpoint&) {
        asked++;
        return false;
    };
    d2.relay_endpoint = w.net.relay;
    auto l2 = RelayLink::join(d2, w.ticket_for(w.g1, 1, 0xA2), "Host#0001", w.host.hash);
    CHECK(l2->state() == LinkState::Connecting && asked == 0);
    // A socket that cannot be opened.
    LinkDeps d3 = w.deps(w.g1);
    d3.open_socket = []() -> std::unique_ptr<UdpSocket> { return nullptr; };
    CHECK(RelayLink::join(d3, w.ticket_for(w.g1, 1, 0xA3), "Host#0001", w.host.hash)->state() == LinkState::Failed);
    // Bad deps: no pins, no clock, a room name that is a path, a host tag that cannot be pinned.
    LinkDeps d4 = w.deps(w.g1);
    d4.pins = nullptr;
    CHECK(RelayLink::join(d4, w.ticket_for(w.g1, 1, 0xA4), "Host#0001", w.host.hash)->state() == LinkState::Failed);
    LinkDeps d5 = w.deps(w.g1);
    d5.server_ms = nullptr;
    CHECK(RelayLink::host(d5, w.ticket_for(w.g1, 1, 0xA5))->state() == LinkState::Failed);
    LinkDeps d6 = w.deps(w.g1, "../evil");
    CHECK(RelayLink::host(d6, w.ticket_for(w.g1, 1, 0xA6))->state() == LinkState::Failed);
    CHECK(RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA7), "no\ttag")->state() == LinkState::Failed);
    // The relay never answers: Unreachable after the 5 HELLO tries (about 7.75 s), reported, state Failed.
    World u("unreachable");
    u.server.mute = true;
    auto g = RelayLink::join(u.deps(u.g1), u.ticket_for(u.g1, 1, 0xA1), "Host#0001", u.host.hash);
    u.add(g.get());
    u.advance(9000);
    CHECK(u.saw(g.get(), Kind::Unreachable) && g->state() == LinkState::Failed);
}

void test_pump_is_bounded() {
    World w("bounded");
    auto g = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), "Host#0001", w.host.hash);
    w.add(g.get());
    FakeSock* s = w.net.socks.begin()->second;
    // 1000 junk datagrams from the relay's address, and 1000 from strangers.
    Endpoint stranger{0x0B000001, 4000};
    for (int i = 0; i < 1000; i++) s->in.emplace_back(w.net.relay, Bytes(100, std::uint8_t(i)));
    const std::uint64_t before = s->recv_calls;
    g->pump(w.t);
    CHECK(s->recv_calls - before <= RelayLink::kMaxReadPerPump);
    CHECK(g->stats().datagrams_in == RelayLink::kMaxReadPerPump);
    for (int i = 0; i < 1000; i++) s->in.emplace_back(stranger, Bytes(100, 1));
    // pump after pump drains the queue, 32 at a time.
    int pumps = 0;
    while (!s->in.empty() && pumps < 100) {
        const std::uint64_t b = s->recv_calls;
        g->pump(w.t);
        CHECK(s->recv_calls - b <= RelayLink::kMaxReadPerPump);
        pumps++;
    }
    CHECK(pumps >= 60 && pumps <= 70);  // ~2000 datagrams in 32s (the first pump above was one of them)
    CHECK(g->stats().foreign_dropped >= 900);
    // Sends per pump: the relay client's outbox is bounded (HELLO retries and nothing else here).
    const std::uint64_t sends = s->sends;
    g->pump(w.t + 10);
    CHECK(s->sends - sends <= RelayClient::kMaxOutbox);
    // A stranger's datagram that looks like a COOKIE does not start anything: only the relay's address counts.
    World x("stranger");
    auto g2 = RelayLink::join(x.deps(x.g1), x.ticket_for(x.g1, 1, 0xA1), "Host#0001", x.host.hash);
    x.add(g2.get());
    g2->pump(x.t);
    FakeRelay fake(1);
    Bytes cookie = fake.cookie_msg();
    FakeSock* s2 = x.net.socks.begin()->second;
    s2->in.emplace_back(stranger, cookie);
    g2->pump(x.t + 10);
    CHECK(g2->stats().foreign_dropped == 1);
    for (const Endpoint& e : s2->sent_to) CHECK(e == x.net.relay);
    for (const auto& e : s2->sent_to) CHECK(e != stranger);
    // A socket error stops the reading for this pump (no spin).
}

void test_liveness_reconnect() {
    // A member that SENDS but hears nothing from the relay for 15 s reconnects.
    Room r("liveness", false);
    CHECK(r.ready());
    r.w.server.mute = true;
    int reconnecting = 0;
    for (int s = 0; s < 20; s++) {
        r.w.advance(1000, 250);
        r.a->send(0, payload(s));
        r.w.collect();
    }
    reconnecting = r.w.count(r.a.get(), Kind::Reconnecting);
    CHECK(reconnecting == 1);
    CHECK(r.a->state() == LinkState::Reconnecting);
    CHECK(r.a->send(0, payload(1)) == false);
    // The relay comes back: the resume schedule re-attaches the member, E2E state is the same visit, sending works again.
    r.w.server.mute = false;
    r.w.advance(20000);
    CHECK(r.a->state() == LinkState::Ready && r.w.saw(r.a.get(), Kind::Resumed));
    r.a->send(0, payload(2));
    r.w.settle();
    CHECK(!drain(*r.h).empty());

    // A healthy relay and a member that sends once a second: never a reconnect in 90 s (the relay answers its KEEPs).
    Room q("liveness2", false);
    CHECK(q.ready());
    for (int s = 0; s < 90; s++) {
        q.w.advance(1000, 250);
        q.a->send(0, payload(s));
        q.w.collect();
    }
    CHECK(q.w.count(q.a.get(), Kind::Reconnecting) == 0 && q.a->state() == LinkState::Ready);
    // The same for a member that sends nothing at all.
    q.w.advance(90000, 500);
    CHECK(q.w.count(q.a.get(), Kind::Reconnecting) == 0 && q.w.count(q.h.get(), Kind::Reconnecting) == 0);
}

void test_relay_restart_resumes() {
    Room r("relayrestart");
    CHECK(r.ready());
    for (int i = 0; i < 20; i++) r.a->send(0, payload(i));
    r.w.settle();
    drain(*r.h);
    const std::uint32_t e1 = r.h->epoch();
    r.w.server.restart();  // GONE(7) to everyone, cookies and connections forgotten; the host must resume first
    r.w.settle();
    r.w.advance(8000);
    CHECK(r.h->state() == LinkState::Ready && r.a->state() == LinkState::Ready && r.b->state() == LinkState::Ready);
    // The host rekeyed after its resume (and each guest re-attach); the guests follow; nobody reuses an epoch.
    CHECK(r.h->epoch() > e1 && r.a->epoch() == r.h->epoch() && r.b->epoch() == r.h->epoch());
    r.a->send(0, payload(1));
    r.h->send(2, payload(2));
    r.w.settle();
    CHECK(drain(*r.h).size() == 1 && drain(*r.b).size() == 1);
    CHECK(r.w.saw(r.a.get(), Kind::Reconnecting) || r.w.saw(r.a.get(), Kind::Resumed));
}

void test_credential_expiry_uses_server_clock() {
    // A credential that expired in SERVER time is not tried: the schedule ends at once (ResumeFailed), whatever any other clock says.
    Room r("expiry", false);
    CHECK(r.ready());
    r.w.server.restart();
    r.w.t += 700'000;  // 11+ minutes later in server time: every credential is past its expiry
    r.w.advance(2000);
    CHECK(r.w.saw(r.a.get(), Kind::ResumeFailed) && r.a->state() == LinkState::Closed);
    CHECK(!fs::exists(r.w.g1.dir / "online_e2e_room1.bin"));
}

void test_report_and_events() {
    Room r("report", false);
    CHECK(r.ready());
    CHECK(r.h->report(1));
    CHECK(!r.h->report(3));
    r.w.collect();
    bool found = false;
    for (auto& e : r.w.ev[r.h.get()]) found = found || (e.kind == Kind::Report && e.slot == 1 && e.tag == "Alice#0002");
    CHECK(found);
    // Pins that were reset at load surface once; the link never prints keys or tags anywhere else.
    World w("pinsreset");
    {
        FILE* f = std::fopen((w.host.dir / "pins.json").string().c_str(), "wb");
        std::fputs("garbage\n", f);
        std::fclose(f);
    }
    w.host.pins = std::make_unique<Pins>(w.host.dir);
    CHECK(w.host.pins->was_reset());
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    w.collect();
    CHECK(w.count(h.get(), Kind::PinsReset) == 1);
}


// The persistence order, seen from the wire: at the moment a datagram leaves, the file already holds what it needs.
//   APP packet   -> the file's epoch is the packet's epoch and its counter mark is at least the packet's counter;
//   SESS         -> (host) the file's epoch is at least the SESS's epoch.
void test_persist_before_send() {
    Room r("order", false);
    CHECK(r.ready());
    struct Watch {
        fs::path file;
        int apps = 0, sess = 0, bad = 0;
    };
    Watch wh{r.w.host.dir / "online_e2e_room1.bin"}, wg{r.w.g1.dir / "online_e2e_room1.bin"};
    auto hook = [&](Watch& w) {
        return [&w](const Bytes& d) {
            if (d.size() < 28 || d[1] != 0x06) return;
            const Bytes body(d.begin() + 27, d.end() - 16);
            if (body.empty() || (body[0] != 2 && body[0] != 3)) return;
            Bytes f;
            if (!read_file(w.file, f, 4096) || f.size() < 51) {
                w.bad++;
                return;
            }
            const std::uint32_t file_epoch = std::uint32_t(f[6]) << 24 | std::uint32_t(f[7]) << 16 | std::uint32_t(f[8]) << 8 | f[9];
            const std::uint64_t mark = get_u64(&f[43]);
            if (body[0] == 3) {
                w.apps++;
                if (file_epoch != app_epoch(body) || mark < app_counter(body)) w.bad++;
            } else {
                w.sess++;
                if (file_epoch < app_epoch(body)) w.bad++;
            }
        };
    };
    FakeSock* hs = r.w.net.socks[ep_key(Endpoint{0x0A000100, 5000})];
    FakeSock* gs = r.w.net.socks[ep_key(Endpoint{0x0A000101, 5000})];
    CHECK(hs && gs);
    hs->on_send = hook(wh);
    gs->on_send = hook(wg);
    // Enough traffic to cross two marks each way, and a rekey in the middle (a second guest joins) and another at the end (it leaves).
    for (int i = 0; i < 1300; i++) {
        r.h->send(1, payload(i, 10));
        r.a->send(0, payload(i, 10));
        if (i % 100 == 99) {
            r.w.settle();
            drain(*r.h);
            drain(*r.a);
        }
        if (i == 600) {
            r.b = RelayLink::join(r.w.deps(r.w.g2), r.w.ticket_for(r.w.g2, 2, 0xA2), r.w.host.tag, r.w.host.hash);
            r.w.add(r.b.get());
        }
    }
    r.w.settle();
    r.b->leave();
    r.w.settle();
    r.w.advance(1000);
    r.h->send(1, payload(1, 10));
    r.w.settle();
    CHECK(wh.apps >= 1000 && wg.apps >= 1000 && wh.sess >= 3);
    CHECK(wh.bad == 0 && wg.bad == 0);
    CHECK(drain(*r.a).size() >= 1);
}

void test_restored_guest_ignores_old_epoch_traffic() {
    World w("restoredapp");
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    w.settle();
    for (int i = 0; i < 5; i++) CHECK(h->send(1, payload(i, 10)));
    w.settle();
    drain(*a);
    Bytes old_app;  // authentic under the key the guest will restore
    for (auto& s : w.server.seen)
        if (s.from == 0 && s.to == 1 && !s.body.empty() && s.body[0] == 3) old_app = s.body;
    CHECK(!old_app.empty());
    w.drop(a.get());
    a.reset();
    w.drop(h.get());  // the host does not run: nobody answers the KEYX yet
    auto a2 = RelayLink::resume_join(w.deps(w.g1), w.host.tag, w.host.hash);
    w.add(a2.get());
    w.settle();
    CHECK(a2->state() == LinkState::Keying);
    w.server.inject_deliver(1, 0, old_app);  // the relay (or anyone with its key) replays an old packet
    w.settle();
    CHECK(drain(*a2).empty() && a2->stats().app_in == 0);
    // The host comes back: a newer SESS, and from then on APP is read.
    w.add(h.get());
    w.advance(3000);
    CHECK(a2->state() == LinkState::Ready);
    w.server.inject_deliver(1, 0, old_app);
    w.settle();
    CHECK(drain(*a2).empty());  // an old epoch is still dropped
    CHECK(h->send(1, payload(9, 10)));
    w.settle();
    CHECK(drain(*a2).size() == 1);
}

void test_need_rejoin_and_kicked_closes() {
    // A guest whose host never answers the KEYX: after ~10 s NeedRejoin, the link closes and the files are gone.
    World w("needrejoin");
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    w.settle();
    CHECK(a->state() == LinkState::Ready);
    w.drop(h.get());
    auto b = RelayLink::join(w.deps(w.g2), w.ticket_for(w.g2, 2, 0xA2), w.host.tag, w.host.hash);
    w.add(b.get());
    w.advance(9000);
    CHECK(b->state() == LinkState::Keying && !w.saw(b.get(), Kind::NeedRejoin));
    CHECK(fs::exists(w.g2.dir / "online_e2e_room1.bin"));
    w.advance(2500);
    CHECK(w.saw(b.get(), Kind::NeedRejoin) && b->state() == LinkState::Closed);
    CHECK(!fs::exists(w.g2.dir / "online_e2e_room1.bin") && !fs::exists(w.g2.dir / "online_relay_room1.bin"));
    // Kicked for real (GONE reaches the guest): Closed with reason 3 and no files.
    w.add(h.get());
    w.advance(500);
    CHECK(h->kick(1));
    w.advance(500);
    CHECK(a->state() == LinkState::Closed);
    bool kicked = false;
    for (auto& e : w.ev[a.get()]) kicked = kicked || (e.kind == Kind::Closed && e.reason == 3);
    CHECK(kicked && !fs::exists(w.g1.dir / "online_e2e_room1.bin"));
    CHECK(!a->send(0, payload(1)));
}

void test_disk_trouble_is_reported_not_fatal() {
    // The E2E file cannot be written: nothing crashes, NO SESS leaves while the write fails (the epoch must be on disk before any
    // guest holds it), the trouble is reported once, and everything goes out once the folder is back.
    World w("disk");
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    fs::remove_all(w.host.dir);
    {
        FILE* f = std::fopen(w.host.dir.string().c_str(), "wb");  // a FILE where the folder was: nothing can be written there
        std::fputs("x", f);
        std::fclose(f);
    }
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    w.settle();
    w.advance(3000);  // (the guest asks again every 1.5 s: still nothing may leave)
    CHECK(sess_to(w, 1) == 0);
    CHECK(a->state() == LinkState::Keying && !h->members().empty() && !h->members()[0].keyed);
    CHECK(w.saw(h.get(), Kind::PinsError) && w.saw(h.get(), Kind::PersistFailed));
    CHECK(w.count(h.get(), Kind::PersistFailed) == 1);  // once per episode
    // The pin is held in memory all the same.
    CHECK(w.host.pins->pinned("Alice#0002"));
    CHECK(!h->send(1, payload(1, 10)));  // no session for it yet
    // The retries do not hammer the disk: no write succeeded and the epoch is unchanged.
    CHECK(h->stats().e2e_writes == 0);
    // ... and the FAILED attempts show it: about one per kPersistRetryMs over the ~3 s, not one per pump (a pump every 100 ms).
    CHECK(h->stats().e2e_failures >= 2 && h->stats().e2e_failures <= 6);
    fs::remove(w.host.dir);
    fs::create_directories(w.host.dir);
    w.advance(2000);  // (the held SESS is retried every kPersistRetryMs)
    CHECK(sess_to(w, 1) >= 1);
    CHECK(a->state() == LinkState::Ready && a->epoch() == h->epoch());
    CHECK(h->stats().e2e_writes >= 1);
    CHECK(h->send(1, payload(1, 10)));
    w.settle();
    CHECK(drain(*a).size() == 1);
    // A second failure after the recovery is reported again, and the next epoch waits as well: a rekey (guest 2 joins) while the
    // folder is broken holds back every SESS, the old key keeps working for guest 1 in the meantime.
    const std::uint32_t before = h->epoch();
    fs::remove_all(w.host.dir);
    {
        FILE* f = std::fopen(w.host.dir.string().c_str(), "wb");
        std::fputs("x", f);
        std::fclose(f);
    }
    auto b = RelayLink::join(w.deps(w.g2), w.ticket_for(w.g2, 2, 0xA2), w.host.tag, w.host.hash);
    w.add(b.get());
    w.advance(3000);
    CHECK(sess_to(w, 2) == 0 && b->state() == LinkState::Keying);
    CHECK(a->epoch() < h->epoch() && a->epoch() == before);  // guest 1 got nothing of the new epoch either
    CHECK(w.count(h.get(), Kind::PersistFailed) == 2);
    fs::remove(w.host.dir);
    fs::create_directories(w.host.dir);
    w.advance(3000);
    CHECK(sess_to(w, 2) >= 1 && b->state() == LinkState::Ready && a->epoch() == h->epoch() && b->epoch() == h->epoch());
}

void test_drain_event() {
    Room r("drain", false);
    CHECK(r.ready());
    r.w.server.drain_all(20);
    r.w.settle();
    int drains = 0;
    for (auto& e : r.w.ev[r.a.get()])
        if (e.kind == Kind::Drain) {
            drains++;
            CHECK(e.value == 20);
        }
    CHECK(drains == 1 && r.a->state() == LinkState::Ready);
}

void test_system_sockets() {
    Endpoint e;
    CHECK(parse_endpoint_literal("127.0.0.1:4000", e) && e.ip == 0x7F000001 && e.port == 4000);
    CHECK(parse_endpoint_literal("10.1.2.3:65535", e) && e.ip == 0x0A010203 && e.port == 65535);
    for (const char* bad : {"", "127.0.0.1", "127.0.0.1:", "127.0.0.1:0", "127.0.0.1:65536", "127.0.0.1:12x", ":80", "1.2.3:80", "256.0.0.1:80",
                            "1.2.3.4.5:80", "relay.example.org:80", "127.0.0.1:-1", " 127.0.0.1:80"})
        CHECK(!parse_endpoint_literal(bad, e));
    // The system resolver answers a literal without any lookup and refuses malformed input (no DNS is asked in this test).
    Resolver res = system_resolver();
    CHECK(res("127.0.0.1:4000", e) && e.port == 4000);
    CHECK(!res("", e) && !res("nocolon", e) && !res("host:", e) && !res("host:99999", e) && !res(":80", e));
    // Two real non-blocking UDP sockets on the loopback: nothing waiting is 0 at once, a datagram arrives from the sender's port.
    SocketFactory f = system_socket_factory();
    auto a = f(), b = f();
    CHECK(a && b);
    if (!a || !b) return;
    std::uint8_t buf[2000];
    Endpoint from;
    CHECK(a->recv_from(buf, sizeof buf, from) == UdpSocket::kRecvNothing);
    const Endpoint to{0x7F000001, b->local().port};
    CHECK(to.port != 0);
    const std::uint8_t msg[5] = {1, 2, 3, 4, 5};
    CHECK(a->send_to(to, msg, 5));
    int n = UdpSocket::kRecvNothing;
    for (int i = 0; i < 100 && n == UdpSocket::kRecvNothing; i++) {
        n = b->recv_from(buf, sizeof buf, from);
        if (n == UdpSocket::kRecvNothing) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(n == 5 && std::memcmp(buf, msg, 5) == 0 && from.ip == 0x7F000001 && from.port == a->local().port);
    CHECK(b->recv_from(buf, sizeof buf, from) == UdpSocket::kRecvNothing);
    // An empty datagram is 0, not "nothing": the read burst goes on past it.
    CHECK(a->send_to(to, msg, 0));
    CHECK(a->send_to(to, msg, 5));
    int first = UdpSocket::kRecvNothing;
    for (int i = 0; i < 100 && first == UdpSocket::kRecvNothing; i++) {
        first = b->recv_from(buf, sizeof buf, from);
        if (first == UdpSocket::kRecvNothing) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(first == 0);
    CHECK(b->recv_from(buf, sizeof buf, from) == 5);
}

void test_session_over_the_carrier() {
    // The netplay core over the links: the guest joins, gets the start data (a 5000-byte save in fragments of the biggest size the
    // Session makes) and then 120 frames of pads, all through the E2E carrier. (The blocking Session::host/join cannot run two
    // sides on one thread, so the two cores are stepped by hand the way Session's pump does it.)
    Room r("session", false);
    CHECK(r.ready());
    netplay::Start start;
    start.require = "x";
    start.save = Bytes(5000, 7);
    netplay::Host host("game", start);
    host.name_seats();
    netplay::Client client("game");
    netplay::Session::Carrier ch = r.h->carrier(), cg = r.a->carrier();
    std::uint64_t now = 1;
    std::size_t biggest = 0;
    auto step = [&]() {
        now += 5;
        r.w.t += 5;
        for (auto& [peer, d] : host.flush(now)) {
            biggest = std::max(biggest, d.size());
            ch.send(peer, d);
        }
        for (const Bytes& d : client.flush(now)) {
            biggest = std::max(biggest, d.size());
            cg.send(0, d);
        }
        r.w.server.run();
        std::uint64_t peer;
        Bytes d;
        while (ch.receive(peer, d)) host.receive(peer, d.data(), d.size(), now);
        while (cg.receive(peer, d)) client.receive(d.data(), d.size(), now);
    };
    for (int i = 0; i < 400 && !(client.start() && host.guests() >= 1); i++) step();
    CHECK(client.start() != nullptr && client.start()->save == start.save && host.guests() == 1);
    client.ready();
    for (int i = 0; i < 400 && !host.all_ready(); i++) step();
    CHECK(host.all_ready());
    host.begin();
    int played = 0;
    for (int f = 0; f < 120; f++) {
        netplay::Pad pad;
        pad.held = std::uint32_t(f);
        client.input(pad);
        for (int i = 0; i < 200 && !host.can_advance(); i++) step();
        netplay::Pad gp;
        CHECK(host.pad(1, gp));
        netplay::Frame fr;
        fr.number = std::uint64_t(f + 1);
        fr.input = gp;
        host.send(fr);
        netplay::Frame got;
        bool have = false;
        for (int i = 0; i < 200 && !have; i++) {
            step();
            have = client.take(got);
        }
        if (have && got.number == fr.number) played++;
        client.played(fr.number);
    }
    CHECK(played == 120);
    CHECK(biggest <= netplay::kMaxDatagram);
    // The relay never saw a body bigger than the 1157 the wire allows.
    for (auto& s : r.w.server.seen) CHECK(s.body.size() <= kMaxBody);
}

}  // namespace

// ---- the fix round: host key authentication, held SESS, leaves, bursts, limits ---------------------------------------------------

// A relay (or a hostile host) that puts another key in slot 0 than the one the guest was told to expect: the guest sends no KEYX to it
// and takes nothing from it. Without a pin the expectation is the hash the caller got from the service; with a pin it is the pin.
void test_relay_cannot_swap_the_host_key() {
    auto keyx_to_host = [](World& w) {
        int n = 0;
        for (auto& s : w.server.seen)
            if (s.from == 1 && s.to == 0 && !s.body.empty() && s.body[0] == 1) n++;
        return n;
    };
    // (1) no pin: the caller's hash. Slot 0 is held by another key (g2 plays the hostile host).
    {
        World w("swap_nopin");
        auto evil = RelayLink::host(w.deps(w.g2), w.ticket_for(w.g2, 0, 0xA0));
        w.add(evil.get());
        w.settle();
        auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
        w.add(a.get());
        w.advance(4000);  // (several KEYX retries would have happened)
        CHECK(a->state() == LinkState::Keying);
        CHECK(keyx_to_host(w) == 0);
        CHECK(w.saw(a.get(), Kind::PinRefused));
        CHECK(!w.g1.pins->pinned("Host#0001") && w.g1.pins->size() == 0);
        CHECK(!a->send(0, payload(1)) && a->epoch() == 0);
        // A SESS forged for it (from slot 0, whatever it holds) is not taken either.
        Bytes junk(kSessLen, 0x55);
        junk[0] = 2;
        w.server.inject_deliver(1, 0, junk);
        w.advance(200);
        CHECK(a->state() == LinkState::Keying && !a->send(0, payload(2)));
        for (auto& m : a->members()) CHECK(!(m.slot == 0 && (m.keyed || !m.blocked)));
    }
    // (2) a pin for the host's tag, no hash from the caller: the same.
    {
        World w("swap_pin");
        CHECK(w.g1.pins->check("Host#0001", w.host.id.pub) == Pins::PinResult::New);
        auto evil = RelayLink::host(w.deps(w.g2), w.ticket_for(w.g2, 0, 0xA0));
        w.add(evil.get());
        w.settle();
        auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag);
        w.add(a.get());
        w.advance(4000);
        CHECK(a->state() == LinkState::Keying && keyx_to_host(w) == 0);
        CHECK(w.saw(a.get(), Kind::PinChanged) && !w.saw(a.get(), Kind::PinRefused));
        CHECK(w.count(a.get(), Kind::PinChanged) == 1);  // once, not on every retry
        CHECK(*w.g1.pins->pinned("Host#0001") == w.host.id.pub);
        CHECK(a->epoch() == 0);
    }
    // (3) the matching hash (no pin yet): it proceeds, and the key is pinned only when its SESS was accepted.
    {
        World w("swap_match");
        auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
        w.add(h.get());
        w.settle();
        auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
        CHECK(a->state() == LinkState::Connecting);
        CHECK(!w.g1.pins->pinned("Host#0001"));
        w.add(a.get());
        w.settle();
        CHECK(a->state() == LinkState::Ready && keyx_to_host(w) >= 1 && !w.saw(a.get(), Kind::PinRefused));
        CHECK(*w.g1.pins->pinned("Host#0001") == w.host.id.pub);
    }
    // (4) only the pin (a host met before) is enough ...
    {
        World w("swap_pinonly");
        CHECK(w.g1.pins->check("Host#0001", w.host.id.pub) == Pins::PinResult::New);
        auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
        w.add(h.get());
        w.settle();
        auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag);
        w.add(a.get());
        w.settle();
        CHECK(a->state() == LinkState::Ready);
    }
    // (5) ... and with neither a pin nor a hash from the service there is no safe first contact: Failed, nothing is sent.
    {
        World w("swap_none");
        auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
        w.add(h.get());
        w.settle();
        auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag);
        CHECK(a->state() == LinkState::Failed && !a->error().empty());
        w.add(a.get());
        w.advance(2000);
        CHECK(w.server.conns.size() == 1 && keyx_to_host(w) == 0);
        // resume_join without a pin or hash must fail for THAT reason, not because there is nothing to resume: give it a credential
        // file (the one a joined guest left behind, copied to a player that never pinned the host).
        auto g = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
        w.add(g.get());
        w.settle();
        CHECK(g->state() == LinkState::Ready);
        w.drop(g.get());
        g.reset();  // (a crash: the files stay)
        CHECK(fs::exists(w.g1.dir / "online_relay_room1.bin"));
        fs::copy_file(w.g1.dir / "online_relay_room1.bin", w.g2.dir / "online_relay_room1.bin");
        CHECK(!w.g2.pins->pinned("Host#0001"));
        auto b = RelayLink::resume_join(w.deps(w.g2), w.host.tag);
        CHECK(b->state() == LinkState::Failed);
        CHECK(b->error().find("not known") != std::string::npos);  // the host's key, not "nothing to resume"
        // The same file with the hash from the service is a real resume.
        auto c = RelayLink::resume_join(w.deps(w.g2), w.host.tag, w.host.hash);
        CHECK(c->state() != LinkState::Failed);
    }
}

// An epoch made with no guest to tell (the last guest left) is still written: the host's file must hold the newest epoch.
void test_rekey_without_guests_is_persisted() {
    Room r("rekeynone", false);
    CHECK(r.ready());
    r.h->send(1, payload(1));
    r.w.settle();
    auto epoch_on_disk = [&]() -> std::int64_t {
        Bytes b;
        if (!read_file(r.w.host.dir / "online_e2e_room1.bin", b, 4096)) return -1;
        Blob bl;
        bl.bytes = b;
        auto e = HostE2E::restore(bl, r.w.host.id);
        return e ? std::int64_t(e->epoch()) : -2;
    };
    const std::uint32_t before = r.h->epoch();
    CHECK(epoch_on_disk() == std::int64_t(before));
    CHECK(r.a->leave());
    r.w.advance(1000);
    CHECK(r.h->epoch() == before + 1);                       // rekeyed without the guest that left (nobody is left)
    CHECK(r.h->members().empty());
    CHECK(epoch_on_disk() == std::int64_t(r.h->epoch()));    // ... and the new epoch was written although no SESS had to leave
    // A write that fails is retried (and reported once) until the epoch is on disk.
    World& w = r.w;
    auto b = RelayLink::join(w.deps(w.g2), w.ticket_for(w.g2, 2, 0xA2), w.host.tag, w.host.hash);
    w.add(b.get());
    w.advance(1500);
    CHECK(b->state() == LinkState::Ready);
    const std::uint32_t e2 = r.h->epoch();
    fs::remove(w.host.dir / "online_e2e_room1.bin");
    fs::create_directories(w.host.dir / "online_e2e_room1.bin" / "x");  // a folder where the file goes: the write cannot replace it
    CHECK(b->leave());
    w.advance(800);
    CHECK(r.h->epoch() == e2 + 1);
    CHECK(w.count(r.h.get(), Kind::PersistFailed) >= 1);
    fs::remove_all(w.host.dir / "online_e2e_room1.bin");
    w.advance(2500);
    CHECK(epoch_on_disk() == std::int64_t(r.h->epoch()));
}

// A SESS held back by a failed E2E write never reaches a member that was kicked or blocked meanwhile. The rekey that would replace
// the held set waits here (a resumed host waits for the roster of the guests it remembers), so only the guard itself can stop it.
// mode 0: the relay announces ANOTHER key under guest 1's slot (a conflict); mode 1: the host kicks guest 1 and the relay's PEER(kicked)
// does not arrive.
void held_sess_skips_blocked(int mode) {
    Room r(mode == 0 ? "heldconflict" : "heldkick");
    CHECK(r.ready());
    r.w.drop(r.h.get());
    r.h.reset();
    r.w.server.park_peers = true;  // the PEERs of both guests wait (guest 1 first, then guest 2: the order of the relay's table)
    r.h = RelayLink::resume_host(r.w.deps(r.w.host));
    r.w.add(r.h.get());
    r.w.advance(300);
    CHECK(r.h->state() == LinkState::Ready && r.h->members().empty());
    CHECK(r.w.server.parked.size() == 2);
    // The disk breaks. Only guest 1's PEER arrives: its KEYX (the guest keys again when the host's PEER comes back) makes a new
    // epoch whose SESS must wait for the file.
    fs::remove_all(r.w.host.dir);
    {
        FILE* f = std::fopen(r.w.host.dir.string().c_str(), "wb");
        std::fputs("x", f);
        std::fclose(f);
    }
    const auto first = r.w.server.parked.front();
    r.w.server.parked.erase(r.w.server.parked.begin());
    r.w.server.to(first.first, first.second);
    r.w.advance(200);
    CHECK(r.w.count(r.h.get(), Kind::PersistFailed) == 1);
    CHECK(!r.h->members().empty() && !r.h->members()[0].keyed);
    const int sess1_before = sess_to(r.w, 1);
    if (mode == 0) {
        Conn* hc = r.w.server.at_slot(0);
        CHECK(hc != nullptr);
        r.w.server.to(hc->addr, hc->fr->peer(1, 1, key_hash_of(ed25519_from_seed(filled<32>(0x14)).pub)));
    } else {
        r.w.server.suppress_peer_on_kick = true;
        CHECK(r.h->kick(1));
    }
    r.w.advance(100);
    fs::remove(r.w.host.dir);
    fs::create_directories(r.w.host.dir);
    r.w.advance(1000);  // (the held SESS is retried once the file can be written; the roster wait of 1.5 s is not over yet)
    CHECK(r.h->stats().e2e_writes >= 1);
    CHECK(sess_to(r.w, 1) == sess1_before);  // nothing was sent to the blocked member
    for (const auto& m : r.h->members())
        if (m.slot == 1) CHECK(!m.keyed && m.blocked);
}

void test_held_sess_skips_a_blocked_member() {
    held_sess_skips_blocked(0);
    held_sess_skips_blocked(1);
}

// CannotRekey comes again and again once the epochs are used up: the queue must stay bounded WITHOUT losing Closed or the events
// of other kinds (a repeat takes the place of the oldest CannotRekey).
void test_cannot_rekey_repeats_do_not_crowd_out_closed() {
    World w("cannotrekey");
    ScriptRng rng(42);
    Clock clock;
    HostE2E h0(w.host.id, 0xFFFFFFFEu, rng);
    GuestE2E g(w.g1.id, rng, clock);
    CHECK(!h0.on_keyx(g.keyx(), 1, w.g1.hash, std::nullopt).empty());  // the last epoch, with guest 1 registered
    Blob b = h0.save();
    CHECK(write_atomic(w.host.dir / "online_e2e_room1.bin", b.bytes, true));
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    for (int i = 0; i < 20; i++) {  // (no w.settle(): it would take the events this test wants to see in the queue)
        w.t += 5;
        h->pump(w.t);
        w.server.run();
        h->pump(w.t);
    }
    Conn* hc = w.server.at_slot(0);
    CHECK(hc != nullptr && h->state() == LinkState::Ready);
    for (int i = 0; i < 400; i++) {  // the relay announces guest 1 again and again (a flapping connection): a rekey wanted each time
        w.server.to(hc->addr, hc->fr->peer(1, 1, w.g1.hash));
        h->pump(w.t + std::uint64_t(i) * 10);
    }
    w.server.close_room();
    h->pump(w.t + 5000);
    const auto ev = h->take_events();
    CHECK(ev.size() <= RelayLink::kMaxEvents);
    CHECK(h->state() == LinkState::Closed);
    CHECK(!ev.empty() && ev.back().kind == Kind::Closed);
    int cannot = 0;
    bool ready = false, joined = false;
    for (const auto& e : ev) {
        cannot += e.kind == Kind::CannotRekey;
        ready = ready || e.kind == Kind::Ready;
        joined = joined || e.kind == Kind::MemberJoined;
    }
    CHECK(cannot >= 100);                 // the newest ones are there
    CHECK(ready && joined);               // ... and the oldest CannotRekey made room, not the other events
}

// A wrong hash from the service for the host (the answer was about another key): the real host is refused, nothing is sent to it.
void test_wrong_expected_host_hash() {
    World w("wronghash");
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.g2.hash);
    w.add(a.get());
    w.advance(4000);
    CHECK(a->state() != LinkState::Ready && a->epoch() == 0);
    CHECK(w.saw(a.get(), Kind::PinRefused));
    for (auto& s : w.server.seen) CHECK(!(s.from == 1 && s.to == 0 && !s.body.empty() && s.body[0] == 1));  // no KEYX to the host
    CHECK(!w.g1.pins->pinned("Host#0001"));
    // The right hash for the same host works (a new link: the expectation is fixed for the life of one).
    w.drop(a.get());
    a.reset();
    a = RelayLink::join(w.deps(w.g1, "room1b"), w.ticket_for(w.g1, 1, 0xA4), w.host.tag, w.host.hash);
    w.add(a.get());
    w.advance(3000);
    CHECK(a->state() == LinkState::Ready);
}

// A LEAVE is one UDP datagram and the link is destroyed right after: a lost one must not leave the member behind.
void test_leave_survives_loss() {
    World w("leave_lost");
    auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    w.settle();
    CHECK(a->state() == LinkState::Ready);
    w.server.lose_leaves = 2;
    a->leave();
    w.settle();
    CHECK(w.server.leaves == 1 && !w.server.at_slot(1));
}

// LEAVE is SENT (not just queued) on the paths that close the link by themselves.
void test_leave_is_sent_before_closing() {
    // A guest the relay welcomes into slot 0 (a ticket for the host's slot): LEAVE, then Failed.
    {
        World w("leave_badslot");
        auto g = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 0, 0xA1), w.host.tag, w.host.hash);
        w.add(g.get());
        w.advance(1000);
        CHECK(g->state() == LinkState::Failed);
        CHECK(w.server.leaves == 1 && w.server.conns.empty());
    }
    // NeedRejoin after ~10 s without a SESS.
    {
        World w("leave_rejoin");
        auto h = RelayLink::host(w.deps(w.host), w.ticket_for(w.host, 0, 0xA0));
        w.add(h.get());
        w.settle();
        w.drop(h.get());  // the host stops answering
        auto b = RelayLink::join(w.deps(w.g2), w.ticket_for(w.g2, 2, 0xA2), w.host.tag, w.host.hash);
        w.add(b.get());
        w.advance(9000);
        CHECK(w.server.leaves == 0 && b->state() == LinkState::Keying);
        w.advance(2500);
        CHECK(w.saw(b.get(), Kind::NeedRejoin) && b->state() == LinkState::Closed);
        CHECK(w.server.leaves == 1 && !w.server.at_slot(2));
    }
}

// An empty datagram is not the end of the read burst.
void test_empty_datagram_does_not_end_the_burst() {
    World w("empty");
    auto g = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(g.get());
    FakeSock* s = w.net.socks.begin()->second;
    for (int i = 0; i < 5; i++) s->in.emplace_back(w.net.relay, Bytes());
    for (int i = 0; i < 3; i++) s->in.emplace_back(w.net.relay, Bytes(100, std::uint8_t(i + 1)));
    g->pump(w.t);
    CHECK(s->in.empty());  // all eight were read in one pump
    CHECK(g->stats().datagrams_in == 3 && g->state() == LinkState::Connecting);
}

// The queue of events is capped, but what ends the visit always gets through.
void test_terminal_events_pass_the_cap() {
    Room r("evcap", false);
    CHECK(r.ready());
    r.w.collect();
    const Key32 carol = key_hash_of(ed25519_from_seed(filled<32>(0x14)).pub);
    Conn* hc = r.w.server.at_slot(0);
    CHECK(hc != nullptr);
    for (int i = 0; i < 200; i++) {  // 400 events (joined, left) without anybody taking them
        r.w.server.to(hc->addr, hc->fr->peer(3, 1, carol));
        r.h->pump(r.w.t);
        r.w.server.to(hc->addr, hc->fr->peer(3, 2, carol));
        r.h->pump(r.w.t);
    }
    r.w.server.close_room();
    r.h->pump(r.w.t);
    const auto ev = r.h->take_events();
    CHECK(ev.size() <= RelayLink::kMaxEvents);
    CHECK(!ev.empty() && ev.back().kind == Kind::Closed && r.h->state() == LinkState::Closed);
}

// A rekey after a resume waits for the roster of the guests it remembers; a roster that never comes ends the wait.
void test_rekey_after_resume_waits_for_the_roster() {
    {
        Room r("rosterwait");
        CHECK(r.ready());
        r.h->send(1, payload(1));
        r.w.settle();
        drain(*r.a);
        const std::uint32_t before = r.h->epoch();
        r.w.drop(r.h.get());
        r.h.reset();
        r.w.server.park_peers = true;  // WELCOME arrives, the PEERs of the two guests do not (yet)
        r.h = RelayLink::resume_host(r.w.deps(r.w.host));
        r.w.add(r.h.get());
        r.w.advance(800);
        CHECK(r.h->state() == LinkState::Ready && r.h->members().empty());
        CHECK(r.h->epoch() == before);  // no new epoch with an empty roster (it would have left both guests out)
        const int sess_before = sess_to(r.w, 1) + sess_to(r.w, 2);
        r.w.server.park_peers = false;
        r.w.server.release_parked();
        r.w.advance(500);
        // ONE rekey for the whole resume (it waited for the roster: both guests got its SESS), plus one epoch per guest KEYX that
        // arrived with the roster (a KEYX always starts an epoch): before + 3, not one rekey per PEER.
        CHECK(r.h->epoch() == before + 3);
        CHECK(sess_to(r.w, 1) > 0 && sess_to(r.w, 2) > 0 && sess_to(r.w, 1) + sess_to(r.w, 2) >= sess_before + 2);  // both guests got one
        r.w.advance(1500);
        CHECK(r.h->epoch() == before + 3);  // and no further one once the guests keyed again
        CHECK(r.a->epoch() == r.h->epoch() && r.b->epoch() == r.h->epoch());
        CHECK(r.h->send(1, payload(2)) && r.h->send(2, payload(3)));
        r.w.settle();
        CHECK(drain(*r.a).size() == 1 && drain(*r.b).size() == 1);
    }
    {  // the roster never arrives: after the deadline the epoch changes anyway (nobody is left in it)
        Room r("rosterdeadline");
        CHECK(r.ready());
        const std::uint32_t before = r.h->epoch();
        r.w.drop(r.h.get());
        r.h.reset();
        r.w.server.park_peers = true;
        r.h = RelayLink::resume_host(r.w.deps(r.w.host));
        r.w.add(r.h.get());
        r.w.advance(1000);
        CHECK(r.h->epoch() == before);
        r.w.advance(1500);
        CHECK(r.h->epoch() == before + 1);
        r.w.advance(3000);
        CHECK(r.h->epoch() == before + 1);
    }
}

// Sends that fail (a full buffer, EMSGSIZE) are lost datagrams, nothing more: the link carries on and recovers.
void test_failed_sends_are_lost_datagrams() {
    Room r("failsend");
    CHECK(r.ready());
    FakeSock* hs = r.w.net.socks[ep_key(r.w.server.at_slot(0)->addr)];
    FakeSock* as = r.w.net.socks[ep_key(r.w.server.at_slot(1)->addr)];
    hs->fail_send = as->fail_send = true;
    for (int i = 0; i < 10; i++) {
        r.h->send(1, payload(i, 20));
        r.a->send(0, payload(i, 20));
        r.w.advance(50);
    }
    CHECK(r.h->state() == LinkState::Ready && r.a->state() == LinkState::Ready);
    CHECK(drain(*r.h).empty() && drain(*r.a).empty());
    hs->fail_send = as->fail_send = false;
    CHECK(r.h->send(1, payload(100, 20)) && r.a->send(0, payload(101, 20)));
    r.w.settle();
    auto ga = drain(*r.a), gh = drain(*r.h);
    CHECK(ga.size() == 1 && ga[0].second == payload(100, 20) && gh.size() == 1 && gh[0].second == payload(101, 20));
    // A joiner whose first datagrams fail gets there on the HELLO retries.
    r.b = RelayLink::join(r.w.deps(r.w.g2), r.w.ticket_for(r.w.g2, 2, 0xA2), r.w.host.tag, r.w.host.hash);
    r.w.add(r.b.get());
    FakeSock* bs = r.w.net.socks.rbegin()->second;
    bs->fail_send = true;
    r.w.advance(1000);
    CHECK(r.b->state() == LinkState::Connecting);
    bs->fail_send = false;
    r.w.advance(4000);
    CHECK(r.b->state() == LinkState::Ready);
}

// A datagram from a stranger's address does not feed the handshake: its COOKIE produces no JOIN; the relay's own does.
void test_stranger_cookie_gets_no_join() {
    World x("strangercookie");
    auto g = RelayLink::join(x.deps(x.g1), x.ticket_for(x.g1, 1, 0xA1), x.host.tag, x.host.hash);
    x.add(g.get());
    g->pump(x.t);
    FakeSock* s = x.net.socks.begin()->second;
    int joins = 0;
    s->on_send = [&](const Bytes& d) { joins += d.size() == 248 && d[1] == 3; };
    // (the relay's own answer to the HELLO is never delivered; a stranger sends the cookie instead)
    FakeRelay fake(1);
    const Bytes cookie = fake.cookie_msg();
    const Endpoint stranger{0x0B000001, 4000};
    s->in.emplace_back(stranger, cookie);
    g->pump(x.t + 10);
    CHECK(g->stats().foreign_dropped == 1 && joins == 0);
    // The same datagram from the relay's address is taken and the JOIN follows (the check can fail).
    s->in.emplace_back(x.net.relay, cookie);
    g->pump(x.t + 20);
    CHECK(joins == 1);
}

// A slot that is used again: nothing sealed for the member that left reaches (or opens at) the one that took its place.
void test_slot_reuse_and_app_from_an_empty_slot() {
    Room r("slotreuse");
    CHECK(r.ready());
    for (int i = 0; i < 5; i++) r.h->send(2, payload(i, 30));
    r.w.settle();
    drain(*r.b);
    std::vector<Bytes> old_for_slot2;
    for (auto& s : r.w.server.seen)
        if (s.from == 0 && s.to == 2 && !s.body.empty() && s.body[0] == 3) old_for_slot2.push_back(s.body);
    CHECK(old_for_slot2.size() == 5);
    // Guest 2 leaves for good; a third player takes slot 2.
    CHECK(r.b->leave());
    r.w.settle();
    r.w.drop(r.b.get());
    Player carol(r.w.root, "g3", "Carol#0004", 0x14);
    r.w.tags[carol.hash] = carol.tag;
    auto c = RelayLink::join(r.w.deps(carol), r.w.ticket_for(carol, 2, 0xA3), r.w.host.tag, r.w.host.hash);
    r.w.add(c.get());
    r.w.settle();
    CHECK(c->state() == LinkState::Ready && c->slot() == 2 && c->epoch() == r.h->epoch());
    // What was sealed for the old member is replayed at the new one: nothing is delivered.
    const auto app_in = c->stats().app_in;
    for (const Bytes& body : old_for_slot2) r.w.server.inject_deliver(2, 0, body);
    r.w.settle();
    CHECK(drain(*c).empty() && c->stats().app_in == app_in && c->stats().app_bad >= 1);
    // The host does not take the old member's key for the new one either: a message of the new guest opens, the old guest's cannot.
    CHECK(r.h->send(2, payload(50, 30)));
    r.w.settle();
    auto got = drain(*c);
    CHECK(got.size() == 1 && got[0].second == payload(50, 30));
    // APP "from" a slot nobody holds (3): ignored by the host, no delivery, no resend, no event.
    r.a->send(0, payload(9, 10));
    r.w.settle();
    Bytes app;
    for (auto& s : r.w.server.seen)
        if (s.from == 1 && s.to == 0 && !s.body.empty() && s.body[0] == 3) app = s.body;
    CHECK(!app.empty());
    drain(*r.h);
    const auto host_in = r.h->stats().app_in;
    const auto resent = r.h->stats().sess_resent;
    r.w.server.inject_deliver(0, 3, app);
    r.w.server.inject_deliver(0, 3, Bytes(40, 3));
    r.w.settle();
    CHECK(drain(*r.h).empty() && r.h->stats().app_in == host_in && r.h->stats().sess_resent == resent);
    CHECK(r.h->state() == LinkState::Ready);
}

// The seat behind a guest slot is reset (LinkDeps::seat_reset) when it becomes somebody else's: a definitive leave, or a
// new visit in the slot. A guest that only idled out, or was replaced by its own resumed connection, keeps it.
void test_seat_reset() {
    World w("seatreset");
    std::vector<int> resets;
    LinkDeps hd = w.deps(w.host);
    hd.seat_reset = [&](std::uint8_t slot) { resets.push_back(slot); };
    auto h = RelayLink::host(std::move(hd), w.ticket_for(w.host, 0, 0xA0));
    w.add(h.get());
    w.settle();
    auto a = RelayLink::join(w.deps(w.g1), w.ticket_for(w.g1, 1, 0xA1), w.host.tag, w.host.hash);
    w.add(a.get());
    w.settle();
    CHECK(a->state() == LinkState::Ready);
    CHECK(resets == std::vector<int>{1});  // (the slot's first visit)
    resets.clear();
    // What waits for the Session from the old visit goes with it.
    a->send(0, payload(1, 20));
    w.settle();
    CHECK(a->leave());
    w.settle();
    w.drop(a.get());
    CHECK(!resets.empty() && resets.front() == 1);
    CHECK(drain(*h).empty());
    resets.clear();
    auto b = RelayLink::join(w.deps(w.g2), w.ticket_for(w.g2, 1, 0xA2), w.host.tag, w.host.hash);
    w.add(b.get());
    w.settle();
    CHECK(b->state() == LinkState::Ready && resets == std::vector<int>{1});
    resets.clear();
    // idle (4) and replaced (5) keep the seat; so does the same visit keying again.
    for (std::uint8_t event : {std::uint8_t(5), std::uint8_t(4)}) {
        b->send(0, payload(2, 20));
        w.settle();
        w.server.peer(0, 1, event, w.g2.hash);
        w.settle();
        CHECK(resets.empty());
        w.server.peer(0, 1, 1, w.g2.hash);
        w.settle();
        w.advance(2000);
        CHECK(resets.empty());
    }
    CHECK(h->transfer() == true);
    CHECK(b->transfer() == false);
}

// Old visits' files go from the data folder; live ones and everything else stay.
void test_sweep_link_files() {
    Room r("sweep", false);
    CHECK(r.ready());
    const fs::path d = r.w.g1.dir;
    CHECK(fs::exists(d / "online_relay_room1.bin") && fs::exists(d / "online_e2e_room1.bin"));
    const auto touch = [&](const char* name, bool old) {
        { std::ofstream(d / name, std::ios::binary) << "x"; }
        if (old) fs::last_write_time(d / name, fs::file_time_type::clock::now() - std::chrono::hours(1));
    };
    touch("online_e2e_orphan.bin", true);
    touch("online_e2e_fresh.bin", false);
    touch("online_relay_junk.bin", true);
    touch("online_e2e_room1.bin.tmp99_1", true);
    touch("pins.json.tmp99_2", true);
    touch("online_key.bin.tmp99_3", true);
    touch("online_relay_new.bin.tmp99_4", false);
    touch("online_key.bin", true);
    touch("settings.ini.tmp", true);
    touch("game.sav", true);
    sweep_link_files(d, r.w.t);  // the credential of room1 is still good
    CHECK(fs::exists(d / "online_relay_room1.bin") && fs::exists(d / "online_e2e_room1.bin"));
    CHECK(!fs::exists(d / "online_e2e_orphan.bin") && !fs::exists(d / "online_relay_junk.bin"));
    CHECK(!fs::exists(d / "online_e2e_room1.bin.tmp99_1") && !fs::exists(d / "pins.json.tmp99_2") && !fs::exists(d / "online_key.bin.tmp99_3"));
    for (const char* kept : {"online_e2e_fresh.bin", "online_relay_new.bin.tmp99_4", "online_key.bin", "settings.ini.tmp", "game.sav"})
        CHECK(fs::exists(d / kept));
    sweep_link_files(d, r.w.t + 24 * 3600 * 1000);  // long expired: both files of the room go, fresh or not
    CHECK(!fs::exists(d / "online_relay_room1.bin") && !fs::exists(d / "online_e2e_room1.bin"));
}

int main() {
    if (!crypto_init()) {
        std::fprintf(stderr, "crypto_init failed\n");
        return 1;
    }
    test_handshake_and_keying();
    test_exchange_500();
    test_oversize_and_closed_send();
    test_kick();
    test_pin_changed_blocks_sess();
    test_pin_refused_unknown_full_invalid();
    test_tag_learned_after_the_peer();
    test_late_tag_with_a_changed_key_still_warns();
    test_duplicate_slot_and_own_slot_in_peer();
    test_keyx_rate_limit();
    test_sess_for_all_and_host_blob_persisted();
    test_lost_sess_is_resent_and_keyx_retried();
    test_sess_resent_and_rate_limited();
    test_restart_persisted_guest_continues();
    test_restart_with_damaged_blob_starts_new_visit();
    test_host_restart_from_blob();
    test_clean_leave_deletes_files();
    test_resolve_and_socket_failures();
    test_pump_is_bounded();
    test_liveness_reconnect();
    test_relay_restart_resumes();
    test_credential_expiry_uses_server_clock();
    test_report_and_events();
    test_persist_before_send();
    test_restored_guest_ignores_old_epoch_traffic();
    test_need_rejoin_and_kicked_closes();
    test_disk_trouble_is_reported_not_fatal();
    test_drain_event();
    test_system_sockets();
    test_session_over_the_carrier();
    test_relay_cannot_swap_the_host_key();
    test_rekey_without_guests_is_persisted();
    test_held_sess_skips_a_blocked_member();
    test_cannot_rekey_repeats_do_not_crowd_out_closed();
    test_wrong_expected_host_hash();
    test_leave_is_sent_before_closing();
    test_leave_survives_loss();
    test_empty_datagram_does_not_end_the_burst();
    test_terminal_events_pass_the_cap();
    test_rekey_after_resume_waits_for_the_roster();
    test_failed_sends_are_lost_datagrams();
    test_stranger_cookie_gets_no_join();
    test_slot_reuse_and_app_from_an_empty_slot();
    test_seat_reset();
    test_sweep_link_files();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("test_online_link: all passed\n");
    return 0;
}
