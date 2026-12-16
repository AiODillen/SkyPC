// Online client relay session (game/src/skyonline/relay_client.cpp, wire doc sections 3, 4, 5): the handshake against a scripted fake
// relay built from wire.hpp and its own copy of the key schedule, exact timers on a fake clock, the sealed checks (length, MAC,
// replay window), COOKIE/REFUSED as hints, early PEERs, KEEP and the unanswered-KEEP reconnect, the resume schedule and its
// jitter, REBIND, host operations, counters, bounded memory and a fuzz of 20k hostile datagrams.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "skyonline/crypto.hpp"
#include "skyonline/env.hpp"
#include "skyonline/relay_client.hpp"
#include "online_fake_relay.hpp"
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
using namespace skyonline::relay_event;

namespace {

constexpr std::uint64_t T0 = 1'800'000'000'000ull;

using namespace skyonline_fake;


template <class T>
std::vector<T> events_of(const std::vector<RelayEvent>& v) {
    std::vector<T> o;
    for (const auto& e : v)
        if (const T* p = std::get_if<T>(&e)) o.push_back(*p);
    return o;
}

int count_type(const std::vector<Bytes>& v, int type) {
    int n = 0;
    for (const auto& d : v)
        if (d.size() >= 2 && d[1] == type) n++;
    return n;
}
const Bytes* find_type(const std::vector<Bytes>& v, int type) {
    for (const auto& d : v)
        if (d.size() >= 2 && d[1] == type) return &d;
    return nullptr;
}

Ed25519Keys test_identity() { return ed25519_from_seed(filled<32>(0x07)); }

struct Rig {
    ScriptRng rng{1};
    Ed25519Keys id = test_identity();
    RelayClient c;
    FakeRelay r;
    std::uint64_t now = T0;
    std::vector<Bytes> sent;        // every datagram the client sent
    std::vector<RelayEvent> ev;     // events not yet looked at
    Id16 ticket = filled<16>(0x22);

    explicit Rig(std::uint8_t slot = 1, RelayClient::Options o = RelayClient::Options()) : c(test_identity(), &rng, o), r(slot) {}

    void drain_events() {
        while (auto e = c.next_event()) ev.push_back(*e);
    }
    std::vector<Bytes> poll() {
        auto o = c.poll(now);
        sent.insert(sent.end(), o.begin(), o.end());
        drain_events();
        return o;
    }
    void rx(const Bytes& d) {
        c.receive(d.data(), d.size(), now);
        drain_events();
    }
    void adv(std::uint64_t ms) { now += ms; }
    template <class T>
    std::vector<T> take() {
        auto o = events_of<T>(ev);
        ev.clear();
        return o;
    }
    template <class T>
    size_t count() const {
        return events_of<T>(ev).size();
    }

    // HELLO, COOKIE, JOIN, (relay checks it), WELCOME.
    bool join_through(bool welcome = true) {
        c.connect(ticket, now);
        auto o = poll();
        if (count_type(o, 1) != 1) return false;
        rx(r.cookie_msg());
        o = poll();
        const Bytes* j = find_type(o, 3);
        if (!j || !r.on_join(*j, &ticket)) return false;
        if (welcome) {
            rx(r.welcome());
            ev.clear();
            if (!c.connected()) return false;
            // The KEEP that leaves with the first poll after WELCOME (it takes counter 1; the relay would answer it with the
            // CREDENTIAL, tests that want one send it themselves).
            const auto k = poll();
            Up u;
            return k.size() == 1 && r.accept_up(k[0], &u) && u.type == 8 && u.counter == 1;
        }
        return true;
    }
    // A connected member that holds a credential (the relay sent one at once).
    bool connected_with_credential(std::uint64_t expiry = T0 + 600'000, std::uint8_t tag = 0x77) {
        if (!join_through()) return false;
        rx(r.credential(make_cred(r.slot, expiry, tag)));
        ev.clear();
        return true;
    }
    // The resume handshake after the client sent HELLO: COOKIE (a fresh one), RESUME checked, WELCOME. Returns the RESUME.
    Bytes resume_through(const Credential& cred, std::uint8_t cookie_tag, bool welcome = true) {
        r.cookie = filled<16>(cookie_tag);
        rx(r.cookie_msg());
        auto o = poll();
        const Bytes* d = find_type(o, 0x12);
        if (!d) return {};
        if (!r.on_resume(*d, cred)) return {};
        if (welcome) {
            rx(r.welcome());
        }
        return *d;
    }
};

// ---------------------------------------------------------------------------------------------------------------------------

void test_handshake() {
    Rig g;
    g.c.connect(g.ticket, g.now);
    CHECK(!g.c.connected() && !g.c.finished());
    auto o = g.poll();
    CHECK(o.size() == 1 && o[0] == hello());
    g.rx(g.r.cookie_msg());
    o = g.poll();
    CHECK(o.size() == 1 && o[0].size() == 248);
    CHECK(g.r.on_join(o[0], &g.ticket));
    g.rx(g.r.welcome());
    CHECK(g.c.connected());
    auto w = g.take<Welcome>();
    CHECK(w.size() == 1 && w[0].slot == 1 && !w[0].resumed);
    CHECK(g.c.slot() == 1);

    // Member messages are MAC'd under the up key the relay derived on its own, counters from 1: the first is the KEEP that leaves
    // right after the WELCOME.
    Up u;
    o = g.poll();
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.type == 8 && u.counter == 1);
    CHECK(g.c.send(0, {1, 2, 3}));
    o = g.poll();
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u));
    CHECK(u.type == 6 && u.counter == 2 && u.to == 0 && u.body == Bytes({1, 2, 3}) && u.len == 46);
    // A sealed message of the relay under the down key is understood.
    g.rx(g.r.deliver(0, {9, 9}));
    auto d = g.take<Deliver>();
    CHECK(d.size() == 1 && d[0].from_slot == 0 && d[0].body == Bytes({9, 9}));
    // The ticket was single use and is not kept: a second connect is a new session.
    CHECK(g.c.counter_used() == 2);
}

void test_welcome_forged_then_timeout() {
    // A WELCOME with a flipped MAC is ignored; the 2 s timer then gives NeedNewTicket and the JOIN is not repeated.
    Rig g;
    CHECK(g.join_through(false));
    Bytes w = g.r.welcome();
    Bytes bad = w;
    bad.back() ^= 1;
    g.rx(bad);
    CHECK(!g.c.connected() && g.ev.empty());
    Bytes bad2 = w;
    bad2[30] ^= 0x10;  // the relay's ephemeral key: other keys, so the MAC cannot match
    g.rx(bad2);
    CHECK(!g.c.connected() && g.ev.empty());
    g.adv(1999);
    CHECK(g.poll().empty() && g.ev.empty());
    g.adv(1);
    CHECK(g.poll().empty());
    CHECK(g.ev.size() == 1 && g.count<NeedNewTicket>() == 1);
    CHECK(g.c.finished());
    // The genuine WELCOME that comes too late changes nothing.
    g.rx(w);
    CHECK(!g.c.connected());
    g.adv(60000);
    CHECK(g.poll().empty());

    // A forged WELCOME does not stop a genuine one that follows inside the 2 s.
    Rig h;
    CHECK(h.join_through(false));
    Bytes f = h.r.welcome();
    f.back() ^= 1;
    h.rx(f);
    h.adv(1500);
    h.poll();
    h.rx(h.r.welcome());
    CHECK(h.c.connected() && h.count<Welcome>() == 1);
}

void test_refused_on_join() {
    Rig g;
    CHECK(g.join_through(false));
    g.rx(FakeRelay::refused());
    CHECK(g.count<NeedNewTicket>() == 1 && g.c.finished());
    // Another COOKIE does not make it send the JOIN again.
    g.rx(g.r.cookie_msg());
    CHECK(g.poll().empty());
    // A new ticket is a new JOIN: other ticket, other ephemeral key.
    const Bytes first_join = *find_type(g.sent, 3);
    Id16 t2 = filled<16>(0x23);
    g.ev.clear();
    g.c.connect(t2, g.now);
    auto o = g.poll();
    CHECK(count_type(o, 1) == 1);
    g.rx(g.r.cookie_msg());
    o = g.poll();
    const Bytes* j2 = find_type(o, 3);
    CHECK(j2 && g.r.on_join(*j2, &t2));
    CHECK(*j2 != first_join);
    CHECK(!std::equal(j2->begin() + 66, j2->begin() + 98, first_join.begin() + 66));  // fresh ephemeral key per connect
}

