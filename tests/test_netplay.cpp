// Co-op netplay core (game/src/netplay.cpp) over a fake network that loses, doubles and reorders datagrams: join and
// refusal, the start data, the ordered input stream, no press lost, the host's flow control, the state-hash check.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>

#include "netplay.hpp"
#include "netplay_session.hpp"
#include "online_play.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using netplay::Bytes;

namespace {

// Datagrams on their way, with a delay of 20-60 ms (so they overtake each other).
struct Net {
    struct Packet {
        std::uint64_t at;
        std::uint64_t from;  // 0: the host
        std::uint64_t to;
        Bytes data;
    };
    std::vector<Packet> packets;
    std::mt19937 rng{1234};
    int loss = 0;  // percent
    std::uint64_t now = 1000;

    void put(std::uint64_t from, std::uint64_t to, const Bytes& d) {
        CHECK(d.size() <= netplay::kMaxDatagram);
        const int copies = int(rng() % 100) < loss ? 0 : (rng() % 100 < unsigned(loss) / 2 ? 2 : 1);
        for (int i = 0; i < copies; i++) packets.push_back({now + 20 + rng() % 40, from, to, d});
    }
};

struct Session {
    Net net;
    netplay::Host host;
    std::vector<netplay::Client> clients;  // peer id = index + 1
    std::vector<bool> cut;

