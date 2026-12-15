// Online client end-to-end layer (game/src/skyonline/e2e.cpp, wire doc section 6): the `e2e.app` vector, ordered/duplicated/
// reordered APP delivery against a reference model of the replay window, SESS acceptance rules, fresh X25519 keys per visit,
// crash simulation of the counter mark, host restart epochs, membership change, the SESS wait, corrupted persisted state.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <string>

#include "skyonline/crypto.hpp"
#include "skyonline/e2e.hpp"
#include "skyonline/env.hpp"
#include "skyonline/wire.hpp"

#ifndef ONLINE_WIRE_DOC
#error "ONLINE_WIRE_DOC must name docs/superpowers/specs/online-wire.md"
#endif

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace skyonline;

namespace {

int nibble(char c) { return c >= 'a' ? c - 'a' + 10 : c - '0'; }
Bytes hex(const std::string& s) {
    Bytes out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(std::uint8_t(nibble(s[i]) * 16 + nibble(s[i + 1])));
    return out;
}
Bytes str(const std::string& s) { return Bytes(s.begin(), s.end()); }

// The section 8 vector "e2e.app" of the wire doc itself.
Bytes doc_vector(const std::string& name) {
    std::ifstream f(ONLINE_WIRE_DOC);
    std::string line;
    while (std::getline(f, line)) {
        const std::string pre = name + " = ";
        if (line.compare(0, pre.size(), pre) == 0) return hex(line.substr(pre.size()));
    }
    return {};
}

struct FillRng : Rng {
    std::uint8_t v;
    explicit FillRng(std::uint8_t v) : v(v) {}
    void bytes(std::uint8_t* out, std::size_t n) override { std::memset(out, v, n); }
};
struct SeqRng : Rng {  // deterministic, different on every draw
    std::uint64_t s;
    explicit SeqRng(std::uint64_t s) : s(s) {}
    void bytes(std::uint8_t* out, std::size_t n) override {
        for (std::size_t i = 0; i < n; i++) {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            out[i] = std::uint8_t(s >> 56);
        }
    }
};
struct FakeClock : Clock {
    std::uint64_t t = 1000;
    std::uint64_t now_ms() const override { return t; }
};

struct Member {
    Ed25519Keys id;
    Key32 kh{};
};
Member member(std::uint8_t n) {
    std::array<std::uint8_t, 32> seed;
    seed.fill(n);
    Member m;
    m.id = ed25519_from_seed(seed);
    m.kh = key_hash_of(m.id.pub);
    return m;
}

// The caller's loop of e2e.hpp: persist the counter mark before the packet that needs it.
template <class E>
std::optional<Bytes> send(E& e, Blob& disk, const Bytes& plain, std::uint8_t slot) {
    if (e.needs_counter_mark()) {
        disk = e.save();
        e.counter_mark_written(disk.mark);
    }
    return e.seal_app(plain, slot);
}

std::uint64_t counter_of(const Bytes& pkt) {
    std::uint64_t c = 0;
    for (int i = 5; i < 13; i++) c = c << 8 | pkt[i];
    return c;
}

// KEYX body made by hand (to forge variants).
Bytes make_keyx(const Ed25519Keys& id, const Key32& xpub) {
    Bytes m = {'S', 'K', 'Y', 'P', 'C', '-', 'E', '2', 'E', '-', 'K', 'E', 'Y', 'X', 0};
    m.insert(m.end(), xpub.begin(), xpub.end());
    auto sig = ed25519_sign(id, m);
    Bytes b = {0x01};
    b.insert(b.end(), id.pub.begin(), id.pub.end());
    b.insert(b.end(), xpub.begin(), xpub.end());
    b.insert(b.end(), sig.begin(), sig.end());
    return b;
}

// Recompute the trailing big-endian CRC-32 (IEEE) of a blob after a hand edit, so the edit reaches the field checks.
void recrc(Blob& b) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i + 4 < b.bytes.size(); i++) {
        crc ^= b.bytes[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    crc = ~crc;
    for (int i = 0; i < 4; i++) b.bytes[b.bytes.size() - 4 + i] = std::uint8_t(crc >> (24 - 8 * i));
}

// A host and its guests (slot 1..), everybody sharing one epoch after join_all.
struct Room {
    SeqRng rng_h{1}, rng_g{100};
    FakeClock clk;
    Member host = member(1);
    std::vector<Member> gm;
    HostE2E h;
    std::vector<GuestE2E> g;
    Room() : h(host.id, 0, rng_h) {}
    // Guest n (slot n+1) joins: KEYX -> host -> everyone takes the new SESS.
    void join(std::uint8_t seed) {
        gm.push_back(member(seed));
        g.emplace_back(gm.back().id, rng_g, clk);
        const std::uint8_t slot = std::uint8_t(g.size());
        Status st = Status::Rejected;
        Bytes mine = h.on_keyx(g.back().keyx(), slot, gm.back().kh, std::nullopt, &st);
        CHECK(st == Status::Taken);
        CHECK(!mine.empty());
        CHECK(g.back().on_sess(mine, host.kh, std::nullopt) == Status::Taken);
        for (auto& [s, body] : h.take_other_sess()) CHECK(g[s - 1].on_sess(body, host.kh, std::nullopt) == Status::Taken);
    }
};

// ---------------------------------------------------------------------------------------------------------------------

void test_vector() {
    const Bytes vec = doc_vector("e2e.app");
    CHECK(vec.size() == kAppOverhead + 5);
    FillRng key99(0x99);  // the wire doc writes bytes in hex: key 99 x32 is 0x99
    SeqRng rg(5);
    FakeClock clk;
    Member h = member(1), g = member(2);
    HostE2E host(h.id, 0, key99);
    GuestE2E guest(g.id, rg, clk);
    Status st;
    Bytes sess = host.on_keyx(guest.keyx(), 1, g.kh, std::nullopt, &st);
    CHECK(st == Status::Taken && host.epoch() == 1);
    CHECK(guest.on_sess(sess, h.kh, std::nullopt) == Status::Taken && guest.epoch() == 1);
    Blob disk;
    auto pkt = send(guest, disk, str("hello"), 1);
    CHECK(pkt && *pkt == vec);
    auto opened = host.open_app(vec, 1);
    CHECK(opened && *opened == str("hello"));
    std::array<std::uint8_t, 32> k;
    k.fill(0x99);
    CHECK(app_packet(k, 1, 1, 1, str("hello")) == vec);
    // The same packet from another sender slot does not open (the relay rewriting `from` breaks the tag).
    CHECK(!host.open_app(vec, 2));
    // Sizes: 1128 bytes of plaintext fit into the biggest DATA body, one more does not.
    auto big = send(guest, disk, Bytes(kMaxAppPlain, 7), 1);
    CHECK(big && big->size() == kMaxBody);
    CHECK(!send(guest, disk, Bytes(kMaxAppPlain + 1, 7), 1));
    CHECK(kMaxAppPlain == 1128);
    // A packet of only the tag (empty plaintext) works, shorter bodies are dropped.
    auto empty = send(guest, disk, Bytes{}, 1);
    CHECK(empty && empty->size() == kAppOverhead);
    auto got = host.open_app(*empty, 1);
    CHECK(got && got->empty());
    CHECK(!host.open_app(Bytes(empty->begin(), empty->end() - 1), 1));
    CHECK(!host.open_app(Bytes{}, 1));
    CHECK(!host.open_app(Bytes(12, 3), 1));
    // The guest does not accept a packet claiming its own slot.
    auto from_host = send(host, disk, str("x"), 0);
    CHECK(from_host);
    CHECK(guest.open_app(*from_host, 0).has_value());
    auto mine = send(guest, disk, str("y"), 1);
    CHECK(mine && !guest.open_app(*mine, 1));
}

// A reference model of the 1024-wide window, written independently of the implementation.
struct Model {
    std::uint64_t top = 0;
    std::set<std::uint64_t> seen;
    bool deliver(std::uint64_t c) {
        if (c < 1) return false;
        if (c <= top && (top - c >= 1024 || seen.count(c))) return false;
        seen.insert(c);
        top = std::max(top, c);
        return true;
    }
};

void test_ordered_exchange() {
    Room r;
    r.join(2);
    Blob dg, dh;
    std::mt19937_64 rng(42);
    std::vector<Bytes> g2h, h2g;  // everything ever sent, in order
    for (int i = 1; i <= 3000; i++) {
        Bytes pg = str("g" + std::to_string(i)), ph = str("h" + std::to_string(i));
        auto a = send(r.g[0], dg, pg, 1);
        auto b = send(r.h, dh, ph, 0);
        CHECK(a && b);
        g2h.push_back(*a);
        h2g.push_back(*b);
        auto x = r.h.open_app(*a, 1);
        auto y = r.g[0].open_app(*b, 0);
        CHECK(x && *x == pg);
        CHECK(y && *y == ph);
        // Immediate duplicate, and a duplicate of an earlier packet, are dropped.
        CHECK(!r.h.open_app(*a, 1));
        CHECK(!r.g[0].open_app(*b, 0));
        const std::size_t old = rng() % g2h.size();
        CHECK(!r.h.open_app(g2h[old], 1));
        // The same packet with a flipped bit anywhere is dropped.
        if (i % 97 == 0) {
            for (std::size_t p = 0; p < a->size(); p += 7) {
                Bytes bad = *a;
                bad[p] ^= 0x20;
                CHECK(!r.h.open_app(bad, 1));
            }
        }
    }
    // Packets held back: counters older than the window are dropped, newer ones accepted once.
    Bytes held = *send(r.g[0], dg, str("held"), 1);  // counter 3001, kept back
    Bytes tail;
    for (int i = 0; i < 1030; i++) tail = *send(r.g[0], dg, str("t"), 1);
    CHECK(r.h.open_app(tail, 1).has_value());  // top = 4031
    CHECK(!r.h.open_app(held, 1));             // 3001 is more than 1023 below
    // A packet of another epoch is dropped: the host rekeys, the guest (still on the old epoch) cannot open the new packets,
    // and after it takes the new SESS the old epoch's packets are gone.
    Bytes old_epoch_pkt = *send(r.g[0], dg, str("old"), 1);
    auto sess = r.h.rekey(r.h.guests());
    auto next_epoch_pkt = send(r.h, dh, str("new"), 0);
    CHECK(next_epoch_pkt && !r.g[0].open_app(*next_epoch_pkt, 0));
    CHECK(r.g[0].on_sess(sess[0].second, r.host.kh, std::nullopt) == Status::Taken);
    CHECK(r.g[0].open_app(*next_epoch_pkt, 0).has_value());
    CHECK(!r.h.open_app(old_epoch_pkt, 1));
    // 1024 packets later still exact edges: top - 1023 is inside, top - 1024 outside.
    std::vector<Bytes> run;
    for (int i = 0; i < 1100; i++) run.push_back(*send(r.g[0], dg, str("r"), 1));
    CHECK(r.h.open_app(run.back(), 1).has_value());
    const std::uint64_t top = counter_of(run.back());
    for (const Bytes& p : run) {
        const std::uint64_t c = counter_of(p);
        if (c == top) continue;
        const bool inside = top - c < 1024;
        CHECK(r.h.open_app(p, 1).has_value() == inside);
    }
}

void test_window_model() {
    Blob dg;
    (void)dg;
    for (std::uint64_t seed = 1; seed <= 3; seed++) {
        // A fresh receiving host-side state each round: reuse the room but a new guest session by new epoch -> simply new Room.
        Room rr;
        rr.join(2);
        Blob d;
        std::vector<Bytes> ps;
        for (int i = 0; i < 6000; i++) ps.push_back(*send(rr.g[0], d, str("m"), 1));
        Model model;
        std::mt19937_64 rng(seed);
        std::uint64_t front = 0;  // highest counter introduced
        for (int step = 0; step < 20000; step++) {
            std::size_t pick;
            switch (rng() % 4) {
            case 0: pick = front < ps.size() ? front++ : rng() % ps.size(); break;               // next fresh one
            case 1: pick = front ? rng() % front : 0; break;                                       // any earlier one
            case 2: pick = front > 3 ? front - 1 - rng() % 3 : 0; break;                           // very recent
            default: pick = front > 1200 ? front - 1 - 1000 - rng() % 60 : rng() % ps.size(); break;  // around the edge
            }
            pick = std::min(pick, ps.size() - 1);
            const std::uint64_t c = counter_of(ps[pick]);
            front = std::max<std::uint64_t>(front, pick + 1);
            const bool want = model.deliver(c);
            const bool got = rr.h.open_app(ps[pick], 1).has_value();
            if (want != got) {
                CHECK(want == got);
                std::fprintf(stderr, "  step %d counter %llu top %llu\n", step, (unsigned long long)c, (unsigned long long)model.top);
                break;
            }
        }
    }
}

void test_sess_rules() {
    Room r;
    r.join(2);
    r.join(3);
    // Take the SESS of the current epoch (the second guest's), and an older one, from the host's transcript.
    const std::uint32_t e2 = r.h.epoch();
    // Host rekeys: epoch e2+1 for both. Keep the SESS bodies.
    auto both = r.h.rekey(r.h.guests());
    CHECK(both.size() == 2 && r.h.epoch() == e2 + 1);
    Bytes sess_a_new = both[0].second, sess_b_new = both[1].second;
    CHECK(both[0].first == 1 && both[1].first == 2);
    Blob before = r.g[0].save();
    // Sealed to another guest's key: Rejected, nothing changes.
    CHECK(r.g[0].on_sess(sess_b_new, r.host.kh, std::nullopt) == Status::Rejected);
    CHECK(r.g[0].epoch() == e2);
    CHECK(r.g[0].save().bytes == before.bytes);
    CHECK(r.g[0].on_sess(sess_a_new, r.host.kh, std::nullopt) == Status::Taken);
    CHECK(r.g[0].epoch() == e2 + 1);
    Blob after = r.g[0].save();
    // Equal epoch (replay of the one just taken) and older (an earlier one) are ignored without any change.
    CHECK(r.g[0].on_sess(sess_a_new, r.host.kh, std::nullopt) == Status::Ignored);
    CHECK(r.g[0].save().bytes == after.bytes);
    // A real older SESS: a second host epoch later, replay the first one.
    auto third = r.h.rekey(r.h.guests());
    CHECK(r.g[0].on_sess(third[0].second, r.host.kh, std::nullopt) == Status::Taken);
    CHECK(r.g[0].epoch() == e2 + 2);
    Blob after3 = r.g[0].save();
    CHECK(r.g[0].on_sess(sess_a_new, r.host.kh, std::nullopt) == Status::Ignored);  // replayed after a rekey
    CHECK(r.g[0].epoch() == e2 + 2);
    CHECK(r.g[0].save().bytes == after3.bytes);
    // Counters did not restart on the replay: still the current session, a packet of epoch e2+2 flows.
    Blob d;
    auto z = send(r.g[0], d, str("z"), 1);
    CHECK(z && counter_of(*z) == 1);  // the counter restarted at 1 together with the new epoch, not otherwise
    auto z2 = send(r.g[0], d, str("z"), 1);
    CHECK(z2 && counter_of(*z2) == 2);
    CHECK(r.g[0].on_sess(sess_a_new, r.host.kh, std::nullopt) == Status::Ignored);  // a replay does not restart it
    auto z3 = send(r.g[0], d, str("z"), 1);
    CHECK(z3 && counter_of(*z3) == 3);
    // A SESS signed by a key that is not slot 0's: Rejected (the PEER hash for slot 0 names the real host).
    SeqRng rr(9);
    Member rogue = member(66);
    HostE2E fake(rogue.id, 0, rr);
    Status st;
    Bytes forged = fake.on_keyx(r.g[1].keyx(), 2, r.gm[1].kh, std::nullopt, &st);
    CHECK(st == Status::Taken && !forged.empty());
    Blob b1 = r.g[1].save();
    CHECK(r.g[1].on_sess(forged, r.host.kh, std::nullopt) == Status::Rejected);
    CHECK(r.g[1].save().bytes == b1.bytes);
    // ... but the same SESS passes when the rogue IS the host the PEER named (so the check is the key hash, not the format).
    // (It is epoch 1 and the guest holds a newer one: authentic but not newer, so Ignored.)
    CHECK(r.g[1].on_sess(forged, rogue.kh, std::nullopt) == Status::Ignored);
    // The pin: the right host key hash, but the pinned key differs.
    Key32 other = r.host.id.pub;
    other[0] ^= 1;
    CHECK(r.g[0].on_sess(third[0].second, r.host.kh, other) == Status::Rejected);
    CHECK(r.g[0].on_sess(third[0].second, r.host.kh, r.host.id.pub) == Status::Ignored);
    // Truncated, extended, wrong type, and every flipped byte: never Taken, no change.
    auto fourth = r.h.rekey(r.h.guests());
    const Bytes good = fourth[0].second;
    CHECK(good.size() == kSessLen);
    Blob keep = r.g[0].save();
    CHECK(r.g[0].on_sess(Bytes(good.begin(), good.end() - 1), r.host.kh, std::nullopt) == Status::Rejected);
    Bytes longer = good;
    longer.push_back(0);
    CHECK(r.g[0].on_sess(longer, r.host.kh, std::nullopt) == Status::Rejected);
    CHECK(r.g[0].on_sess(Bytes{}, r.host.kh, std::nullopt) == Status::Rejected);
    for (std::size_t p = 0; p < good.size(); p++) {
        Bytes bad = good;
        bad[p] ^= 0x01;
        CHECK(r.g[0].on_sess(bad, r.host.kh, std::nullopt) != Status::Taken);
        CHECK(r.g[0].save().bytes == keep.bytes);
    }
    CHECK(r.g[0].on_sess(good, r.host.kh, std::nullopt) == Status::Taken);
    // A SESS before any session: epoch 0 is never taken, epoch >= 1 is.
    GuestE2E fresh(member(7).id, rr, r.clk);
    Key32 fresh_kh = member(7).kh;
    SeqRng hr(3);
    HostE2E h0(r.host.id, 0, hr);
    Bytes s0 = h0.on_keyx(fresh.keyx(), 1, fresh_kh, std::nullopt);
    CHECK(fresh.on_sess(s0, r.host.kh, std::nullopt) == Status::Taken && fresh.epoch() == 1);
    // A SESS epoch forged to 0: authentic signature required, so Rejected.
    Bytes zero = s0;
    zero[1] = zero[2] = zero[3] = zero[4] = 0;
    GuestE2E fresh2(member(7).id, rr, r.clk);
    CHECK(fresh2.on_sess(zero, r.host.kh, std::nullopt) != Status::Taken && !fresh2.has_session());
}

void test_keyx_rules() {
    SeqRng rg(5), hr(6);
    FakeClock clk;
    Member h = member(1), g = member(2), other = member(3);
    GuestE2E guest(g.id, rg, clk);
    const Bytes kx = guest.keyx();
    CHECK(kx.size() == kKeyxLen && kx[0] == 1);
    CHECK(guest.keyx() == kx);
    {
        HostE2E host(h.id, 0, hr);
        Status st;
        CHECK(host.on_keyx(kx, 0, g.kh, std::nullopt, &st).empty() && st == Status::Rejected);  // slot 0 is the host
        CHECK(host.on_keyx(kx, 1, other.kh, std::nullopt, &st).empty() && st == Status::Rejected);  // not the PEER's hash
        CHECK(host.on_keyx(kx, 1, g.kh, other.id.pub, &st).empty() && st == Status::Rejected);       // not the pinned key
        CHECK(host.epoch() == 0 && host.guests().empty());
        for (std::size_t p = 0; p < kx.size(); p++) {
            Bytes bad = kx;
            bad[p] ^= 0x80;
            CHECK(host.on_keyx(bad, 1, g.kh, std::nullopt, &st).empty() && st == Status::Rejected);
        }
        CHECK(host.on_keyx(Bytes(kx.begin(), kx.end() - 1), 1, g.kh, std::nullopt, &st).empty());
        CHECK(host.epoch() == 0 && host.guests().empty());
        // A KEYX with a small-order X25519 key (all zero), correctly signed: Rejected, nothing registered.
        Key32 zero{};
        CHECK(host.on_keyx(make_keyx(g.id, zero), 1, g.kh, std::nullopt, &st).empty() && st == Status::Rejected);
        CHECK(host.epoch() == 0 && host.guests().empty());
        // The honest one passes with the right pin, or with none.
        CHECK(!host.on_keyx(kx, 1, g.kh, g.id.pub, &st).empty() && st == Status::Taken);
        CHECK(host.guests().size() == 1 && host.guests()[0].slot == 1 && host.epoch() == 1);
    }
}

void test_fresh_keys() {
    FakeClock clk;
    Member g = member(2);
    std::set<std::array<std::uint8_t, 32>> seen;
    for (int i = 0; i < 50; i++) {
        GuestE2E x(g.id);  // the real random source
        CHECK(seen.insert(x.x25519_public_key()).second);
    }
    SeqRng rg(1);
    GuestE2E a(g.id, rg, clk), b(g.id, rg, clk);
    CHECK(a.x25519_public_key() != b.x25519_public_key());
    CHECK(a.keyx() != b.keyx());
    // The restored visit is the SAME key pair (one visit), not a new one.
    auto back = GuestE2E::restore(a.save(), g.id, rg, clk);
    CHECK(back && back->x25519_public_key() == a.x25519_public_key() && back->keyx() == a.keyx());
}

template <class E>
void crash_run(E& e, Blob& disk, std::vector<std::uint64_t>& sent, std::uint8_t slot, int n) {
    for (int i = 0; i < n; i++) {
        auto p = send(e, disk, str("p"), slot);
        CHECK(p.has_value());
        if (p) sent.push_back(counter_of(*p));
    }
}

void test_crash_guest() {
    // Crash after exactly k packets, around every mark boundary; and chains of crashes.
    for (int k : {1, 2, 3, 1023, 1024, 1025, 1026, 2047, 2048, 2049, 2050, 4000}) {
        Room r;
        r.join(2);
        Blob disk;
        std::vector<std::uint64_t> sent;
        crash_run(r.g[0], disk, sent, 1, k);
        const std::uint64_t maxsent = *std::max_element(sent.begin(), sent.end());
        // "crash": everything in memory is gone, only `disk` is left.
        auto back = GuestE2E::restore(disk, r.gm[0].id, r.rng_g, r.clk);
        CHECK(back.has_value());
        if (!back) continue;
        CHECK(back->epoch() == r.g[0].epoch());
        auto p = send(*back, disk, str("after"), 1);
        CHECK(p.has_value());
        CHECK(p && counter_of(*p) > maxsent);
        // The host still opens it (same key and epoch).
        CHECK(p && r.h.open_app(*p, 1).has_value());
        sent.push_back(counter_of(*p));
        // Crash again, with no write in between: still above everything.
        crash_run(*back, disk, sent, 1, 3);
        auto back2 = GuestE2E::restore(disk, r.gm[0].id, r.rng_g, r.clk);
        CHECK(back2.has_value());
        if (!back2) continue;
        auto p2 = send(*back2, disk, str("again"), 1);
        CHECK(p2 && counter_of(*p2) > *std::max_element(sent.begin(), sent.end()));
    }
    // Random crash points over a long run: no counter is ever repeated, and the number of writes is about one per 1024 packets.
    for (std::uint64_t seed = 1; seed <= 4; seed++) {
        Room r;
        r.join(2);
        std::mt19937_64 rng(seed);
        Blob disk;
        std::optional<GuestE2E> cur;
        cur.emplace(std::move(r.g[0]));
        std::set<std::uint64_t> used;
        int writes = 0, total = 0;
        for (int i = 0; i < 20000; i++) {
            if (cur->needs_counter_mark()) writes++;
            auto p = send(*cur, disk, str("p"), 1);
            CHECK(p.has_value());
            if (!p) break;
            total++;
            CHECK(used.insert(counter_of(*p)).second);  // the counter was never sent before
            if (rng() % 500 == 0) {
                auto back = GuestE2E::restore(disk, r.gm[0].id, r.rng_g, r.clk);
                CHECK(back.has_value());
                if (!back) break;
                cur.reset();
                cur.emplace(std::move(*back));
            }
        }
        CHECK(writes < total / 1000 + 200);
    }
    // seal_app refuses (and consumes no counter) while the mark is not written; the written mark must be the saved one.
    Room r;
    r.join(2);
    GuestE2E& e = r.g[0];
    CHECK(e.needs_counter_mark());
    CHECK(!e.seal_app(str("x"), 1));
    Blob b = e.save();
    CHECK(b.mark == 1024);
    CHECK(!e.seal_app(str("x"), 1));  // saved but not yet written
    e.counter_mark_written(b.mark + 5000);  // not what was saved: ignored
    CHECK(!e.seal_app(str("x"), 1));
    e.counter_mark_written(b.mark);
    auto p1 = e.seal_app(str("x"), 1);
    CHECK(p1 && counter_of(*p1) == 1);
    CHECK(e.counter_mark_due(1025) && !e.counter_mark_due(1024));
    // A blob saved before a new epoch does not vouch for the new epoch's counters.
    Blob old = e.save();
    auto sess = r.h.rekey(r.h.guests());
    CHECK(e.on_sess(sess[0].second, r.host.kh, std::nullopt) == Status::Taken);
    e.counter_mark_written(old.mark);
    CHECK(!e.seal_app(str("x"), 1));
    CHECK(e.needs_counter_mark());
}

void test_crash_host() {
    Room r;
    r.join(2);
    Blob disk;
    std::vector<std::uint64_t> sent;
    crash_run(r.h, disk, sent, 0, 1500);
    auto back = HostE2E::restore(disk, r.host.id, r.rng_h);
    CHECK(back.has_value());
    if (!back) return;
    CHECK(back->epoch() == r.h.epoch() && back->guests().size() == 1);
    auto p = send(*back, disk, str("after"), 0);
    CHECK(p && counter_of(*p) > *std::max_element(sent.begin(), sent.end()));
    CHECK(p && r.g[0].open_app(*p, 0).has_value());
    // A restored host keeps the guest list: a resume rekey reaches the guest without a new KEYX.
    auto again = back->rekey(back->guests());
    CHECK(again.size() == 1 && r.g[0].on_sess(again[0].second, r.host.kh, std::nullopt) == Status::Taken);
}

void test_corrupt_state() {
    Room r;
    r.join(2);
    r.join(3);
    Blob d;
    CHECK(send(r.g[0], d, str("a"), 1));
    Blob gb = r.g[0].save();
    Blob hb = r.h.save();
    CHECK(GuestE2E::restore(gb, r.gm[0].id).has_value());
    CHECK(HostE2E::restore(hb, r.host.id).has_value());
    // Every flipped byte (CRC32 catches any single-byte change), every short or long length, an empty blob, the wrong role.
    for (std::size_t p = 0; p < gb.bytes.size(); p++) {
        Blob bad = gb;
        bad.bytes[p] ^= 0x01;
        CHECK(!GuestE2E::restore(bad, r.gm[0].id).has_value());
    }
    for (std::size_t p = 0; p < hb.bytes.size(); p++) {
        Blob bad = hb;
        bad.bytes[p] ^= 0x80;
        CHECK(!HostE2E::restore(bad, r.host.id).has_value());
    }
    for (std::size_t n = 0; n < gb.bytes.size(); n++) {
        Blob bad;
        bad.bytes.assign(gb.bytes.begin(), gb.bytes.begin() + n);
        CHECK(!GuestE2E::restore(bad, r.gm[0].id).has_value());
    }
    for (std::size_t n = 0; n < hb.bytes.size(); n++) {
        Blob bad;
        bad.bytes.assign(hb.bytes.begin(), hb.bytes.begin() + n);
        CHECK(!HostE2E::restore(bad, r.host.id).has_value());
    }
    Blob longer = gb;
    longer.bytes.push_back(0);
    CHECK(!GuestE2E::restore(longer, r.gm[0].id).has_value());
    CHECK(!GuestE2E::restore(hb, r.gm[0].id).has_value());
    CHECK(!HostE2E::restore(gb, r.host.id).has_value());
    // A valid CRC over an inconsistent body (hand-made: session flag set with epoch 0) is refused too.
    Blob cons = gb;
    cons.bytes[6] = cons.bytes[7] = cons.bytes[8] = cons.bytes[9] = 0;  // epoch 0 but has_session = 1
    recrc(cons);
    CHECK(!GuestE2E::restore(cons, r.gm[0].id).has_value());
    // The unmodified blob with a recomputed CRC still restores (the CRC routine here matches the implementation's), so each
    // refusal below comes from the field it edits, not from a bad checksum.
    Blob same = gb;
    recrc(same);
    CHECK(same.bytes == gb.bytes);
    CHECK(GuestE2E::restore(same, r.gm[0].id).has_value());
    auto edited = [&](const Blob& base, std::size_t off, std::uint8_t v) {
        Blob e = base;
        e.bytes[off] = v;
        recrc(e);
        return e;
    };
    CHECK(!GuestE2E::restore(edited(gb, 4, 2), r.gm[0].id));                // wrong version
    CHECK(!GuestE2E::restore(edited(gb, 3, '3'), r.gm[0].id));              // wrong magic
    CHECK(!GuestE2E::restore(edited(gb, 5, 3), r.gm[0].id));                // unknown role
    CHECK(!GuestE2E::restore(edited(gb, 5, 2), r.gm[0].id));                // host role in a guest blob
    CHECK(!GuestE2E::restore(edited(gb, 10, 2), r.gm[0].id));               // has_session neither 0 nor 1
    CHECK(!HostE2E::restore(edited(hb, 4, 2), r.host.id));
    CHECK(!HostE2E::restore(edited(hb, 0, 'X'), r.host.id));
    CHECK(!HostE2E::restore(edited(hb, 5, 1), r.host.id));
    CHECK(!HostE2E::restore(edited(hb, 51, 99), r.host.id));                // guest count over the limit and the length
    CHECK(HostE2E::restore(edited(hb, 4, 1), r.host.id).has_value());       // an untouched field with a fresh CRC restores
    // A blob with no session but a nonzero mark is inconsistent.
    GuestE2E nos(r.gm[0].id);
    Blob nb = nos.save();
    CHECK(GuestE2E::restore(nb, r.gm[0].id).has_value());
    nb.bytes[50] = 1;  // low byte of the mark
    recrc(nb);
    CHECK(!GuestE2E::restore(nb, r.gm[0].id).has_value());
}

void test_host_restart() {
    SeqRng hr(1), gr(2);
    FakeClock clk;
    Member h = member(1), ga = member(2), gb = member(3);
    // Two guests that held epochs 7 and 9 of the old host.
    HostE2E old(h.id, 6, hr);
    GuestE2E a(ga.id, gr, clk), b(gb.id, gr, clk);
    Bytes sa = old.on_keyx(a.keyx(), 1, ga.kh, std::nullopt);  // epoch 7
    CHECK(a.on_sess(sa, h.kh, std::nullopt) == Status::Taken && a.epoch() == 7);
    old.on_keyx(b.keyx(), 2, gb.kh, std::nullopt);             // epoch 8 for b
    CHECK(old.take_other_sess().size() == 1);
    CHECK(old.epoch() == 8);
    auto more = old.rekey(old.guests());
    CHECK(more.size() == 2 && old.epoch() == 9);
    CHECK(b.on_sess(more[1].second, h.kh, std::nullopt) == Status::Taken && b.epoch() == 9);
    CHECK(a.on_sess(more[0].second, h.kh, std::nullopt) == Status::Taken);
    // The host lost everything. It reads the cleartext epochs of the guests' APP packets.
    HostE2E fresh(h.id, 0, hr);
    Blob d;
    CHECK(!fresh.has_session());
    auto pa = send(a, d, str("x"), 1);
    auto pb = send(b, d, str("x"), 2);
    CHECK(pa && pb);
    auto epoch_of = [](const Bytes& p) { return std::uint32_t(p[1]) << 24 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 8 | p[4]; };
    CHECK(fresh.note_guest_epoch(epoch_of(*pa)) == 9);
    CHECK(fresh.note_guest_epoch(epoch_of(*pb)) == 9);
    CHECK(!fresh.open_app(*pa, 1));  // no key
    // A guest naming 2^32 - 1 is ignored; so is one just above the 2^16 jump; exactly 2^16 above is taken.
    CHECK(fresh.note_guest_epoch(0xFFFFFFFFu) == 9);
    CHECK(fresh.note_guest_epoch(65537) == 9);
    CHECK(fresh.note_guest_epoch(5) == 9);  // lower: no change
    // The bound is a FIXED base + 2^16 (base 0 here), not relative to what guests already named: exactly 2^16 is taken, and a
    // second near-limit jump, or any other value above the fixed limit, is refused however often it is tried.
    CHECK(fresh.note_guest_epoch(65536) == 65536);
    CHECK(fresh.note_guest_epoch(65536 + 65536) == 65536);
    CHECK(fresh.note_guest_epoch(65537) == 65536);
    for (int i = 0; i < 100; i++) CHECK(fresh.note_guest_epoch(65536 + 1 + 65000u * (i + 1)) == 65536);
    CHECK(fresh.note_guest_epoch(0xFFFFFFFFu) == 65536);
    // With a persisted last epoch the base is that epoch.
    HostE2E based(h.id, 1000, hr);
    CHECK(based.note_guest_epoch(1000 + 65537) == 1000);
    CHECK(based.note_guest_epoch(1000 + 65536) == 1000 + 65536);
    CHECK(based.note_guest_epoch(1000 + 65536 + 65536) == 1000 + 65536);
    HostE2E fresh2(h.id, 0, hr);
    fresh2.note_guest_epoch(epoch_of(*pa));
    // New key, epoch above everything the guests hold.
    Bytes s1 = fresh2.on_keyx(a.keyx(), 1, ga.kh, std::nullopt);
    CHECK(!s1.empty() && fresh2.epoch() == 10);
    CHECK(a.on_sess(s1, h.kh, std::nullopt) == Status::Taken && a.epoch() == 10);
    // The host's own persisted epoch is also respected: one above it even when the guests' are lower.
    HostE2E persisted(h.id, 40, hr);
    persisted.note_guest_epoch(3);
    GuestE2E c(member(4).id, gr, clk);
    persisted.on_keyx(c.keyx(), 1, member(4).kh, std::nullopt);
    CHECK(persisted.epoch() == 41);
    // A host restarted with a LOWER epoch than a guest holds: the guest drops the SESS (strictly newer only).
    HostE2E low(h.id, 0, hr);
    GuestE2E d2(member(5).id, gr, clk);
    Bytes lows = low.on_keyx(d2.keyx(), 1, member(5).kh, std::nullopt);
    CHECK(d2.on_sess(lows, h.kh, std::nullopt) == Status::Taken && d2.epoch() == 1);
    Bytes ahead = HostE2E(h.id, 20, hr).on_keyx(d2.keyx(), 1, member(5).kh, std::nullopt);
    CHECK(d2.on_sess(ahead, h.kh, std::nullopt) == Status::Taken && d2.epoch() == 21);
    CHECK(d2.on_sess(lows, h.kh, std::nullopt) == Status::Ignored && d2.epoch() == 21);
    // The last epoch: usable once, then the host cannot rekey and says so.
    HostE2E last(h.id, 0xFFFFFFFEu, hr);
    CHECK(!last.cannot_rekey());
    GuestE2E e(member(6).id, gr, clk);
    Status st;
    Bytes sl = last.on_keyx(e.keyx(), 1, member(6).kh, std::nullopt, &st);
    CHECK(st == Status::Taken && last.epoch() == 0xFFFFFFFFu);
    CHECK(e.on_sess(sl, h.kh, std::nullopt) == Status::Taken && e.epoch() == 0xFFFFFFFFu);
    CHECK(last.cannot_rekey());
    CHECK(last.rekey(last.guests()).empty());
    CHECK(last.epoch() == 0xFFFFFFFFu && last.has_session());
    GuestE2E e2(member(8).id, gr, clk);
    CHECK(last.on_keyx(e2.keyx(), 2, member(8).kh, std::nullopt, &st).empty() && st == Status::CannotRekey);
    CHECK(last.guests().size() == 1);
    // A host that never held a session at 2^32 - 1 either.
    HostE2E top(h.id, 0xFFFFFFFFu, hr);
    CHECK(top.cannot_rekey());
    CHECK(top.on_keyx(e2.keyx(), 2, member(8).kh, std::nullopt, &st).empty() && st == Status::CannotRekey);
    // The nonce at the last epoch is still not reused: the existing session still works.
    Blob dl;
    auto pl = send(last, dl, str("last"), 0);
    CHECK(pl && e.open_app(*pl, 0).has_value());
}

void test_slot_guards() {
    Room r;
    r.join(2);
    Blob d;
    // A guest never seals under slot 0 (the host's nonce space), whatever the relay's WELCOME claimed; nothing is consumed.
    r.g[0].counter_mark_written(r.g[0].save().mark);
    CHECK(!r.g[0].seal_app(str("x"), 0));
    auto first = r.g[0].seal_app(str("x"), 1);
    CHECK(first && counter_of(*first) == 1);
    // The host seals only under slot 0.
    r.h.counter_mark_written(r.h.save().mark);
    CHECK(!r.h.seal_app(str("x"), 1));
    CHECK(!r.h.seal_app(str("x"), 255));
    auto hp = r.h.seal_app(str("x"));
    CHECK(hp && counter_of(*hp) == 1);
    CHECK(r.g[0].open_app(*hp, 0).has_value());
    // The host never opens a packet claiming slot 0 (its own, reflected), even one it really sealed.
    CHECK(!r.h.open_app(*hp, 0));
    (void)d;
}

void test_membership() {
    Room r;
    r.join(2);
    r.join(3);
    r.join(4);
    Blob d;
    // Everybody talks in the current epoch.
    auto p0 = send(r.h, d, str("before"), 0);
    CHECK(p0);
    for (auto& g : r.g) CHECK(g.open_app(*p0, 0).has_value());
    auto q = send(r.g[1], d, str("from2"), 2);
    CHECK(q && r.h.open_app(*q, 2).has_value());
    // Guest 3 (slot 3) is kicked: the host rekeys for the others only.
    std::vector<GuestInfo> rest;
    for (auto& gi : r.h.guests())
        if (gi.slot != 3) rest.push_back(gi);
    const std::uint32_t before = r.h.epoch();
    auto sess = r.h.rekey(rest);
    CHECK(sess.size() == 2 && r.h.epoch() == before + 1);
    for (auto& [slot, body] : sess) CHECK(slot != 3 && r.g[slot - 1].on_sess(body, r.host.kh, std::nullopt) == Status::Taken);
    CHECK(r.h.guests().size() == 2);
    auto fresh = send(r.h, d, str("after"), 0);
    CHECK(fresh);
    CHECK(r.g[0].open_app(*fresh, 0).has_value());
    CHECK(r.g[1].open_app(*fresh, 0).has_value());
    CHECK(!r.g[2].open_app(*fresh, 0));  // the kicked guest cannot open it
    // ... nor can it open the others' packets, and its own (old key) packets are not accepted by the host.
    auto fg = send(r.g[0], d, str("g1 after"), 1);
    CHECK(fg && !r.g[2].open_app(*fg, 1));
    auto kicked = send(r.g[2], d, str("kicked"), 3);
    CHECK(kicked && !r.h.open_app(*kicked, 3) && !r.g[0].open_app(*kicked, 3));
    // Even holding the old session key it cannot read the new epoch: forge with its (stale) epoch+1 is still wrong key.
    // A guest that left and one that re-attaches (a resume): the host sends a new epoch to every guest again.
    auto again = r.h.rekey(r.h.guests());
    CHECK(again.size() == 2 && r.h.epoch() == before + 2);
    for (auto& [slot, body] : again) CHECK(r.g[slot - 1].on_sess(body, r.host.kh, std::nullopt) == Status::Taken);
    // The old epoch's packets are dropped after the switch.
    CHECK(!r.g[0].open_app(*fresh, 0));
    // forget() removes a guest from later rekeys.
    r.h.forget(1);
    CHECK(r.h.rekey(r.h.guests()).size() == 1);
}

void test_needs_rejoin() {
    Room r;
    SeqRng gr(3);
    FakeClock& clk = r.clk;
    Member gm = member(2);
    GuestE2E g(gm.id, gr, clk);
    CHECK(!g.needs_rejoin(1000 + 999999));  // no KEYX yet: nothing to wait for
    clk.t = 5000;
    g.keyx();
    CHECK(!g.needs_rejoin(5000));
    CHECK(!g.needs_rejoin(5000 + 9999));
    CHECK(g.needs_rejoin(5000 + 10000));
    // A second KEYX (after a RESUME) does not extend the wait.
    clk.t = 9000;
    g.keyx();
    CHECK(g.needs_rejoin(5000 + 10000));
    // A usable SESS ends it.
    HostE2E h(r.host.id, 0, r.rng_h);
    Bytes s = h.on_keyx(g.keyx(), 1, gm.kh, std::nullopt);
    CHECK(g.on_sess(s, r.host.kh, std::nullopt) == Status::Taken);
    CHECK(!g.needs_rejoin(5000 + 1000000));
    // A restarted host whose epoch is lower: its (authentic) SESS is not taken; after ~10 s the guest rejoins.
    r.join(3);
    r.join(4);
    r.join(5);
    GuestE2E& adv = r.g[2];  // epoch 4 now
    CHECK(adv.epoch() >= 3);
    HostE2E lowhost(r.host.id, 0, r.rng_h);
    Bytes ls = lowhost.on_keyx(adv.keyx(), 3, r.gm[2].kh, std::nullopt);
    clk.t = 100000;
    CHECK(adv.on_sess(ls, r.host.kh, std::nullopt) == Status::Ignored);
    CHECK(!adv.needs_rejoin(100000 + 9999));
    CHECK(adv.needs_rejoin(100000 + 10000));
    // Any packet that opens clears it (the session is alive after all).
    Blob d;
    auto live = send(r.h, d, str("alive"), 0);
    CHECK(live && adv.open_app(*live, 0).has_value());
    CHECK(!adv.needs_rejoin(100000 + 50000));
    // A SESS taken clears it too; an APP of a newer epoch that we hold no key for starts it.
    auto sess = r.h.rekey(r.h.guests());
    for (auto& [slot, body] : sess)
        if (slot == 1) CHECK(r.g[0].on_sess(body, r.host.kh, std::nullopt) == Status::Taken);
    auto future = send(r.h, d, str("newer"), 0);  // epoch ahead of guest 3, which missed its SESS
    CHECK(future);
    clk.t = 200000;
    CHECK(!adv.open_app(*future, 0));
    CHECK(!adv.needs_rejoin(200000 + 9999));
    CHECK(adv.needs_rejoin(200000 + 10000));
    for (auto& [slot, body] : sess)
        if (slot == 3) CHECK(adv.on_sess(body, r.host.kh, std::nullopt) == Status::Taken);
    CHECK(!adv.needs_rejoin(200000 + 50000));
    // An old-epoch straggler (an epoch below ours) does not start the timer.
    CHECK(!adv.open_app(*live, 0));
    CHECK(!adv.needs_rejoin(200000 + 50000));
}

}  // namespace

int main() {
    if (!crypto_init()) {
        std::fprintf(stderr, "crypto_init failed\n");
        return 1;
    }
    test_vector();
    test_ordered_exchange();
    test_window_model();
    test_sess_rules();
    test_keyx_rules();
    test_fresh_keys();
    test_crash_guest();
    test_crash_host();
    test_corrupt_state();
    test_host_restart();
    test_slot_guards();
    test_membership();
    test_needs_rejoin();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("online_e2e: ok");
    return 0;
}