void test_join_never_twice() {
    Rig g;
    g.c.connect(g.ticket, g.now);
    g.poll();
    g.rx(g.r.cookie_msg());
    auto o = g.poll();
    CHECK(count_type(o, 3) == 1);
    // The same COOKIE again (a second HELLO was answered too), and another one: no second JOIN.
    for (int i = 0; i < 5; i++) {
        g.rx(g.r.cookie_msg());
        auto more = g.poll();
        CHECK(count_type(more, 3) == 0);
    }
    int joins = 0;
    for (std::uint64_t t = 0; t < 70000; t += 50) {
        g.adv(50);
        joins += count_type(g.poll(), 3);
        if (t % 1000 == 0) g.rx(g.r.cookie_msg());
    }
    CHECK(joins == 0);
    CHECK(count_type(g.sent, 3) == 1);
}

void test_early_peers() {
    Rig g;
    CHECK(g.join_through(false));
    Key32 h1 = filled<32>(0xA1), h2 = filled<32>(0xA2), h3 = filled<32>(0xA3);
    g.rx(g.r.peer(2, 1, h1));
    Bytes forged = g.r.peer(3, 1, h2);
    forged[20] ^= 1;
    g.rx(forged);
    g.rx(g.r.peer(3, 1, h3));
    g.rx(g.r.deliver(0, {1}));  // not a PEER: not kept
    CHECK(g.ev.empty());
    g.rx(g.r.welcome());
    CHECK(g.c.connected());
    // WELCOME first, then the PEERs that came early, in order; the forged one is gone.
    CHECK(g.ev.size() == 3);
    CHECK(std::holds_alternative<Welcome>(g.ev[0]));
    const auto* p1 = std::get_if<Peer>(&g.ev[1]);
    const auto* p2 = std::get_if<Peer>(&g.ev[2]);
    CHECK(p1 && p1->slot == 2 && p1->event == 1 && p1->key_hash == h1);
    CHECK(p2 && p2->slot == 3 && p2->key_hash == h3);

    // A hostile relay cannot make the client keep an unbounded number of them: at most kMaxEarlyPeers survive.
    Rig k;
    CHECK(k.join_through(false));
    for (int i = 0; i < 300; i++) k.rx(k.r.peer(2, 1, filled<32>(std::uint8_t(i))));
    k.rx(k.r.welcome());
    CHECK(k.count<Peer>() == RelayClient::kMaxEarlyPeers);
    // PEERs that came before the WELCOME of an attempt that failed are not carried into the next one.
    Rig m;
    CHECK(m.join_through(false));
    m.rx(m.r.peer(2, 1, h1));
    m.adv(2000);
    m.poll();
    CHECK(m.count<NeedNewTicket>() == 1);
    m.ev.clear();
    CHECK(m.join_through(false));  // new connect, same fake relay (new keys, relay counter restarts)
    m.rx(m.r.welcome());
    CHECK(m.count<Peer>() == 0 && m.count<Welcome>() == 1);
}

void test_deliver_replay_and_length() {
    Rig g;
    CHECK(g.join_through());
    const Bytes d1 = g.r.deliver(0, {1, 2});
    g.rx(d1);
    CHECK(g.count<Deliver>() == 1);
    g.ev.clear();
    g.rx(d1);  // replay (same relay counter)
    CHECK(g.ev.empty());
    // A reordered older counter inside the window is taken once; the same again is not.
    const Bytes d3 = g.r.deliver(0, {3});  // counter 2
    const Bytes d4 = g.r.deliver(0, {4});  // counter 3
    g.rx(d4);
    g.rx(d3);
    CHECK(g.count<Deliver>() == 2);
    g.ev.clear();
    g.rx(d3);
    g.rx(d4);
    CHECK(g.ev.empty());
    // Counter 0 and a counter at or above 2^40 are never accepted (even with a valid MAC).
    g.rx(g.r.sealed_at(0x07, 0, FakeRelay::f_deliver(0, 1, {1})));
    g.rx(g.r.sealed_at(0x07, kMaxCounter, FakeRelay::f_deliver(0, 1, {1})));
    g.rx(g.r.sealed_at(0x07, kMaxCounter + 5, FakeRelay::f_deliver(0, 1, {1})));
    CHECK(g.ev.empty());
    // A counter more than 2^20 ahead is refused; one that far below the top is refused.
    g.rx(g.r.sealed_at(0x07, 3 + (1u << 20) + 1, FakeRelay::f_deliver(0, 1, {1})));
    CHECK(g.ev.empty());
    g.rx(g.r.sealed_at(0x07, 3 + (1u << 20), FakeRelay::f_deliver(0, 1, {1})));
    CHECK(g.count<Deliver>() == 1);
    g.ev.clear();
    g.rx(g.r.sealed_at(0x07, 5, FakeRelay::f_deliver(0, 1, {1})));  // 1023+ below the top: dropped
    CHECK(g.ev.empty());

    // Wrong length: one byte short or long (valid MAC for the odd length too), the biggest body is fine.
    Rig h;
    CHECK(h.join_through());
    // 35 + n bytes: the biggest datagram is 1200, so n = 1165 is the most the relay can send.
    h.rx(h.r.sealed(0x07, FakeRelay::f_deliver(0, 1, Bytes(1165, 7))));
    CHECK(h.count<Deliver>() == 1 && events_of<Deliver>(h.ev)[0].body.size() == 1165);
    h.ev.clear();
    h.rx(h.r.sealed(0x07, FakeRelay::f_deliver(0, 1, Bytes(1166, 7))));  // 1201 bytes: over the datagram limit
    CHECK(h.ev.empty());
    h.rx(h.r.sealed(0x07, Bytes(8, 0)));  // too short to hold a sender counter: 34 bytes
    CHECK(h.ev.empty());
    h.rx(h.r.sealed(0x07, FakeRelay::f_deliver(0, 1, {})));  // 35 bytes: an empty body is allowed
    CHECK(h.count<Deliver>() == 1);
}

void test_forged_gone() {
    Rig g;
    CHECK(g.join_through());
    Bytes gone = g.r.gone(6);
    Bytes bad = gone;
    bad.back() ^= 0x80;
    g.rx(bad);
    CHECK(g.ev.empty() && g.c.connected());
    // MAC under another key.
    Keys other;
    other.down = filled<32>(9);
    Bytes m = {1, 0x0E};
    put_u64(m, 77);
    m.push_back(6);
    const Bytes tag = mac16_of(other.down, m);
    m.insert(m.end(), tag.begin(), tag.end());
    g.rx(m);
    CHECK(g.ev.empty() && g.c.connected());
    // A genuine GONE ends it, the same one again is a replay.
    g.rx(gone);
    auto e = g.take<Gone>();
    CHECK(e.size() == 1 && e[0].reason == 6 && g.c.finished() && !g.c.connected());
    g.rx(gone);
    CHECK(g.ev.empty());
    g.adv(120000);
    CHECK(g.poll().empty());  // nothing more is sent: no KEEP, no resume
    CHECK(!g.c.send(0, {1}));
}

void test_gone_reasons() {
    for (int reason : {0, 1, 2, 3, 4, 5, 6, 8, 9, 100, 255}) {
        Rig g;
        CHECK(g.connected_with_credential());
        g.rx(g.r.gone(std::uint8_t(reason)));
        auto e = g.take<Gone>();
        CHECK(e.size() == 1 && e[0].reason == reason);
        CHECK(g.c.finished());
        g.adv(1000);
        CHECK(g.poll().empty());  // no resume for any reason but 7
    }
}

void test_cookie_refused_never_end() {
    Rig g;
    CHECK(g.connected_with_credential());
    // COOKIE and REFUSED, valid shapes or not, change nothing of a live session.
    for (int i = 0; i < 20; i++) {
        g.rx(g.r.cookie_msg());
        g.rx(FakeRelay::refused());
        g.adv(100);
        auto o = g.poll();
        CHECK(o.empty());
    }
    CHECK(g.ev.empty() && g.c.connected());
    g.rx(g.r.deliver(0, {5}));
    CHECK(g.count<Deliver>() == 1);
    // REFUSED while a RESUME waits for its WELCOME is retried (not an end), see test_resume_refused_until_expiry.
}

void test_hello_timing() {
    Rig g;
    g.c.connect(g.ticket, g.now);
    const std::uint64_t at[] = {0, 250, 750, 1750, 3750};
    std::vector<std::uint64_t> hello_at;
    for (std::uint64_t t = 0; t < 7750; t++) {
        g.now = T0 + t;
        auto o = g.poll();
        for (const auto& d : o)
            if (d == hello()) hello_at.push_back(t);
        CHECK(o.size() <= 1);
        CHECK(g.ev.empty());  // nothing before the end
    }
    CHECK(hello_at == std::vector<std::uint64_t>(at, at + 5));
    CHECK(!g.c.finished());
    g.now = T0 + 7750;
    CHECK(g.poll().empty());
    CHECK(g.ev.size() == 1 && g.count<Unreachable>() == 1);
    CHECK(g.c.finished());
    g.adv(100000);
    CHECK(g.poll().empty());
    // After Unreachable a new connect works.
    g.ev.clear();
    CHECK(g.join_through());
}