    explicit Session(netplay::Start start) : host("rev1 crc", std::move(start)) {}
    void join(const std::string& game = "rev1 crc") {
        clients.emplace_back(game);
        cut.push_back(false);
    }
    // 5 ms of network.
    void step() {
        net.now += 5;
        for (std::size_t i = 0; i < net.packets.size();) {
            if (net.packets[i].at > net.now) {
                i++;
                continue;
            }
            const Net::Packet p = net.packets[i];
            net.packets.erase(net.packets.begin() + std::ptrdiff_t(i));
            if (p.to == 0)
                host.receive(p.from, p.data.data(), p.data.size(), net.now);
            else
                clients[p.to - 1].receive(p.data.data(), p.data.size(), net.now);
        }
        for (auto& [peer, d] : host.flush(net.now))
            if (!cut[peer - 1]) net.put(0, peer, d);
        for (std::size_t i = 0; i < clients.size(); i++)
            for (const Bytes& d : clients[i].flush(net.now))
                if (!cut[i]) net.put(i + 1, 0, d);
    }
    template <class F>
    bool until(F done, int steps = 4000) {
        for (int i = 0; i < steps; i++) {
            if (done()) return true;
            step();
        }
        return done();
    }
};

netplay::Start start_data() {
    netplay::Start s;
    s.require = "# require wide=40 coop=1";
    s.save.resize(128 * 1024);
    for (std::size_t i = 0; i < s.save.size(); i++) s.save[i] = std::uint8_t(i * 7 + i / 256);
    s.console = {1, 2, 3, 4};
    return s;
}

void join_and_start(int loss) {
    Session s(start_data());
    s.net.loss = loss;
    s.join();
    s.join();
    CHECK(s.until([&] { return s.clients[0].start() && s.clients[1].start(); }));
    if (!s.clients[0].start() || !s.clients[1].start()) return;
    CHECK(s.host.guests() == 2);
    CHECK(s.clients[0].slot() != s.clients[1].slot());
    CHECK(s.clients[0].start()->save == start_data().save);
    CHECK(s.clients[0].start()->require == start_data().require);
    CHECK(s.clients[1].start()->console == start_data().console);
    CHECK(!s.host.all_ready());
    s.clients[0].ready();
    s.clients[1].ready();
    CHECK(s.until([&] { return s.host.all_ready(); }));
}

void refusal() {
    Session s(start_data());
    s.join("rev2 crc");
    CHECK(s.until([&] { return !s.clients[0].error().empty(); }));
    CHECK(s.clients[0].error().find("another version") != std::string::npos);
    CHECK(s.clients[0].end() == netplay::End::Refused);
    {  // a host's own words say nothing about what happened: only end() does
        netplay::Client client("rev1 crc");
        netplay::Link host;
        const std::string words = "the host does not answer";
        Bytes refuse{3, 0, 0, 0, std::uint8_t(words.size())};
        refuse.insert(refuse.end(), words.begin(), words.end());
        host.send(refuse);
        for (const Bytes& d : client.flush(1000)) host.receive(d.data(), d.size(), 1000);
        for (const Bytes& d : host.flush(1000)) client.receive(d.data(), d.size(), 1000);
        CHECK(client.error() == words && client.end() == netplay::End::Refused);
    }
    CHECK(s.host.guests() == 0);
    s.join();  // the seat is free again
    CHECK(s.until([&] { return s.clients[1].start() != nullptr; }));
    CHECK(s.clients[1].slot() == 1);
}

// A seat whose player left is given to somebody new at once when the carrier says so (online play: the relay's PEER
// message): the newcomer's messages must not be taken for the old one's (its link would never answer).
void reseat() {
    for (const bool forget : {false, true}) {
        Session s(netplay::Start{"seamless", {}, {}});
        s.host.name_seats();
        s.join();
        CHECK(s.until([&] { return s.clients[0].start() != nullptr; }));
        s.clients[0].ready();
        for (int i = 0; i < 400; i++) s.step();
        // The player is gone without a word, and another is given the same seat (peer id).
        s.cut[0] = true;
        netplay::Client next("rev1 crc");
        const auto step = [&] {
            s.net.now += 5;
            for (auto& [peer, d] : s.host.flush(s.net.now))
                if (peer == 1) next.receive(d.data(), d.size(), s.net.now);
            for (const Bytes& d : next.flush(s.net.now)) s.host.receive(1, d.data(), d.size(), s.net.now);
        };
        if (forget) s.host.forget(1);
        for (int i = 0; i < 400 && !next.start(); i++) step();
        if (!forget) {
            CHECK(next.start() == nullptr);  // (why forget() is needed)
            continue;
        }
        CHECK(next.start() != nullptr);
        CHECK(next.slot() == 1);
        CHECK(s.host.guests() == 1);
    }
    netplay::Host host("g", {});
    host.forget(0), host.forget(7), host.forget(2);  // (nothing there: nothing happens)
    CHECK(host.guests() == 0);
}

// The Session over a carrier, as the online play uses it: the host opens without waiting, a guest joins without blocking,
// and a seat the carrier calls gone is free for whoever comes with that number next.
void carried() {
    struct Wires {
        std::deque<std::pair<std::uint64_t, Bytes>> to_host, to_guest[2];
        std::deque<std::uint64_t> gone;
        int now = 0;  // which guest holds peer 1
    } w;
    netplay::Session::Carrier hc;
    hc.send = [&](std::uint64_t, const Bytes& d) { w.to_guest[w.now].push_back({0, d}); };
    hc.receive = [&](std::uint64_t& peer, Bytes& d) {
        if (w.to_host.empty()) return false;
        peer = w.to_host.front().first, d = w.to_host.front().second;
        w.to_host.pop_front();
        return true;
    };
    hc.gone = [&](std::uint64_t& peer) {
        if (w.gone.empty()) return false;
        peer = w.gone.front();
        w.gone.pop_front();
        return true;
    };
    const auto guest_carrier = [&](int n) {
        netplay::Session::Carrier c;
        c.send = [&w, n](std::uint64_t, const Bytes& d) {
            if (w.now == n) w.to_host.push_back({1, d});
        };
        c.receive = [&w, n](std::uint64_t& peer, Bytes& d) {
            if (w.to_guest[n].empty()) return false;
            peer = 0, d = w.to_guest[n].front().second;
            w.to_guest[n].pop_front();
            return true;
        };
        return c;
    };
    std::string error;
    auto host = netplay::Session::host(hc, "g", netplay::Start{"seamless", {}, {}}, 1, error, {}, 0);
    CHECK(host != nullptr);
    for (int n = 0; n < 2; n++) {
        w.now = n;
        auto guest = netplay::Session::joining(guest_carrier(n), "g", {7});
        bool in = false;
        netplay::Mail m;
        for (int i = 0; i < 2000 && !in; i++) {
            in = guest->joined();
            host->poll(m);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(in && guest->error().empty() && guest->slot() == 1 && guest->start().require == "seamless");
        for (int i = 0; i < 200 && host->character(1) != Bytes{7}; i++) host->poll(m), std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(host->character(1) == Bytes{7});
        CHECK(host->present() == 3);
        w.to_host.clear();
        w.gone.push_back(1);  // (the guest itself is dropped without a goodbye below)
        host->poll(m);
        CHECK(host->present() == 1);
        w.now = -1;  // nothing of the old guest's leaving reaches the host
    }
}

// What friends see of the player's game.
void presence() {
    using Kind = skyonline::PresenceState::Kind;
    CHECK(online_play::presence_of(true, false, -1, false).kind == Kind::Online);
    CHECK(online_play::presence_of(true, true, -1, false).kind == Kind::Town);
    CHECK(online_play::presence_of(true, true, -1, true).kind == Kind::Joinable);
    CHECK(online_play::presence_of(true, false, 5, true).kind == Kind::Dungeon);  // never "joinable" from inside a dungeon
    CHECK(online_play::presence_of(true, false, 5, false).dungeon == 5);
    CHECK(online_play::presence_of(true, false, 999, false).dungeon == 255);
    // "joinable" only when a join can work: (listed, free places, guest, seamless, game running, co-op by address)
    // (another ROM's memory is not read)
    CHECK(online_play::presence_of(false, true, 5, true).kind == Kind::Online && online_play::presence_of(false, true, 5, true).dungeon == 0);
    using Link = skyonline::LinkEvent::Kind;
    CHECK(online_play::closes_listing(Link::Unreachable) && online_play::closes_listing(Link::ResumeFailed) &&
          online_play::closes_listing(Link::CannotRekey));
    CHECK(!online_play::closes_listing(Link::Reconnecting) && !online_play::closes_listing(Link::Resumed) &&
          !online_play::closes_listing(Link::MemberLeft) && !online_play::closes_listing(Link::Drain));
    using online_play::can_join;
    CHECK(can_join(true, -1, false, true, true, false) && can_join(true, 2, false, true, false, false));
    CHECK(can_join(true, 1, false, false, false, false));   // a shared story, still on the start screen
    CHECK(!can_join(false, 3, false, true, true, false));   // not listed
    CHECK(!can_join(true, 0, false, true, true, false));    // full
    CHECK(!can_join(true, 3, true, true, true, false));     // in someone else's game
    CHECK(!can_join(true, 3, false, false, true, false));   // a shared story already under way
    CHECK(!can_join(true, 3, false, true, true, true));     // playing by address
}

void junk() {
    netplay::Host host("g", {});
    std::mt19937 rng(7);
    for (int i = 0; i < 20000; i++) {
        Bytes d(rng() % 80);
        for (auto& b : d) b = std::uint8_t(rng());
        if (d.size() >= 4 && i % 2) d[0] = 'S', d[1] = 'K', d[2] = 'N', d[3] = '1';
        if (d.size() >= 17 && i % 4 == 1) std::fill(d.begin() + 4, d.begin() + 16, 0);  // a valid first fragment
        host.receive(i % 5, d.data(), d.size(), 1000 + i);
        host.flush(1000 + i);
    }
    CHECK(host.guests() == 0);
}

// 600 frames at 60 a second with the guest pressing a button now and then: the guest gets the frames the host made, and
// its presses reach the host.
void stream(int loss) {
    Session s(start_data());
    s.net.loss = loss;
    s.join();
    CHECK(s.until([&] { return s.clients[0].start() != nullptr; }));
    s.clients[0].ready();
    CHECK(s.until([&] { return s.host.all_ready(); }));
    s.host.begin();
    std::vector<netplay::Frame> made, got;
    int pressed = 0, seen = 0;
    std::uint64_t number = 0;
    std::mt19937 rng(99);
    for (int tick = 0; tick < 600 * 3 + 6000 && (number < 600 || got.size() < 600); tick++) {
        if (tick % 3 == 0) {  // about 60 a second
            if (number < 600 && s.host.can_advance()) {
                netplay::Frame f;
                netplay::Pad guest;
                CHECK(s.host.pad(1, guest));
                seen += guest.pressed & 1;
                f.number = ++number;
                f.input = guest;
                f.input.held ^= std::uint32_t(number) << 8;
                if (number % 50 == 0) f.steps = {"pass 1", "move 2"};
                made.push_back(f);
                s.host.send(f);
            }
            netplay::Pad p;
            if (tick < 1200 && rng() % 20 == 0) p.pressed = p.held = 1, pressed++;
            p.ax = 0.25f, p.ay = -0.5f, p.x = -3;
            if (tick < 1500) s.clients[0].input(p);
        }
        s.step();
        netplay::Frame f;
        while (s.clients[0].take(f)) {
            s.clients[0].played(f.number);
            got.push_back(std::move(f));
        }
    }
    CHECK(made.size() == 600);
    CHECK(got.size() == 600);
    for (std::size_t i = 0; i < got.size() && i < made.size(); i++)
        CHECK(got[i].number == made[i].number && got[i].input == made[i].input && got[i].steps == made[i].steps);
    // (pads merged under loss may put two presses into one frame, never none)
    CHECK(seen > 0 && seen <= pressed);
    if (!loss) CHECK(seen == pressed);
}

void flow_control_and_leaving() {
    Session s(start_data());
    s.join();
    CHECK(s.until([&] { return s.clients[0].start() != nullptr; }));
    s.host.begin();
    std::uint64_t n = 0;
    const auto send = [&] { netplay::Frame f; f.number = ++n; s.host.send(f); };
    while (s.host.can_advance() && n < 1000) send();
    CHECK(n > 30 && n < 100);  // the guest plays nothing: the host stops
    s.cut[0] = true;           // the guest vanishes: the host goes on after the timeout
    CHECK(s.until([&] { return s.host.guests() == 0; }, 8000));
    CHECK(s.host.can_advance());
    netplay::Pad p;
    CHECK(!s.host.pad(1, p));
    CHECK(!s.clients[0].error().empty());
    CHECK(s.clients[0].end() == netplay::End::HostSilent);
}

void hashes() {
    Session s(start_data());
    s.net.loss = 10;
    s.join();
    CHECK(s.until([&] { return s.clients[0].start() != nullptr; }));
    s.host.begin();
    for (std::uint64_t n = 1; n <= 40; n++) {
        netplay::Frame f;
        f.number = n;
        s.host.send(f);
    }
    s.host.hash(10, 111);
    s.clients[0].hash(10, 111);
    s.clients[0].hash(20, 222);  // before the host's own
    for (int i = 0; i < 400; i++) s.step();
    s.host.hash(20, 222);
    CHECK(s.host.desync() == 0);
    s.host.hash(30, 333);
    s.clients[0].hash(30, 999);
    CHECK(s.until([&] { return s.clients[0].desync() != 0; }));
    CHECK(s.clients[0].desync() == 30 && s.host.desync() == 30 && s.host.desync_slot() == 1);
    s.host.end();
    CHECK(s.until([&] { return s.host.idle() && !s.clients[0].error().empty(); }));
    CHECK(s.clients[0].end() == netplay::End::HostEnded);
}

// Seamless play: mail between any two players and to everyone, who is here, and joining at any time.
void mail(int loss) {
    Session s(start_data());
    s.net.loss = loss;
    s.join();
    CHECK(s.until([&] { return s.clients[0].start() != nullptr; }));
    s.join();  // later: the host has not begun
    CHECK(s.until([&] { return s.clients[1].start() && s.clients[0].present() == 7 && s.clients[1].present() == 7; }));
    const int a = s.clients[0].slot(), b = s.clients[1].slot();
    s.clients[0].mail(netplay::kEveryone, {1, 2, 3});
    s.clients[1].mail(a, {4});
    s.host.mail(b, Bytes(5000, 9));
    s.clients[1].mail(0, {5});
    for (int i = 0; i < 600; i++) s.step();
    netplay::Mail m;
    CHECK(s.host.take_mail(m) && m.from == a && m.data == Bytes({1, 2, 3}));
    CHECK(s.host.take_mail(m) && m.from == b && m.data == Bytes({5}));
    CHECK(!s.host.take_mail(m));
    CHECK(s.clients[0].take_mail(m) && m.from == b && m.data == Bytes({4}));
    CHECK(!s.clients[0].take_mail(m));
    int got = 0;
    while (s.clients[1].take_mail(m)) got += m.from == a ? m.data == Bytes({1, 2, 3}) : m.from == 0 && m.data == Bytes(5000, 9);
    CHECK(got == 2);
    s.clients[1].leave();
    CHECK(s.until([&] { return s.host.present() == (1u | 1u << a) && s.clients[0].present() == (1u | 1u << a); }));
}

// A datagram of the sizes the previous build made (up to 1200 bytes) is still accepted; a build only sends kMaxDatagram or less.
void receive_limit() {
    netplay::Link a, b;
    a.send(Bytes(3000, 0x5a));
    const std::vector<Bytes> out = a.flush(1000);
    CHECK(!out.empty());
    for (const Bytes& d : out) CHECK(d.size() <= netplay::kMaxDatagram);
    Bytes old = out[0];
    old.resize(netplay::kMaxReceive, 0x11);  // an old build's longer fragment
    CHECK(b.receive(old.data(), old.size(), 1000));
    Bytes too_big = out[0];
    too_big.resize(netplay::kMaxReceive + 1, 0x11);
    CHECK(!b.receive(too_big.data(), too_big.size(), 1000));
    CHECK(b.receive(out[0].data(), out[0].size(), 1000));  // (the normal size)
}

}  // namespace

int main() {
    reseat();
    carried();
    presence();
    receive_limit();
    mail(0);
    mail(20);
    join_and_start(0);
    join_and_start(30);
    refusal();
    junk();
    stream(0);
    stream(15);
    flow_control_and_leaving();
    hashes();
    if (failures) std::fprintf(stderr, "%d checks failed\n", failures);
    return failures != 0;
}
