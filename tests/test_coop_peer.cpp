// What a peer can send reaches: netplay's Host and Client, the seamless mail handlers' checks (game/src/coop_peer.cpp),
// the package of a shared dungeon and the turn messages (coop_run.cpp, over a fake guest memory). Fixed checks of the
// bounds, then random and mutated bytes with fixed seeds: nothing may crash or grow without end. Run it under
// AddressSanitizer and UBSan too (-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined) to see what a plain run does not.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "coop.hpp"
#include "coop_peer.hpp"
#include "netplay.hpp"
#include "ntr/recomp.h"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

// ---- the guest the run code writes into: a sparse memory, calls that do nothing ----
namespace {
std::unordered_map<uint32_t, uint8_t> memory;
uint32_t rd(uint32_t a, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i)
        if (const auto it = memory.find(a + uint32_t(i)); it != memory.end()) v |= uint32_t(it->second) << (8 * i);
    return v;
}
void wr(uint32_t a, uint32_t v, int n) {
    for (int i = 0; i < n; ++i) memory[a + uint32_t(i)] = uint8_t(v >> (8 * i));
}
}  // namespace
extern "C" {
uint32_t ntr_read32_slow(NtrCpu*, uint32_t a) { return rd(a, 4); }
uint32_t ntr_read16_slow(NtrCpu*, uint32_t a) { return rd(a, 2); }
uint32_t ntr_read8_slow(NtrCpu*, uint32_t a) { return rd(a, 1); }
void ntr_write32_slow(NtrCpu*, uint32_t a, uint32_t v) { wr(a, v, 4); }
void ntr_write16_slow(NtrCpu*, uint32_t a, uint32_t v) { wr(a, v, 2); }
void ntr_write8_slow(NtrCpu*, uint32_t a, uint32_t v) { wr(a, v, 1); }
void ntr_call(NtrCpu*, uint32_t) {}
}
namespace cfie {
bool coop = true, seamless = true;
int coop_view = 0;
std::atomic<int> coop_acting_slot{-1};
}  // namespace cfie
namespace coop {
int owner(NtrCpu*, uint32_t) { return 1; }
}  // namespace coop