void test_keep() {
    Rig g;
    CHECK(g.join_through());
    // Nothing for 9999 ms; KEEP at 10 s.
    g.adv(9999);
    CHECK(g.poll().empty());
    g.adv(1);
    auto o = g.poll();
    Up u;
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.type == 8 && u.counter == 2 && u.len == 42);  // (1 was the one after WELCOME)
    // A KEEP_ACK resets the unanswered count; the next KEEP is 10 s after the last message we sent.
    g.rx(g.r.keep_ack());
    g.adv(9999);
    CHECK(g.poll().empty());
    g.adv(1);
    o = g.poll();
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.type == 8 && u.counter == 3);

    // Data sent within the 10 s keeps KEEP away: the 10 s count from the last message sent.
    Rig h;
    CHECK(h.join_through());
    h.adv(5000);
    CHECK(h.c.send(0, {1}));
    CHECK(h.poll().size() == 1);
    h.rx(h.r.keep_ack());  // (heard from the relay, so the 10 s of hearing nothing do not apply: that rule has its own test)
    h.adv(5000);  // 10 s after the WELCOME, 5 s after the data
    CHECK(h.poll().empty());
    h.adv(4999);
    CHECK(h.poll().empty());
    h.adv(1);
    o = h.poll();
    CHECK(o.size() == 1 && h.r.accept_up(o[0], &u) && u.type == 8 && u.counter == 3);
    // Received traffic does not count as "sent": a DELIVER every second still gets a KEEP at 10 s of our silence.
    Rig k;
    CHECK(k.join_through());
    int keeps = 0;
    for (int s = 1; s <= 10; s++) {
        k.adv(1000);
        k.rx(k.r.deliver(0, {1}));
        keeps += count_type(k.poll(), 8);
    }
    CHECK(keeps == 1);
}

void test_keep_unanswered_reconnect() {
    Rig g;
    CHECK(g.connected_with_credential());
    const Credential cred = make_cred(1, T0 + 600'000);
    // KEEPs at 10, 20 and 30 s, none answered.
    std::vector<std::uint64_t> keep_at;
    std::uint64_t hello_at = 0;
    for (std::uint64_t t = 1; t <= 32000; t++) {
        g.now = T0 + t;
        auto o = g.poll();
        for (const auto& d : o) {
            if (d[1] == 8) keep_at.push_back(t);
            if (d == hello() && !hello_at) hello_at = t;
        }
        if (t < 32000) CHECK(g.ev.empty());
    }
    CHECK(keep_at == std::vector<std::uint64_t>({10000, 20000, 30000}));
    // 2 s after the third unanswered KEEP: Reconnecting and a new HELLO, no fourth KEEP.
    CHECK(hello_at == 32000);
    CHECK(g.count<Reconnecting>() == 1);
    g.ev.clear();
    // The relay answers with a fresh cookie: RESUME equals the wire builder's output, with a fresh ephemeral key.
    Bytes rd = g.resume_through(cred, 0x12, false);
    CHECK(rd.size() == 551);
    Key32 eph;
    std::copy(rd.begin() + 98, rd.begin() + 130, eph.begin());
    CHECK(rd == resume(g.r.cookie, cred.bytes48, g.id, eph, cred.roster100, kicked_list({})));
    Key32 join_eph;
    {
        const Bytes* j = find_type(g.sent, 3);
        CHECK(j != nullptr);
        std::copy(j->begin() + 66, j->begin() + 98, join_eph.begin());
    }
    CHECK(eph != join_eph);
    // A new connection (new conn id and keys), counters from 1 again.
    g.r.conn = filled<16>(0x66);
    g.r.derive();
    g.rx(g.r.welcome());
    auto w = g.take<Welcome>();
    CHECK(w.size() == 1 && w[0].resumed && g.c.connected());
    Up u;
    auto o = g.poll();  // the KEEP after the WELCOME, counter 1
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.counter == 1 && u.type == 8);
    CHECK(g.c.send(0, {4}));
    o = g.poll();
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.counter == 2 && u.type == 6);
    CHECK(g.c.counter_used() == 2);

    // One answer in time keeps it alive: the count restarts.
    Rig h;
    CHECK(h.connected_with_credential());
    for (std::uint64_t t = 1; t <= 29999; t++) {
        h.now = T0 + t;
        h.poll();
        if (t == 10100 || t == 20100) h.rx(h.r.keep_ack());
    }
    h.now = T0 + 30000;
    h.poll();  // third KEEP, second ack came before it: only one outstanding
    h.now = T0 + 33000;
    CHECK(count_type(h.poll(), 1) == 0);
    CHECK(h.count<Reconnecting>() == 0 && h.c.connected());

    // No credential (the relay never sent one): the client cannot resume and says so.
    Rig k;
    CHECK(k.join_through());
    for (std::uint64_t t = 1; t <= 32000; t++) {
        k.now = T0 + t;
        k.poll();
    }
    CHECK(k.count<ResumeFailed>() == 1 && k.c.finished());
    CHECK(k.count<Reconnecting>() == 0);  // nothing to resume with: no pretence of reconnecting
}

void test_drain_then_restart_resume() {
    Rig g;
    CHECK(g.connected_with_credential());
    g.rx(g.r.drain(20));
    auto d = g.take<Drain>();
    CHECK(d.size() == 1 && d[0].seconds == 20);
    CHECK(g.c.connected());
    g.adv(500);
    CHECK(g.poll().empty());
    // A newer credential at the drain.
    const Credential newer = make_cred(1, T0 + 700'000, 0x78);
    g.rx(g.r.credential(newer));
    CHECK(g.count<CredentialUpdated>() == 1);
    g.ev.clear();
    g.rx(g.r.gone(7));
    auto gn = g.take<Gone>();
    CHECK(gn.size() == 1 && gn[0].reason == 7);
    CHECK(!g.c.connected() && !g.c.finished());
    // The resume schedule starts at once: HELLO, then RESUME with the newest credential.
    auto o = g.poll();
    CHECK(count_type(o, 1) == 1);
    Bytes rd = g.resume_through(newer, 0x13, false);
    CHECK(rd.size() == 551);
    Key32 eph;
    std::copy(rd.begin() + 98, rd.begin() + 130, eph.begin());
    CHECK(rd == resume(g.r.cookie, newer.bytes48, g.id, eph, newer.roster100, kicked_list({})));
    g.rx(g.r.welcome());
    auto w = g.take<Welcome>();
    CHECK(w.size() == 1 && w[0].resumed && w[0].slot == 1 && g.c.connected());
    // The PEER(joined) announcements of a resume come after the Welcome and are passed on.
    g.rx(g.r.peer(0, 1, filled<32>(1)));
    CHECK(g.count<Peer>() == 1);
    // Messages of the old connection (old keys) are dead.
}

void test_resume_schedule() {
    // Exact schedule with the jitter fixed at 100 %: HELLO tries (7.75 s) then 0.5, 1, 2, 4, 8, 15, 15, 15 s. With a relay that
    // never answers HELLO every attempt is the full HELLO series; the waits come after each failed one.
    Rig g;
    g.rng.fix = true;
    const Credential cred = make_cred(1, T0 + 3'600'000);
    g.c.resume(cred, {}, g.now);
    std::vector<std::uint64_t> hellos;
    std::uint64_t failed_at = 0;
    for (std::uint64_t t = 0; t < 140000; t++) {
        g.now = T0 + t;
        for (const auto& d : g.poll())
            if (d == hello()) hellos.push_back(t);
        if (!failed_at && g.count<ResumeFailed>()) failed_at = t;
    }
    // 9 attempts of 5 HELLOs; the next attempt starts after the previous series (7750 ms) plus its wait.
    const std::uint64_t waits[] = {500, 1000, 2000, 4000, 8000, 15000, 15000, 15000};
    std::vector<std::uint64_t> expect;
    std::uint64_t start = 0;
    for (int a = 0; a < 9; a++) {
        for (std::uint64_t o : {0, 250, 750, 1750, 3750}) expect.push_back(start + o);
        if (a < 8) start += 7750 + waits[a];
    }
    CHECK(hellos == expect);
    CHECK(g.count<ResumeFailed>() == 1 && g.c.finished());
    CHECK(failed_at == start + 7750);
}

void test_resume_refused_until_expiry() {
    // REFUSED on every RESUME: retried on the schedule until the credential expires, then nothing more is sent.
    Rig g;
    g.rng.fix = true;
    const std::uint64_t expiry = T0 + 20000;
    const Credential cred = make_cred(1, expiry);
    g.c.resume(cred, {}, g.now);
    std::vector<std::uint64_t> resumes;
    std::uint64_t last_hello = 0, failed_at = 0;
    for (std::uint64_t t = 0; t < 120000; t++) {
        g.now = T0 + t;
        auto o = g.poll();
        for (const auto& d : o) {
            if (d == hello()) {
                last_hello = t;
                g.r.cookie = filled<16>(std::uint8_t(0x30 + resumes.size()));
                g.rx(g.r.cookie_msg());
                for (const auto& d2 : g.poll()) {
                    if (d2[1] == 0x12) {
                        resumes.push_back(t);
                        g.rx(FakeRelay::refused());
                    }
                }
            }
        }
        if (!failed_at && g.count<ResumeFailed>()) failed_at = t;
    }
    // Attempts at 0, 0.5, 1.5, 3.5, 7.5, 15.5 s; the next would be at 30.5 s, past the expiry at 20 s.
    CHECK(resumes == std::vector<std::uint64_t>({0, 500, 1500, 3500, 7500, 15500}));
    CHECK(last_hello == 15500);
    CHECK(failed_at == 20000);
    CHECK(g.c.finished());

    // The full schedule against a far expiry: 9 RESUMEs (the first plus 8 retries), then it gives up.
    Rig h;
    h.rng.fix = true;
    h.c.resume(make_cred(1, T0 + 3'600'000), {}, h.now);
    int attempts = 0;
    std::uint64_t t = 0, last = 0;
    for (; t < 200000 && !h.count<ResumeFailed>(); t++) {
        h.now = T0 + t;
        for (const auto& d : h.poll()) {
            if (d == hello()) {
                h.rx(h.r.cookie_msg());
                for (const auto& d2 : h.poll())
                    if (d2[1] == 0x12) {
                        attempts++;
                        last = t;
                        h.rx(FakeRelay::refused());
                    }
            }
        }
    }
    CHECK(attempts == 9);
    CHECK(last == 500 + 1000 + 2000 + 4000 + 8000 + 15000 * 3);
    CHECK(h.count<ResumeFailed>() == 1);
}

void test_resume_jitter() {
    // 1000 draws of the real generator: every wait within +-25 % of its base, and they do vary.
    const std::uint64_t waits[] = {500, 1000, 2000, 4000, 8000, 15000, 15000, 15000};
    std::uint64_t lo_ratio_ppm = 2'000'000, hi_ratio_ppm = 0;
    std::set<std::uint64_t> distinct;
    int draws = 0;
    for (int run = 0; run < 125; run++) {
        ScriptRng rng(1000 + run);
        FakeRelay relay(1);
        RelayClient c(test_identity(), &rng);
        c.resume(make_cred(1, T0 + 36'000'000), {}, T0);
        std::uint64_t now = T0;
        int stage = 0;
        std::uint64_t refused_at = 0;
        bool waiting = false;
        for (std::uint64_t step = 0; step < 100000 && stage < 8; step++) {
            now = T0 + step;
            for (int round = 0; round < 4; round++) {
                const auto o = c.poll(now);
                if (o.empty()) break;
                for (const auto& d : o) {
                    if (d == hello()) {
                        if (waiting) {
                            const std::uint64_t w = step - refused_at;
                            const std::uint64_t ratio = w * 1'000'000 / waits[stage];
                            lo_ratio_ppm = std::min(lo_ratio_ppm, ratio);
                            hi_ratio_ppm = std::max(hi_ratio_ppm, ratio);
                            distinct.insert(w * 1000 / waits[stage]);
                            CHECK(w * 4 >= waits[stage] * 3 && w * 4 <= waits[stage] * 5);
                            draws++;
                            stage++;
                            waiting = false;
                        }
                        const Bytes ck = relay.cookie_msg();
                        c.receive(ck.data(), ck.size(), now);
                    } else if (d[1] == 0x12) {
                        const Bytes rf = FakeRelay::refused();
                        c.receive(rf.data(), rf.size(), now);
                        refused_at = step;
                        waiting = true;
                    }
                }
            }
            while (c.next_event()) {
            }
        }
    }
    CHECK(draws == 1000);
    CHECK(lo_ratio_ppm >= 750'000 && hi_ratio_ppm <= 1'250'000);
    CHECK(distinct.size() > 100);
    CHECK(lo_ratio_ppm < 800'000 && hi_ratio_ppm > 1'200'000);  // the whole range is used

    // The extremes of the draw: all zeros 75 %, all ones just under 125 %.
    for (std::uint16_t jit : {std::uint16_t(0), std::uint16_t(0xFFFF)}) {
        Rig g;
        g.rng.fix = true;
        g.rng.jit = jit;
        g.c.resume(make_cred(1, T0 + 3'600'000), {}, g.now);
        std::uint64_t t = 0, refused_at = 0, next = 0;
        bool waiting = false;
        for (; t < 20000 && !next; t++) {
            g.now = T0 + t;
            for (const auto& d : g.poll()) {
                if (d == hello()) {
                    if (waiting) next = t;
                    g.rx(g.r.cookie_msg());
                } else if (d[1] == 0x12) {
                    g.rx(FakeRelay::refused());
                    refused_at = t;
                    waiting = true;
                }
            }
        }
        const std::uint64_t w = next - refused_at;
        CHECK(jit == 0 ? w == 375 : (w >= 620 && w <= 625));
    }
}

void test_credentials() {
    Rig g;
    CHECK(g.join_through());
    CHECK(g.c.newest_credential().bytes48.empty());
    const Credential a = make_cred(1, T0 + 100'000, 0x71);
    g.rx(g.r.credential(a));
    CHECK(g.count<CredentialUpdated>() == 1);
    CHECK(g.c.newest_credential().bytes48 == a.bytes48);
    g.ev.clear();
    // An older one (lower expiry) is not kept and is no event.
    g.rx(g.r.credential(make_cred(1, T0 + 50'000, 0x72)));
    CHECK(g.ev.empty() && g.c.newest_credential().bytes48 == a.bytes48);
    // An equal expiry counts as newer (it carries the later roster).
    Bytes roster(100, 0);
    roster[0] = 1;
    roster[1] = 2;
    const Credential same = make_cred(1, T0 + 100'000, 0x73, roster);
    g.rx(g.r.credential(same));
    CHECK(g.count<CredentialUpdated>() == 1 && g.c.newest_credential().roster100 == roster);
    g.ev.clear();
    // A later one wins.
    const Credential later = make_cred(1, T0 + 200'000, 0x74);
    g.rx(g.r.credential(later));
    CHECK(g.c.newest_credential().bytes48 == later.bytes48 && g.c.newest_credential().expiry_ms == T0 + 200'000);
    g.ev.clear();
    // A credential for another slot, or with a bad version, is not ours.
    g.rx(g.r.credential(make_cred(2, T0 + 900'000, 0x75)));
    Bytes badver = FakeRelay::f_credential(make_cred(1, T0 + 900'000, 0x76));
    badver[0] = 2;
    g.rx(g.r.sealed(0x13, badver));
    CHECK(g.ev.empty() && g.c.newest_credential().bytes48 == later.bytes48);
    // Forged (bad MAC): no.
    Bytes forged = g.r.credential(make_cred(1, T0 + 900'000, 0x76));
    forged[100] ^= 1;
    g.rx(forged);
    CHECK(g.ev.empty() && g.c.newest_credential().bytes48 == later.bytes48);
}

void test_host_operations() {
    Rig h(0);
    CHECK(h.join_through());
    Key32 g1 = filled<32>(0xB1);
    h.rx(h.r.peer(1, 1, g1));
    h.rx(h.r.peer(2, 1, filled<32>(0xB2)));
    CHECK(h.count<Peer>() == 2);
    h.ev.clear();
    Up u;
    CHECK(h.c.send(0xFF, {5, 5}));
    CHECK(h.c.send(2, {6}));
    CHECK(!h.c.send(0, {7}));  // the host cannot send to itself (the relay would drop it)
    CHECK(h.c.kick(1));
    CHECK(!h.c.kick(0));
    CHECK(h.c.transfer());
    CHECK(h.c.leave());
    auto o = h.poll();
    CHECK(o.size() == 5);
    CHECK(h.r.accept_up(o[0], &u) && u.type == 6 && u.to == 0xFF && u.body == Bytes({5, 5}) && u.counter == 2);
    CHECK(h.r.accept_up(o[1], &u) && u.type == 6 && u.to == 2 && u.counter == 3);
    CHECK(h.r.accept_up(o[2], &u) && u.type == 0x0B && u.to == 1 && u.len == 43 && u.counter == 4);
    CHECK(h.r.accept_up(o[3], &u) && u.type == 0x10 && u.len == 42 && u.counter == 5);
    CHECK(h.r.accept_up(o[4], &u) && u.type == 0x0A && u.len == 42 && u.counter == 6);
    // The kicked guest's hash joined the kicked list at once.
    CHECK(h.c.kicked_hashes().size() == 1 && h.c.kicked_hashes()[0] == g1);
    // After leave(): no more sends; the relay's GONE(left) ends it with Gone{2}.
    CHECK(!h.c.send(1, {1}));
    CHECK(h.c.connected());
    h.rx(h.r.gone(2));
    auto gn = h.take<Gone>();
    CHECK(gn.size() == 1 && gn[0].reason == 2 && h.c.finished());

    // Without the relay's GONE the client reports it after kLeaveWaitMs and sends no KEEP or resume meanwhile.
    Rig k(0);
    CHECK(k.join_through());
    CHECK(k.c.leave());
    k.poll();
    k.adv(1999);
    CHECK(k.poll().empty() && k.ev.empty());
    k.adv(1);
    CHECK(k.poll().empty() && k.count<Gone>() == 1 && k.c.finished());

    // A guest cannot kick or transfer; it sends only to slot 0.
    Rig g(1);
    CHECK(g.join_through());
    CHECK(!g.c.kick(2) && !g.c.transfer());
    CHECK(!g.c.send(1, {1}) && !g.c.send(0xFF, {1}) && !g.c.send(2, {1}));
    CHECK(g.c.send(0, Bytes(kMaxBody, 1)));
    CHECK(!g.c.send(0, Bytes(kMaxBody + 1, 1)));
    CHECK(g.poll().size() == 1);
    // Before connecting or after the end nothing can be sent.
    Rig n;
    CHECK(!n.c.send(0, {1}) && !n.c.kick(1) && !n.c.transfer() && !n.c.leave() && !n.c.rebind(n.now));

    // The kicked list: PEER(kicked) the host saw, newest last; RESUME sends the newest 8.
    Rig m(0);
    CHECK(m.connected_with_credential());
    for (int i = 1; i <= 10; i++) m.rx(m.r.peer(1, 3, filled<32>(std::uint8_t(0xC0 + i))));
    m.rx(m.r.peer(1, 3, filled<32>(0xC3)));  // listed already: not twice
    CHECK(m.c.kicked_hashes().size() == 10);
    m.rx(m.r.gone(7));
    m.poll();
    const Credential cred = make_cred(0, T0 + 600'000);
    Bytes rd = m.resume_through(cred, 0x40, false);
    CHECK(rd.size() == 551);
    std::vector<Key32> expect;
    for (int i = 1; i <= 10; i++) expect.push_back(filled<32>(std::uint8_t(0xC0 + i)));
    Bytes k257(rd.begin() + 294, rd.end());
    CHECK(k257 == kicked_list(expect) && k257[0] == 8);
    // A guest's PEER(kicked) is not recorded (only the host keeps the list).
    Rig q(1);
    CHECK(q.join_through());
    q.rx(q.r.peer(2, 3, filled<32>(1)));
    CHECK(q.c.kicked_hashes().empty());
}

void test_counters_5000() {
    Rig g;
    CHECK(g.join_through());
    std::vector<std::uint64_t> seen = {1};  // (the KEEP after the WELCOME took counter 1)
    int n = 0;
    while (n < 5000) {
        for (int i = 0; i < 100 && n < 5000; i++, n++) CHECK(g.c.send(0, {std::uint8_t(n)}));
        for (const auto& d : g.poll()) {
            Up u;
            CHECK(g.r.accept_up(d, &u));
            seen.push_back(u.counter);
        }
        g.adv(1);
    }
    CHECK(seen.size() == 5001);
    bool in_order = true;
    for (size_t i = 0; i < seen.size(); i++) in_order = in_order && seen[i] == i + 1;
    CHECK(in_order);
    CHECK(g.c.counter_used() == 5001);
    // Every type shares one counter space: mix KEEP (after silence), data, and check no repeats.
    g.adv(10000);
    Up u;
    auto o = g.poll();
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.type == 8 && u.counter == 5002);
    CHECK(g.c.send(0, {1}));
    o = g.poll();
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.counter == 5003);
}

void test_counter_limit() {
    RelayClient::Options o;
    o.counter_limit = 5;
    Rig g(1, o);
    CHECK(g.connected_with_credential());
    for (int i = 1; i <= 4; i++) CHECK(g.c.send(0, {std::uint8_t(i)}));  // (counter 1 went to the KEEP after the WELCOME)
    CHECK(!g.c.send(0, {6}));  // the limit: no counter is taken, a reconnect starts
    auto out = g.poll();
    CHECK(count_type(out, 6) == 4);
    CHECK(count_type(out, 1) == 1 && g.count<Reconnecting>() == 1);
    CHECK(!g.c.send(0, {7}));
    const Credential cred = make_cred(1, T0 + 600'000);
    Bytes rd = g.resume_through(cred, 0x50, false);
    CHECK(rd.size() == 551);
    g.r.conn = filled<16>(0x67);
    g.r.derive();
    g.rx(g.r.welcome());
    CHECK(g.c.connected() && g.c.counter_used() == 0);
    Up u;
    auto o2 = g.poll();  // the KEEP after the WELCOME: counter 1
    CHECK(o2.size() == 1 && g.r.accept_up(o2[0], &u) && u.type == 8 && u.counter == 1);
    CHECK(g.c.send(0, {1}));
    o2 = g.poll();
    CHECK(o2.size() == 1 && g.r.accept_up(o2[0], &u) && u.counter == 2);
}

void test_rebind() {
    Rig g;
    CHECK(g.connected_with_credential());
    CHECK(g.c.send(0, {1}));
    g.poll();
    CHECK(g.c.rebind(g.now));
    auto o = g.poll();
    CHECK(o.size() == 1 && o[0] == hello());
    g.r.cookie = filled<16>(0x21);
    g.rx(g.r.cookie_msg());
    o = g.poll();
    Up u;
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u));
    CHECK(u.type == 0x0F && u.len == 58 && u.counter == 3 && u.cookie == g.r.cookie);
    // A REBOUND for another connection, an unsolicited-looking one with a wrong length, and a forged one change nothing.
    Bytes wrong = g.r.sealed(0x11, Bytes(16, 0x99));
    g.rx(wrong);
    Bytes forged = g.r.rebound();
    forged.back() ^= 1;
    g.rx(forged);
    CHECK(g.ev.empty());
    // The genuine REBOUND confirms; the session goes on with the same keys and the next counter.
    g.rx(g.r.rebound());
    CHECK(g.count<Rebound>() == 1 && g.c.connected());
    g.ev.clear();
    CHECK(g.c.send(0, {2}));
    o = g.poll();
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.type == 6 && u.counter == 4);
    // A second REBOUND with no rebind pending is ignored.
    g.rx(g.r.rebound());
    CHECK(g.ev.empty());

    // REFUSED: RebindFailed, the old session is untouched.
    Rig h;
    CHECK(h.connected_with_credential());
    CHECK(h.c.rebind(h.now));
    h.poll();
    h.rx(h.r.cookie_msg());
    h.poll();
    h.rx(FakeRelay::refused());
    CHECK(h.count<RebindFailed>() == 1 && h.c.connected());
    h.ev.clear();
    h.rx(h.r.deliver(0, {1}));
    CHECK(h.count<Deliver>() == 1);

    // No REBOUND within 2 s.
    Rig k;
    CHECK(k.connected_with_credential());
    CHECK(k.c.rebind(k.now));
    k.poll();
    k.rx(k.r.cookie_msg());
    k.poll();
    k.adv(1999);
    k.poll();
    CHECK(k.ev.empty());
    k.adv(1);
    k.poll();
    CHECK(k.count<RebindFailed>() == 1 && k.c.connected());
    // A late REBOUND after the failure is ignored.
    k.ev.clear();
    k.rx(k.r.rebound());
    CHECK(k.ev.empty());

    // No COOKIE: HELLO tries as everywhere, then RebindFailed (not Unreachable, the session lives).
    Rig m;
    CHECK(m.connected_with_credential());
    CHECK(m.c.rebind(m.now));
    int hellos = count_type(m.poll(), 1);
    for (std::uint64_t t = 1; t <= 7750; t++) {
        m.adv(1);
        hellos += count_type(m.poll(), 1);
        if (t < 7750) CHECK(m.count<RebindFailed>() == 0);
    }
    CHECK(hellos == 5 && m.count<RebindFailed>() == 1 && m.count<Unreachable>() == 0 && m.c.connected());
    // A COOKIE that arrives after the failure does not make it send a REBIND.
    m.rx(m.r.cookie_msg());
    CHECK(count_type(m.poll(), 0x0F) == 0);
}

void test_clock_backwards_and_jumps() {
    // Backwards: no time elapsed for that call, the timers go on from the new reading.
    Rig g;
    g.c.connect(g.ticket, g.now);
    CHECK(count_type(g.poll(), 1) == 1);
    g.now = T0 - 3'600'000;  // an hour back
    CHECK(g.poll().empty());
    g.now += 249;
    CHECK(g.poll().empty());
    g.now += 1;
    CHECK(count_type(g.poll(), 1) == 1);  // 250 ms of real progress: the second HELLO
    g.now -= 5000;                        // back again
    CHECK(g.poll().empty());
    CHECK(g.ev.empty());
    // A huge jump forward: one step per poll, no burst.
    g.now += 1'000'000'000'000ull;
    auto o = g.poll();
    CHECK(o.size() <= 1);
    // Connected: KEEP exactly 10 s of forward progress after the last send, whatever the clock did in between.
    Rig h;
    CHECK(h.join_through());
    h.now -= 100000;
    CHECK(h.poll().empty());
    h.now += 9999;  // 9999 ms of progress
    CHECK(h.poll().empty());
    h.now -= 5000;  // none
    CHECK(h.poll().empty());
    h.now += 1;     // 10000 ms in all
    CHECK(count_type(h.poll(), 8) == 1);
    // Expiry uses the clock as given: an expired credential gives up at once.
    Rig k;
    k.c.resume(make_cred(1, T0 + 1000), {}, T0 + 1000);
    CHECK(k.count<ResumeFailed>() == 0);
    k.drain_events();
    CHECK(k.count<ResumeFailed>() == 1 && k.c.finished());
    Rig m;
    m.c.resume(make_cred(1, T0 + 5000), {}, T0 + 100000);
    m.drain_events();
    CHECK(m.count<ResumeFailed>() == 1);
    CHECK(m.poll().empty());
    // A malformed credential gives ResumeFailed too.
    Rig n;
    Credential bad;
    bad.bytes48 = Bytes(47, 1);
    bad.roster100 = Bytes(100, 0);
    bad.expiry_ms = T0 + 100000;
    n.c.resume(bad, {}, T0);
    n.drain_events();
    CHECK(n.count<ResumeFailed>() == 1 && n.poll().empty());
}

void test_resume_from_start() {
    // resume() as the first call of a process: HELLO at once, then RESUME with the roster and the kicked list.
    Rig g(0);
    Bytes roster(100, 0);
    roster[0] = 1;
    roster[1] = 1;
    const Key32 h88 = filled<32>(0x88);
    std::copy(h88.begin(), h88.end(), roster.begin() + 2);
    const Credential cred = make_cred(0, T0 + 600'000, 0x77, roster);
    const std::vector<Key32> kicked = {filled<32>(0xBB)};
    g.c.resume(cred, kicked, g.now);
    CHECK(!g.c.finished());
    auto o = g.poll();
    CHECK(o.size() == 1 && o[0] == hello());
    Bytes rd = g.resume_through(cred, 0x42);
    CHECK(rd.size() == 551);
    Key32 eph;
    std::copy(rd.begin() + 98, rd.begin() + 130, eph.begin());
    CHECK(rd == resume(g.r.cookie, cred.bytes48, g.id, eph, roster, kicked_list(kicked)));
    CHECK(g.c.connected() && g.count<Welcome>() == 1 && events_of<Welcome>(g.ev)[0].resumed);
    // The credential goes on being the newest until the relay sends another.
    CHECK(g.c.newest_credential().bytes48 == cred.bytes48);
}

void test_bounded_memory() {
    Rig g;
    CHECK(g.join_through());
    for (int i = 0; i < 5000; i++) {
        const Bytes d = g.r.deliver(0, {1});
        g.c.receive(d.data(), d.size(), g.now);
    }
    size_t n = 0;
    while (g.c.next_event()) n++;
    CHECK(n == RelayClient::kMaxEvents);
    // Outbox: send() refuses when poll() is never called.
    Rig h;
    CHECK(h.join_through());
    int ok = 0;
    for (int i = 0; i < 5000; i++) ok += h.c.send(0, {1}) ? 1 : 0;
    CHECK(ok == int(RelayClient::kMaxOutbox));
    CHECK(h.poll().size() == RelayClient::kMaxOutbox);
    CHECK(h.c.send(0, {1}));
    // Peer events past the cap are dropped too (the bound is on memory, not on semantics).
    Rig k;
    CHECK(k.join_through());
    for (int i = 0; i < 6000; i++) {
        const Bytes p = k.r.peer(std::uint8_t(1 + i % 3), 1, filled<32>(1));
        k.c.receive(p.data(), p.size(), k.now);
    }
    n = 0;
    while (k.c.next_event()) n++;
    CHECK(n <= 2 * RelayClient::kMaxEvents && n >= RelayClient::kMaxEvents);
}

// Every message type against truncation and extension by one byte. The mutated copies come first with the SAME relay counter the
// valid one will use: they must not use up that counter (length and MAC are checked before the replay window).
struct Row {
    const char* name;
    std::function<Bytes(FakeRelay&, std::uint64_t)> make;   // the valid message at that counter
    std::function<void(Rig&)> setup;                         // before the variants
    bool sealed_variants;                                    // re-MAC the odd-length copies (a valid MAC must not help)
    bool event;                                              // the valid one gives an event
};

void test_length_table() {
    std::vector<Row> rows;
    auto none = [](Rig&) {};
    rows.push_back({"deliver", [](FakeRelay& r, std::uint64_t c) { return r.sealed_at(0x07, c, FakeRelay::f_deliver(0, 1, {1, 2})); }, none, false, true});
    rows.push_back({"keep_ack", [](FakeRelay& r, std::uint64_t c) { return r.sealed_at(0x09, c, {}); }, none, true, false});
    rows.push_back({"peer", [](FakeRelay& r, std::uint64_t c) { return r.sealed_at(0x0C, c, FakeRelay::f_peer(2, 1, filled<32>(5))); }, none, true, true});
    rows.push_back({"gone", [](FakeRelay& r, std::uint64_t c) { return r.sealed_at(0x0E, c, {6}); }, none, true, true});
    rows.push_back({"rebound", [](FakeRelay& r, std::uint64_t c) { return r.sealed_at(0x11, c, Bytes(r.conn.begin(), r.conn.end())); },
                    [](Rig& g) {
                        g.c.rebind(g.now);
                        g.poll();
                        g.rx(g.r.cookie_msg());
                        g.poll();
                    },
                    true, true});
    rows.push_back({"credential", [](FakeRelay& r, std::uint64_t c) { return r.sealed_at(0x13, c, FakeRelay::f_credential(make_cred(1, T0 + 900'000))); }, none, true, true});
    rows.push_back({"drain", [](FakeRelay& r, std::uint64_t c) { return r.sealed_at(0x14, c, {0, 20}); }, none, true, true});
    for (const auto& row : rows) {
        Rig g;
        CHECK(g.connected_with_credential());
        row.setup(g);
        g.ev.clear();
        const std::uint64_t ctr = 50;
        const Bytes valid = row.make(g.r, ctr);
        Bytes shorter(valid.begin(), valid.end() - 1);
        Bytes longer = valid;
        longer.push_back(0);
        std::vector<Bytes> variants = {shorter, longer};
        if (row.sealed_variants) {
            // The same bodies with a MAC that is valid for the odd length.
            Bytes pre(valid.begin(), valid.end() - 16);
            Bytes a(pre.begin(), pre.end() - 1);
            Bytes b = pre;
            b.push_back(0);
            for (Bytes* x : {&a, &b}) {
                const Bytes tag = mac16_of(g.r.keys.down, *x);
                x->insert(x->end(), tag.begin(), tag.end());
                variants.push_back(*x);
            }
        }
        // Also the first byte cut and a longer extension.
        variants.push_back(Bytes(valid.begin() + 1, valid.end()));
        for (const auto& v : variants) {
            g.rx(v);
            if (!g.ev.empty()) std::fprintf(stderr, "length table row %s produced an event\n", row.name);
            CHECK(g.ev.empty());
        }
        g.rx(valid);
        CHECK(g.ev.size() == (row.event ? 1u : 0u));
        g.ev.clear();
        g.rx(valid);
        CHECK(g.ev.empty());  // and only once
    }
    // The unsealed ones and WELCOME: one byte shorter or longer is not them.
    Rig g;
    g.c.connect(g.ticket, g.now);
    g.poll();
    Bytes ck = g.r.cookie_msg();
    Bytes ck_short(ck.begin(), ck.end() - 1), ck_long = ck;
    ck_long.push_back(0);
    g.rx(ck_short);
    g.rx(ck_long);
    CHECK(count_type(g.poll(), 3) == 0);
    g.rx(ck);
    auto o = g.poll();
    CHECK(count_type(o, 3) == 1);
    CHECK(g.r.on_join(*find_type(o, 3)));
    g.rx(Bytes{1, 5, 0});
    g.rx(Bytes{1});
    g.rx(Bytes{});
    CHECK(g.ev.empty());  // no NeedNewTicket from a REFUSED of the wrong shape
    Bytes w = g.r.welcome();
    Bytes w_short(w.begin(), w.end() - 1), w_long = w;
    w_long.push_back(0);
    g.rx(w_short);
    g.rx(w_long);
    CHECK(!g.c.connected());
    g.rx(w);
    CHECK(g.c.connected());
}

// ---- fuzz ----

enum class Phase { Idle, AwaitCookie, AwaitWelcome, Connected, ResumeWait };

std::vector<Bytes> corpus(FakeRelay& r) {
    return {r.cookie_msg(),     FakeRelay::refused(), r.welcome(),   r.deliver(0, {1, 2, 3}),
            r.keep_ack(),       r.peer(2, 1, filled<32>(1)), r.gone(6), r.rebound(),
            r.credential(make_cred(1, T0 + 900'000)), r.drain(20)};
}

void fuzz_phase(Phase ph, std::uint64_t seed, int rounds) {
    Rig g;
    g.rng.s = seed;
    switch (ph) {
        case Phase::Idle: break;
        case Phase::AwaitCookie: g.c.connect(g.ticket, g.now); g.poll(); break;
        case Phase::AwaitWelcome: CHECK(g.join_through(false)); break;
        case Phase::Connected: CHECK(g.connected_with_credential()); break;
        case Phase::ResumeWait: {
            CHECK(g.connected_with_credential());
            g.rx(g.r.gone(7));
            g.ev.clear();
            g.poll();            // HELLO
            g.adv(8000);         // the series is over: the wait for the next attempt runs
            g.poll();
            break;
        }
    }
    g.ev.clear();
    ScriptRng pick(seed * 7919 + 13);
    auto rnd = [&](std::uint32_t n) {
        std::uint8_t b[4];
        pick.bytes(b, 4);
        return (std::uint32_t(b[0]) | std::uint32_t(b[1]) << 8 | std::uint32_t(b[2]) << 16 | std::uint32_t(b[3]) << 24) % n;
    };
    FakeRelay& r = g.r;
    const std::vector<Bytes> base = corpus(r);
    for (int i = 0; i < rounds; i++) {
        Bytes d;
        switch (rnd(5)) {
            case 0: {  // random bytes, random length (sometimes huge)
                const std::uint32_t n = rnd(10) == 0 ? rnd(70000) : rnd(1300);
                d.resize(n);
                pick.bytes(d.data(), d.size());
                break;
            }
            case 1: {  // right header and a plausible exact length, random content
                static const std::pair<int, int> shapes[] = {{2, 18}, {4, 67}, {7, 35}, {7, 200}, {9, 26}, {0xC, 60}, {0xE, 27}, {0x11, 42}, {0x13, 174}, {0x14, 28}};
                const auto& s = shapes[rnd(10)];
                d.resize(std::size_t(s.second));
                pick.bytes(d.data(), d.size());
                d[0] = 1;
                d[1] = std::uint8_t(s.first);
                break;
            }
            case 2: {  // a valid message with a bit flipped
                d = base[rnd(std::uint32_t(base.size()))];
                const std::uint32_t k = rnd(std::uint32_t(d.size()));
                d[k] ^= std::uint8_t(1u << rnd(8));
                break;
            }
            case 3: {  // a valid message truncated or extended
                d = base[rnd(std::uint32_t(base.size()))];
                if (rnd(2) && d.size() > 1) d.resize(rnd(std::uint32_t(d.size())));
                else d.resize(d.size() + 1 + rnd(40), std::uint8_t(rnd(256)));
                break;
            }
            default: {  // valid header, mutated tail
                d = base[rnd(std::uint32_t(base.size()))];
                for (size_t k = 2; k < d.size(); k++)
                    if (rnd(4) == 0) d[k] = std::uint8_t(rnd(256));
                d[rnd(std::uint32_t(d.size()))] ^= 0x40;  // never the valid message itself
                break;
            }
        }
        // (A mutated COOKIE is a valid-looking COOKIE: the client may answer with a JOIN. That is not an event.)
        g.c.receive(d.empty() ? nullptr : d.data(), d.size(), g.now);
        if (rnd(20) == 0) {
            g.adv(rnd(3));
            g.c.poll(g.now);
        }
        while (auto e = g.c.next_event()) {
            // Nothing may come out of garbage; a poll may only have produced timer events (none within a few ms of a start).
            CHECK(!"event from garbage");
            (void)e;
        }
    }
    // Still sane after the storm: the state is as it was, and a genuine message still works.
    if (ph == Phase::Connected) {
        CHECK(g.c.connected());
        g.rx(r.deliver(0, {9}));
        CHECK(g.count<Deliver>() == 1);
    }
    if (ph == Phase::AwaitWelcome) {
        g.rx(r.welcome());
        CHECK(g.c.connected());
    }
    g.c.receive(nullptr, 0, g.now);
    g.c.receive(nullptr, 5, g.now);
    std::vector<std::uint8_t> big(1 << 17, 0xAB);
    g.c.receive(big.data(), big.size(), g.now);
    g.c.poll(g.now);
}

void test_fuzz() {
    // 5 phases x 4000 = 20000 hostile datagrams.
    int seed = 1;
    for (Phase ph : {Phase::Idle, Phase::AwaitCookie, Phase::AwaitWelcome, Phase::Connected, Phase::ResumeWait}) fuzz_phase(ph, std::uint64_t(seed++), 4000);
}


// ---- Task 8 carry-ins (review of Task 7) ----------------------------------------------------------------------------------

void test_keep_right_after_welcome() {
    // (a) A KEEP leaves with the first poll after WELCOME: the relay answers the first member message with a CREDENTIAL, so the
    // credential is held within a round trip and not only after the first member message (or 10 s).
    Rig g;
    CHECK(g.join_through(false));
    g.rx(g.r.welcome());
    CHECK(g.c.connected() && g.count<Welcome>() == 1);
    g.ev.clear();
    auto o = g.poll();
    Up u;
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.type == 8 && u.counter == 1 && u.len == 42);
    // Once, not on every poll.
    CHECK(g.poll().empty());
    g.adv(5000);
    CHECK(g.poll().empty());
    // The credential the relay sends with its answer arrives and is kept.
    g.rx(g.r.credential(make_cred(1, T0 + 600'000)));
    CHECK(g.count<CredentialUpdated>() == 1 && !g.c.newest_credential().bytes48.empty());
    // The next KEEP is 10 s after this one (silent for 10 s), counter 2.
    g.adv(5000);
    o = g.poll();
    CHECK(o.size() == 1 && g.r.accept_up(o[0], &u) && u.type == 8 && u.counter == 2);
    // A resumed connection gets one too.
    Rig h(0);
    const Credential cred = make_cred(0, T0 + 600'000);
    h.c.resume(cred, {}, h.now);
    h.poll();
    CHECK(!h.resume_through(cred, 0x42).empty());
    h.ev.clear();
    o = h.poll();
    CHECK(count_type(o, 8) == 1);
}

void test_reconnect_and_liveness() {
    // (b) reconnect(): the caller's decision that the relay is dead.
    Rig g;
    CHECK(!g.c.reconnect(g.now));  // not connected
    CHECK(g.connected_with_credential());
    g.poll();  // the KEEP after WELCOME
    CHECK(g.c.reconnect(g.now));
    g.drain_events();
    CHECK(g.count<Reconnecting>() == 1 && !g.c.connected() && !g.c.finished());
    auto o = g.poll();
    CHECK(o.size() == 1 && o[0] == hello());
    CHECK(!g.resume_through(make_cred(1, T0 + 600'000), 0x42, true).empty());
    CHECK(g.c.connected() && events_of<Welcome>(g.ev).size() == 1 && events_of<Welcome>(g.ev)[0].resumed);
    // Without a credential the loss ends with ResumeFailed (as a lost path does).
    Rig h;
    CHECK(h.join_through());
    CHECK(h.c.reconnect(h.now));
    h.drain_events();
    CHECK(h.count<ResumeFailed>() == 1 && h.c.finished());

    // The liveness clock: heard_ago_ms() grows with the time and resets on an accepted sealed message only.
    Rig k;
    CHECK(k.connected_with_credential());
    CHECK(k.c.heard_ago_ms() == 0);
    k.adv(4000);
    k.poll();
    CHECK(k.c.heard_ago_ms() == 4000);
    Bytes forged = k.r.deliver(0, {1});
    forged.back() ^= 1;
    k.rx(forged);
    CHECK(k.c.heard_ago_ms() == 4000);
    k.rx(k.r.keep_ack());
    CHECK(k.c.heard_ago_ms() == 0);

    // A member that keeps sending but hears nothing asks for a KEEP_ACK after 10 s (a sending member otherwise never probes):
    // data every second, no answer, a KEEP at 10 s.
    Rig m;
    CHECK(m.connected_with_credential());
    m.poll();
    int keeps = 0;
    std::uint64_t at = 0;
    for (std::uint64_t t = 1; t <= 12; t++) {
        m.adv(1000);
        CHECK(m.c.send(0, {1}));
        const int n = count_type(m.poll(), 8);
        if (n) at = t;
        keeps += n;
    }
    CHECK(keeps == 1 && at == 10);
}

void test_unknown_peer_event_passes() {
    // (c) An event code we do not know is passed on unchanged and does not forget the member; only 2, 3, 4, 5 erase it.
    Rig g(0);
    CHECK(g.join_through());
    const Key32 kh = filled<32>(0x61);
    g.rx(g.r.peer(1, 1, kh));
    g.rx(g.r.peer(1, 9, kh));
    g.rx(g.r.peer(1, 0, kh));
    g.rx(g.r.peer(1, 255, kh));
    auto p = g.take<Peer>();
    CHECK(p.size() == 4 && p[1].event == 9 && p[1].slot == 1 && p[1].key_hash == kh && p[2].event == 0 && p[3].event == 255);
    CHECK(g.c.kick(1));  // still a member: the kick lists its key hash
    CHECK(g.c.kicked_hashes().size() == 1 && g.c.kicked_hashes()[0] == kh);
    for (std::uint8_t ev : {2, 3, 4, 5}) {
        Rig h(0);
        CHECK(h.join_through());
        h.rx(h.r.peer(2, 1, kh));
        h.rx(h.r.peer(2, ev, kh));
        const std::size_t before = h.c.kicked_hashes().size();
        CHECK(h.c.kick(2));
        CHECK(h.c.kicked_hashes().size() == before);  // erased: nobody to list (event 3 already listed it)
    }
}

void test_identical_credential_is_no_event() {
    // (d) The same credential again (bytes and roster) is not an event; a new roster with the same bytes is.
    Rig g;
    CHECK(g.join_through());
    const Credential a = make_cred(1, T0 + 100'000, 0x71);
    g.rx(g.r.credential(a));
    CHECK(g.count<CredentialUpdated>() == 1);
    g.ev.clear();
    g.rx(g.r.credential(a));
    g.rx(g.r.credential(a));
    CHECK(g.ev.empty() && g.c.newest_credential().bytes48 == a.bytes48);
    Bytes roster(100, 0);
    roster[0] = 1;
    roster[1] = 2;
    g.rx(g.r.credential(make_cred(1, T0 + 100'000, 0x71, roster)));
    CHECK(g.count<CredentialUpdated>() == 1 && g.c.newest_credential().roster100 == roster);
    g.ev.clear();
    // Same roster, other MAC bytes, same expiry: a change.
    g.rx(g.r.credential(make_cred(1, T0 + 100'000, 0x72, roster)));
    CHECK(g.count<CredentialUpdated>() == 1);
}

void test_terminal_events_bypass_cap() {
    // (e) A flood of events cannot push out the event that ends the session.
    Rig g;
    CHECK(g.join_through());
    for (int i = 0; i < 3 * int(RelayClient::kMaxEvents); i++) {
        const Bytes d = g.r.drain(std::uint16_t(i));
        g.c.receive(d.data(), d.size(), g.now);
    }
    const Bytes gone = g.r.gone(6);
    g.c.receive(gone.data(), gone.size(), g.now);
    std::size_t n = 0;
    bool last_is_gone = false;
    while (auto e = g.c.next_event()) {
        n++;
        last_is_gone = std::holds_alternative<relay_event::Gone>(*e) && std::get<relay_event::Gone>(*e).reason == 6;
    }
    CHECK(last_is_gone && n <= 2 * RelayClient::kMaxEvents + 1);
    CHECK(g.c.finished());

    // The same for the events of a failed attempt: NeedNewTicket, ResumeFailed and Unreachable are always queued.
    Rig h;
    CHECK(h.join_through());
    for (int i = 0; i < 3 * int(RelayClient::kMaxEvents); i++) {
        const Bytes d = h.r.drain(std::uint16_t(i));
        h.c.receive(d.data(), d.size(), h.now);
    }
    CHECK(h.c.reconnect(h.now));  // no credential: ResumeFailed
    bool failed = false;
    while (auto e = h.c.next_event()) failed = failed || std::holds_alternative<ResumeFailed>(*e);
    CHECK(failed);
}

void test_resume_reparses_credential() {
    // (f) resume() trusts the 48 bytes, not the fields next to them: a Credential whose slot or expiry field says something else
    // than its bytes is refused (ResumeFailed), and the parsed values are the ones that count.
    const Credential good = make_cred(0, T0 + 600'000);
    {
        Rig g(0);
        Credential bad = good;
        bad.expiry_ms = T0 + 900'000'000;  // claims a far expiry, the bytes say 10 minutes
        g.c.resume(bad, {}, g.now);
        g.drain_events();
        CHECK(g.count<ResumeFailed>() == 1 && g.c.finished());
    }
    {
        Rig g(0);
        Credential bad = good;
        bad.slot = 2;
        g.c.resume(bad, {}, g.now);
        g.drain_events();
        CHECK(g.count<ResumeFailed>() == 1 && g.c.finished());
    }
    {
        Rig g(0);
        Credential bad = good;
        bad.bytes48[0] = 2;  // a version the parser refuses
        g.c.resume(bad, {}, g.now);
        g.drain_events();
        CHECK(g.count<ResumeFailed>() == 1 && g.c.finished());
    }
    {
        // Expired by its BYTES though the field says otherwise.
        Rig g(0);
        Credential bad = make_cred(0, T0 - 1);
        bad.expiry_ms = T0 + 600'000;
        g.c.resume(bad, {}, g.now);
        g.drain_events();
        CHECK(g.count<ResumeFailed>() == 1 && g.c.finished());
    }
    {
        Rig g(0);
        g.c.resume(good, {}, g.now);
        CHECK(!g.c.finished() && g.count<ResumeFailed>() == 0);
        CHECK(g.c.newest_credential().bytes48 == good.bytes48 && g.c.newest_credential().expiry_ms == good.expiry_ms);
    }
}

// (g) The constants come from wire.hpp.
static_assert(skyonline::kVersion == 1 && skyonline::kTypeWelcome == 0x04 && skyonline::kTypePeer == 0x0C && skyonline::kPeerLen == 60);

}  // namespace

int main() {
    if (!crypto_init()) {
        std::fprintf(stderr, "crypto_init failed\n");
        return 1;
    }
    test_handshake();
    test_welcome_forged_then_timeout();
    test_refused_on_join();
    test_join_never_twice();
    test_early_peers();
    test_deliver_replay_and_length();
    test_forged_gone();
    test_gone_reasons();
    test_cookie_refused_never_end();
    test_hello_timing();
    test_keep();
    test_keep_unanswered_reconnect();
    test_drain_then_restart_resume();
    test_resume_schedule();
    test_resume_refused_until_expiry();
    test_resume_jitter();
    test_credentials();
    test_host_operations();
    test_counters_5000();
    test_counter_limit();
    test_rebind();
    test_clock_backwards_and_jumps();
    test_resume_from_start();
    test_bounded_memory();
    test_length_table();
    test_keep_right_after_welcome();
    test_reconnect_and_liveness();
    test_unknown_peer_event_passes();
    test_identical_credential_is_no_event();
    test_terminal_events_bypass_cap();
    test_resume_reparses_credential();
    test_fuzz();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("test_online_relay_client: all passed\n");
    return 0;
}