namespace {
using netplay::Bytes;

struct Rand {
    uint64_t s;
    uint32_t next() {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        return uint32_t(s >> 16);
    }
    uint32_t below(uint32_t n) { return next() % n; }
    Bytes bytes(size_t n) {
        Bytes b(n);
        for (auto& v : b) v = uint8_t(next());
        return b;
    }
    // A few bytes changed, cut off or grown.
    Bytes mutate(Bytes b) {
        for (int i = int(below(4)); i >= 0; --i) {
            const uint32_t how = below(8);
            if (how == 0 && !b.empty()) b.resize(below(uint32_t(b.size())));
            else if (how == 1) b.resize(b.size() + below(40), uint8_t(next()));
            else if (how == 2 && b.size() >= 4) {
                const size_t at = below(uint32_t(b.size() - 3));
                const uint32_t v = below(2) ? 0xFFFFFFFFu : below(5000);
                for (int k = 0; k < 4; ++k) b[at + size_t(k)] = uint8_t(v >> (24 - 8 * k));
            } else if (!b.empty()) b[below(uint32_t(b.size()))] = uint8_t(next());
        }
        return b;
    }
};

// Netplay's wire format, written here to make messages a real peer never would (netplay.cpp: big-endian).
struct Msg {
    Bytes b;
    explicit Msg(uint8_t type) { b.push_back(type); }
    Msg& u8(uint32_t v) { return b.push_back(uint8_t(v)), *this; }
    Msg& u16(uint32_t v) { return u8(v >> 8).u8(v); }
    Msg& u32(uint32_t v) { return u16(v >> 16).u16(v); }
    Msg& u64(uint64_t v) { return u32(uint32_t(v >> 32)).u32(uint32_t(v)); }
    Msg& blob(const Bytes& v) {
        u32(uint32_t(v.size()));
        b.insert(b.end(), v.begin(), v.end());
        return *this;
    }
    Msg& str(const std::string& s) { return blob(Bytes(s.begin(), s.end())); }
    Msg& pad(uint32_t ax, uint32_t analog) { return u32(1).u32(1).u8(0).u16(0).u16(0).u32(ax).u32(0).u8(analog); }
};
enum : uint8_t { kHello = 1, kWelcome, kRefuse, kReady, kInput, kFrame, kPlayed, kHash, kDesync, kBye, kMail, kRoster };

// A message of a random kind: well formed, then (mostly) damaged.
Bytes random_message(Rand& r) {
    const uint8_t type = uint8_t(r.below(14));
    Msg m(type);
    switch (type) {
    case kHello: m.u16(netplay::kProtocol).str("game"); break;
    case kWelcome: m.u8(r.below(6)).str("language=1 coop=1").blob(r.bytes(r.below(64))).blob(r.bytes(r.below(64))); break;
    case kRefuse: m.str("no"); break;
    case kReady: m.blob(r.bytes(r.below(2) ? 0x68 : r.below(300))); break;
    case kInput: m.pad(r.next(), r.below(256)); break;
    case kFrame:
        m.u64(r.below(100)).pad(r.next(), r.below(256)).u8(r.below(4));
        for (int i = 0; i < 3; ++i) m.str("levelup 5");
        break;
    case kPlayed: m.u64(r.below(100)); break;
    case kHash: m.u64(r.below(100)).u64(r.next()); break;
    case kDesync: m.u64(r.below(100)); break;
    case kMail: m.u8(r.below(2) ? netplay::kEveryone : r.below(6)).u8(r.below(6)).blob(r.bytes(r.below(2000))); break;
    case kRoster: m.u8(r.below(256)); break;
    default: break;
    }
    return r.below(3) ? r.mutate(m.b) : m.b;
}

// One end of a link that says whatever it likes, to a Host or a Client.
struct Peer {
    netplay::Link link;
    void to(netplay::Host& h, uint64_t now, Rand* damage = nullptr) {
        for (Bytes& d : link.flush(now)) {
            if (damage && !damage->below(8)) d = damage->mutate(d);
            h.receive(1, d.data(), d.size(), now);
        }
        for (auto& [id, d] : h.flush(now)) link.receive(d.data(), d.size(), now);
        Bytes m;
        while (link.take(m)) {}
    }
    void to(netplay::Client& c, uint64_t now, Rand* damage = nullptr) {
        for (Bytes& d : c.flush(now)) link.receive(d.data(), d.size(), now);
        for (Bytes& d : link.flush(now)) {
            if (damage && !damage->below(8)) d = damage->mutate(d);
            c.receive(d.data(), d.size(), now);
        }
        Bytes m;
        while (link.take(m)) {}
    }
};

void test_host_clamps_and_bounds() {
    netplay::Host h("game", {});
    Peer p;
    p.link.send(Msg(kHello).u16(netplay::kProtocol).str("game").b);
    const uint32_t nan = 0x7FC00000u, huge = 0x7F000000u;
    p.link.send(Msg(kInput).pad(nan, 200).b);
    p.link.send(Msg(kInput).pad(huge, 2).b);
    uint64_t now = 1;
    for (int i = 0; i < 4; ++i) p.to(h, now += 20);
    netplay::Pad pad;
    CHECK(h.pad(1, pad));
    CHECK(pad.ax == 0 && pad.analog == 0);
    CHECK(h.pad(1, pad));
    CHECK(pad.ax == 1 && pad.analog == 2);
    // mail nobody takes does not pile up without end
    const Bytes big(400 * 1024, 7);
    for (int i = 0; i < 40; ++i) p.link.send(Msg(kMail).u8(0).u8(1).blob(big).b);
    for (int i = 0; i < 20000 && !p.link.idle(); ++i) p.to(h, now += 20);
    CHECK(p.link.idle());
    netplay::Mail mail;
    size_t held = 0;
    while (h.take_mail(mail)) held += mail.data.size();
    CHECK(held > 0 && held <= netplay::kMaxQueuedMailBytes);
    p.link.send(Msg(kMail).u8(0).u8(1).blob(big).b);  // (taken: there is room again)
    for (int i = 0; i < 2000 && !p.link.idle(); ++i) p.to(h, now += 20);
    CHECK(h.take_mail(mail) && mail.data == big);
}

void fuzz_netplay() {
    size_t pads = 0, mails = 0, frames = 0;  // (that the handlers were reached at all)
    for (uint64_t seed = 1; seed <= 300; ++seed) {
        Rand r{seed * 0x9E3779B97F4A7C15ull};
        netplay::Start start;
        start.require = "coop=1";
        netplay::Host h("game", start);
        netplay::Client c("game");
        Peer to_host, to_client;
        to_host.link.send(Msg(kHello).u16(netplay::kProtocol).str("game").b);
        uint64_t now = 1;
        for (int i = 0; i < 40; ++i) {
            if (!h.guests()) {  // (refused or gone: a new guest takes the seat)
                to_host = Peer{};
                to_host.link.send(Msg(kHello).u16(netplay::kProtocol).str("game").b);
            }
            to_host.link.send(random_message(r));
            to_client.link.send(random_message(r));
            to_host.to(h, now += 20, seed % 2 ? &r : nullptr);
            to_client.to(c, now += 20, seed % 3 ? &r : nullptr);
            netplay::Pad pad;
            for (int s = 1; s < 4; ++s)
                if (h.pad(s, pad)) {
                    pads += pad.held != 0;
                    CHECK(std::fabs(pad.ax) <= 1 && std::fabs(pad.ay) <= 1 && pad.analog <= 2);
                }
            netplay::Frame frame;
            while (c.take(frame)) {
                ++frames;
                CHECK(std::fabs(frame.input.ax) <= 1 && frame.input.analog <= 2);
            }
            netplay::Mail mail;
            while (h.take_mail(mail) || c.take_mail(mail)) ++mails, coop::peer::mail_ok(mail.data);
            h.can_advance();
            h.hash(uint64_t(i), r.next());
            h.send({.number = uint64_t(i), .input = {}, .steps = {}});
        }
        for (int i = 0; i < 100; ++i) {  // and bytes that are no message at all
            Bytes d = r.bytes(r.below(1300));
            h.receive(r.below(5), d.data(), d.size(), now);
            c.receive(d.data(), d.size(), now);
        }
    }
    std::printf("netplay fuzz: %zu pads, %zu mails, %zu frames\n", pads, mails, frames);
    CHECK(pads > 100 && mails > 100 && frames > 100);
}

Bytes character() {
    Bytes e(coop::kCharacter, 0);
    e[0] = 1, e[2] = 20, e[0xC] = 25;
    return e;
}
Bytes package_body() {
    Bytes m{2, 1};
    for (int i = 0; i < 3; ++i) {
        const Bytes e = i == 0 ? character() : Bytes(coop::kCharacter, 0);
        m.insert(m.end(), e.begin(), e.end());
    }
    const std::string settings = "language=1 coop=1";
    m.push_back(uint8_t(settings.size())), m.push_back(0);
    m.insert(m.end(), settings.begin(), settings.end());
    Bytes state(coop::run::kPackageSize, 0);
    state[0] = 3;
    m.insert(m.end(), state.begin(), state.end());
    return m;
}
Bytes mail(char kind, const Bytes& body) {
    Bytes m{uint8_t(kind)};
    m.insert(m.end(), body.begin(), body.end());
    return m;
}

void test_mail_and_package_bounds() {
    using coop::peer::mail_ok;
    const auto p = coop::peer::parse_package(package_body());
    CHECK(p && p->players == 2 && p->yours == 1 && p->settings == "language=1 coop=1" && p->state.size() == coop::run::kPackageSize);
    CHECK(p && p->characters[0] == character());
    Bytes bad = package_body();
    bad[0] = 5;
    CHECK(!coop::peer::parse_package(bad));
    bad = package_body(), bad[1] = 2;  // a place that is not in the run
    CHECK(!coop::peer::parse_package(bad));
    bad = package_body(), bad.pop_back();
    CHECK(!coop::peer::parse_package(bad));
    bad = package_body(), bad.push_back(0);
    CHECK(!coop::peer::parse_package(bad));
    bad = package_body(), bad[bad.size() - coop::run::kPackageSize + 1] = 1;  // dungeon 259
    CHECK(!coop::peer::parse_package(bad));
    CHECK(mail_ok(mail('K', package_body())));
    CHECK(mail_ok(mail('V', {3, 0, 1})) && !mail_ok(mail('V', {0, 1, 0})) && !mail_ok(mail('V', {3, 0})));
    CHECK(mail_ok(mail('A', {0})) && !mail_ok(mail('A', {})));
    Bytes answer{1};
    const Bytes own = character();
    answer.insert(answer.end(), own.begin(), own.end());
    CHECK(mail_ok(mail('A', answer)));
    answer[1 + 2] = 101;  // level
    CHECK(!mail_ok(mail('A', answer)));
    CHECK(mail_ok(mail('N', Bytes(netplay::kMaxReceive, 0))) && !mail_ok(mail('N', Bytes(netplay::kMaxReceive + 1, 0))));
    Bytes presence(15, 0);
    presence[1] = 25;
    CHECK(mail_ok(mail('P', presence)));
    presence[2] = 0x10;  // species 4121
    CHECK(!mail_ok(mail('P', presence)));
    presence[2] = 0, presence[10] = 0x7F;  // x far outside any map
    CHECK(!mail_ok(mail('P', presence)));
    CHECK(!mail_ok({}) && !mail_ok(mail('Z', {1, 2, 3})));
}

void test_progress_bounds() {
    using coop::peer::progress_ok;
    const Bytes now = character(), brought = character();
    const Bytes item{1, 0, 5, 0, 70, 0};
    CHECK(progress_ok(now, brought, item) && progress_ok(now, brought, {}));
    const auto with = [](Bytes b, size_t at, uint32_t v, int n) {
        for (int i = 0; i < n; ++i) b[at + size_t(i)] = uint8_t(v >> (8 * i));
        return b;
    };
    CHECK(!progress_ok(with(now, 0xC, 26, 2), brought, item));  // another Pokemon than was brought
    CHECK(!progress_ok(with(now, 2, 101, 1), brought, item));
    CHECK(!progress_ok(with(now, 6, 1000, 2), brought, item));          // IQ
    CHECK(!progress_ok(with(now, 0x10, 1000, 2), brought, item));       // HP
    CHECK(!progress_ok(with(now, 0x18, 100000000, 4), brought, item));  // experience
    CHECK(!progress_ok(with(with(now, 0x1C, 1, 1), 0x20, 559, 2), brought, item));  // a move that does not exist
    CHECK(!progress_ok(Bytes(coop::kCharacter - 1, 1), brought, item));
    CHECK(!progress_ok(now, brought, Bytes(item.begin(), item.begin() + 5)));
    CHECK(!progress_ok(now, brought, with(item, 4, 1400, 2)));
    CHECK(!progress_ok(now, brought, with(item, 4, 0, 2)));
    // The quantity of a treasure box is the item inside (ITEM_VULPIX_TAG is 1000, exclusive items go up to 1399).
    CHECK(progress_ok(now, brought, with(item, 2, 1000, 2)) && progress_ok(now, brought, with(item, 2, 1399, 2)));
    CHECK(progress_ok(now, brought, with(item, 4, 1399, 2)));
    CHECK(!progress_ok(now, brought, with(item, 2, 1400, 2)));
    // Everything at the most the game stores.
    Bytes most = with(with(with(with(now, 2, 100, 1), 6, 999, 2), 0x10, 999, 2), 0x18, 9999999, 4);
    most = with(with(most, 0x1C, 1, 1), 0x20, 558, 2);
    CHECK(progress_ok(most, brought, item));
    CHECK(!progress_ok(now, brought, with(item, 0, 0, 1)));
    Bytes many;
    for (int i = 0; i < 4097; ++i) many.insert(many.end(), item.begin(), item.end());
    CHECK(progress_ok(now, brought, many));  // items wait while the bag is full, session after session
    many.clear();
    for (int i = 0; i < 65537; ++i) many.insert(many.end(), item.begin(), item.end());
    CHECK(!progress_ok(now, brought, many));
}

void fuzz_parsers() {
    Rand r{12345};
    const Bytes package = mail('K', package_body());
    for (int i = 0; i < 3000; ++i) {
        Bytes m = i % 2 ? r.mutate(package) : r.bytes(r.below(200));
        if (i % 4 == 0 && !m.empty()) m[0] = "NCVAKP"[r.below(6)];
        coop::peer::mail_ok(m);
        if (const auto p = coop::peer::parse_package(Bytes(m.begin() + (m.empty() ? 0 : 1), m.end())))
            CHECK(p->yours >= 1 && p->yours < p->players && p->players <= 4 && p->state.size() == coop::run::kPackageSize);
        const Bytes a = r.below(2) ? r.mutate(character()) : r.bytes(coop::kCharacter);
        coop::peer::progress_ok(a, character(), r.bytes(6 * r.below(5)));
        coop::character_ok(a);
    }
}

// The run code takes the starter's package and the others' turns: any bytes of the right shape may arrive.
void fuzz_run() {
    std::vector<uint8_t*> pages(1u << (32 - NTR_PAGE_SHIFT), nullptr);
    NtrCpu cpu{};
    cpu.read_pages = pages.data();
    cpu.write_pages = pages.data();
    NtrCpu* c = &cpu;
    Rand r{777};
    for (int round = 0; round < 40; ++round) {
        memory.clear();
        for (const uint32_t at : {0x020B138Cu, 0x020AFF70u, 0x02354138u, 0x0235415Cu}) wr(at, 0x02100000u + r.below(0x1000) * 4, 4);
        Bytes state = r.below(4) ? Bytes(coop::run::kPackageSize, 0) : r.bytes(r.below(100));
        if (state.size() == coop::run::kPackageSize) {
            for (int i = 0; i < 200; ++i) state[r.below(uint32_t(state.size()))] = uint8_t(r.next());
            if (r.below(2)) state[1] = 0, state[6 + 0xD] = 0;
        }
        const uint8_t own[4] = {0, 0, 0, 0};
        uint8_t theirs[4];
        coop::run::story_step(state, own);
        coop::run::story_visit(state, theirs);
        const bool joined = coop::run::join(state, r.below(2) != 0);
        CHECK(!joined || (state.size() == coop::run::kPackageSize && state[1] == 0));
        coop::run::ground_frame(c);
        cpu.r[0] = 0x02200000;
        coop::run::dungeon_begins(c);

        coop::turns::start(0, 0b1110);
        std::vector<uint8_t> turn;
        size_t size = 0;
        for (size_t n = 1; n < 1100 && !size; ++n) {  // (the one size receive takes)
            Bytes probe(n, 0);
            probe[0] = 1;  // (turn 1: the next one)
            coop::turns::receive(probe);
            uint8_t cheats = 0;
            memory[0x02354138] = 0;
            if (coop::turns::arrived(c, cheats) != 0) size = n;
        }
        CHECK(size > 0);
        for (int i = 0; i < 600 && size; ++i) {
            Bytes m = r.bytes(r.below(3) ? size : r.below(uint32_t(size + 20)));
            if (m.size() >= 6 && r.below(2)) m[0] = uint8_t(1 + r.below(3)), m[1] = m[2] = m[3] = 0;  // (a turn that is due)
            coop::turns::receive(m);
            uint8_t cheats = 0;
            if (i % 3 == 0) coop::turns::cheat(cheats);
            if (coop::turns::arrived(c, cheats) == 1) coop::turns::write(c);
        }
        coop::turns::stop();
        coop::run::cancel();
        coop::run::dungeon_ends(c, 0x02200000);
    }
}
}  // namespace

int main() {
    test_host_clamps_and_bounds();
    test_mail_and_package_bounds();
    test_progress_bounds();
    fuzz_netplay();
    fuzz_parsers();
    fuzz_run();
    if (failures) std::fprintf(stderr, "%d failures\n", failures);
    return failures ? 1 : 0;
}
