// Interop test of the online client against the REAL Rust server (server-rs/, binary skypc-server): the signed HTTP API
// (skyonline::Api over the game's real HTTP path, system curl, to http://127.0.0.1:<port>: http is only allowed to this machine),
// the UDP relay (skyonline::RelayLink on real UDP loopback sockets, SystemUdp) and the end-to-end layer, one scenario from
// registration to account deletion. Run it through tools/online_interop.sh (it writes the server's config and starts nothing
// itself); this program starts, stops and restarts the server (SIGTERM) because the scenario needs to.
//
//   online_interop --free-ports                                   prints "<tcp port> <udp port>" free on 127.0.0.1
//   online_interop <server binary> <config> <workdir> <http port> <relay port>
//
// Everything runs on ONE thread: the links are pumped between the (blocking) API calls and while the test waits; time is the real
// clock; every wait is bounded and the whole run has a hard limit of 120 s (SIGALRM kills the server and exits 1). Exit 0: all
// checks passed; 1: a check failed or the scenario could not go on; 77: not supported here (not Linux).
//
// What is NOT asserted here (and why): the E2E key schedule, pins and the relay state machine are covered byte for byte by the
// other online_* tests; this test asserts that the real server and the client agree on them, end to end.
#ifndef __linux__
#include <cstdio>
int main() {
    std::puts("online_interop: skipped (Linux only: fork/exec, prctl and /proc to run and stop the server)");
    return 77;
}
#else

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "http.hpp"
#include "netplay_session.hpp"
#include "skyonline/api.hpp"
#include "skyonline/crypto.hpp"
#include "skyonline/e2e.hpp"
#include "skyonline/env.hpp"
#include "skyonline/identity.hpp"
#include "skyonline/relay_link.hpp"
#include "skyonline/wire.hpp"

using namespace skyonline;
namespace fs = std::filesystem;
using Kind = LinkEvent::Kind;
using Clk = std::chrono::steady_clock;

namespace {

constexpr int kOverallSeconds = 120;
constexpr std::uint64_t kWarmupMs = 5000;  // clock_skew_s in tools/online_interop.sh
constexpr int kDrainSeconds = 4;  // must match tools/online_interop.sh (drain_s)
constexpr const char* kRom = "eu-c838a5adf1ed32d2da8454976e5b1a1aa189c139";

int failures = 0;
volatile pid_t g_server_pid = 0;  // for the alarm handler

#define CHECK(cond, ...) check((cond), __FILE__, __LINE__, #cond, __VA_ARGS__)

void check(bool ok, const char* file, int line, const char* expr, const char* fmt = nullptr, ...) {
    if (ok) return;
    failures++;
    std::fprintf(stderr, "FAIL %s:%d: %s", fs::path(file).filename().string().c_str(), line, expr);
    if (fmt) {
        char buf[512];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof buf, fmt, ap);
        va_end(ap);
        std::fprintf(stderr, " (%s)", buf);
    }
    std::fprintf(stderr, "\n");
}

// A check the scenario cannot go on without.
struct Abort {
    std::string why;
};
[[noreturn]] void abort_scenario(const std::string& why) {
    std::fprintf(stderr, "ABORT: %s\n", why.c_str());
    throw Abort{why};
}
#define REQUIRE(cond, what)                                                                       \
    do {                                                                                          \
        if (!(cond)) abort_scenario(std::string(what) + "  [" #cond "] at line " + std::to_string(__LINE__)); \
    } while (0)

void say(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    static const auto t0 = Clk::now();
    std::printf("[%6.1fs] %s\n", std::chrono::duration<double>(Clk::now() - t0).count(), buf);
    std::fflush(stdout);
}

Clk::time_point deadline_in(int ms) { return Clk::now() + std::chrono::milliseconds(ms); }

// ---- the server process --------------------------------------------------------------------------------------------------------

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

struct Server {
    std::string bin, config;
    fs::path log, pidfile;
    int http_port = 0;
    pid_t pid = 0;

    // Starts the process and returns when /healthz answers (or false after 15 s).
    bool start() {
        const std::size_t log_before = slurp(log).size();
        pid = fork();
        if (pid < 0) return false;
        if (pid == 0) {
            prctl(PR_SET_PDEATHSIG, SIGTERM);  // the server never outlives this test, whatever happens to it
            const int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
            if (fd >= 0) {
                dup2(fd, 1);
                dup2(fd, 2);
                close(fd);
            }
            execl(bin.c_str(), bin.c_str(), "--config", config.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        g_server_pid = pid;
        std::ofstream(pidfile) << pid << "\n";
        const auto until = deadline_in(15000);
        while (Clk::now() < until) {
            int st = 0;
            if (waitpid(pid, &st, WNOHANG) == pid) {
                pid = 0;
                g_server_pid = 0;
                return false;
            }
            const std::string text = slurp(log).substr(log_before);
            if (text.find("API on http://") != std::string::npos) {
                http::Request r;
                r.method = "GET";
                r.url = "http://127.0.0.1:" + std::to_string(http_port) + "/healthz";
                r.timeout_s = 3;
                if (auto a = http::send(r); a && a->status == 200) return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    }
    void term() {
        if (pid > 0) kill(pid, SIGTERM);
    }
    // True once the process is gone (its exit status in `code`).
    bool reaped(int& code) {
        if (pid <= 0) return true;
        int st = 0;
        if (waitpid(pid, &st, WNOHANG) != pid) return false;
        code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        pid = 0;
        g_server_pid = 0;
        return true;
    }
    void stop_hard() {
        if (pid <= 0) return;
        kill(pid, SIGTERM);
        const auto until = deadline_in(8000);
        int code = 0;
        while (Clk::now() < until && !reaped(code)) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (pid > 0) {
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, 0);
            pid = 0;
            g_server_pid = 0;
        }
    }
    ~Server() { stop_hard(); }
};

void on_alarm(int) {
    const pid_t p = g_server_pid;
    if (p > 0) kill(p, SIGTERM);
    static const char m[] = "online_interop: FAIL: overall limit of 120 s reached\n";
    if (write(2, m, sizeof m - 1) < 0) {}
    _exit(1);
}

// ---- a player ------------------------------------------------------------------------------------------------------------------

struct SkewClock : Clock {
    std::int64_t skew_ms = 0;
    std::uint64_t now_ms() const override { return std::uint64_t(std::int64_t(Clock::now_ms()) + skew_ms); }
};

struct SeenLinkEvent {
    int seq;
    LinkEvent ev;
};

struct Player {
    std::string name, tag;
    fs::path dir;
    SkewClock clock;
    std::optional<Identity> id;
    std::unique_ptr<Pins> pins;
    std::unique_ptr<Api> api;
    std::deque<Event> events;  // API events taken from the long poll, not yet consumed
    std::map<Key32, std::string> names;  // key hash -> tag as the SERVER told this player (Service::tag_of in the game)
    std::vector<std::uint64_t> warmups;  // the waits (ms) the Api made inside its calls: here only the server's warm-up
    std::unique_ptr<RelayLink> link;
    std::vector<SeenLinkEvent> link_events;  // everything the link reported (kept for the asserts)
    Key32 hash() const { return key_hash_of(id->keys().pub); }
    std::int64_t server_ms() const { return std::int64_t(clock.now_ms()) + api->clock_offset_ms(); }
    int count(Kind k) const {
        int n = 0;
        for (const auto& e : link_events) n += e.ev.kind == k;
        return n;
    }
    const SeenLinkEvent* first(Kind k, int from_seq = 0) const {
        for (const auto& e : link_events)
            if (e.ev.kind == k && e.seq >= from_seq) return &e;
        return nullptr;
    }
};

struct Scenario {
    Server server;
    fs::path work;
    int relay_port = 0;
    Player A, B;
    int seq = 0;  // order of link events across both links
    std::string relay_addr;

    // ---- pumping and waiting ----

    void pump_all() {
        for (Player* p : {&A, &B}) {
            if (!p->link) continue;
            p->link->pump();
            for (auto& e : p->link->take_events()) p->link_events.push_back({++seq, std::move(e)});
        }
    }
    // Pumps both links until `pred` is true (bounded by `ms`); false on timeout. Never sleeps longer than 2 ms at a time.
    bool wait_until(int ms, const std::function<bool()>& pred) {
        const auto until = deadline_in(ms);
        for (;;) {
            pump_all();
            if (pred()) return true;
            if (Clk::now() >= until) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    void settle_ms(int ms) {
        wait_until(ms, [] { return false; });
    }

    // The next API event of `p` that `pred` accepts, taken from the long poll (waits at most `ms`). Other events stay queued.
    bool next_event(Player& p, int ms, const std::function<bool(const Event&)>& pred, Event& out) {
        const auto until = deadline_in(ms);
        for (;;) {
            for (auto it = p.events.begin(); it != p.events.end(); ++it)
                if (pred(*it)) {
                    out = *it;
                    p.events.erase(it);
                    return true;
                }
            if (Clk::now() >= until) return false;
            pump_all();
            auto r = p.api->events(2);
            if (r.ok) {
                for (auto& e : r.value) p.events.push_back(std::move(e));
            } else {
                std::fprintf(stderr, "  (events call of %s failed: %s %d)\n", p.name.c_str(), r.error_code.c_str(), r.status);
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
            }
            pump_all();
        }
    }

    // ---- setup ----

    void make_player(Player& p, const std::string& name, std::int64_t skew_ms) {
        p.name = name;
        p.dir = work / name;
        fs::create_directories(p.dir / "scratch");
        fs::permissions(p.dir / "scratch", fs::perms::owner_all, fs::perm_options::replace);
        p.clock.skew_ms = skew_ms;
        std::string err;
        p.id = Identity::load_or_create(p.dir, err);
        REQUIRE(p.id.has_value(), "identity: " + err);
        CHECK(fs::exists(p.dir / "online_key.bin"), "the key file of %s was not written", name.c_str());
        p.pins = std::make_unique<Pins>(p.dir);
        ApiConfig cfg;
        cfg.base_url = "http://127.0.0.1:" + std::to_string(server.http_port);
        cfg.audience = "interop.test";
        cfg.build_header = "1";
        cfg.scratch = p.dir / "scratch";
        p.api = std::make_unique<Api>(cfg, *p.id, Transport{}, &p.clock);
        p.api->set_wait_observer([&p](std::uint64_t ms) { p.warmups.push_back(ms); });
    }

    void register_player(Player& p, const std::string& display) {
        auto r = p.api->register_account(display, "eu");
        REQUIRE(r.ok, "register " + p.name + ": " + r.error_code + " " + r.message + " status " + std::to_string(r.status) + " retry_after " + std::to_string(r.retry_after_s) +
                                  " server_ms " + std::to_string(r.server_ms) + " offset " + std::to_string(p.api->clock_offset_ms()));
        CHECK(r.value.name == display, "name %s", r.value.name.c_str());
        CHECK(r.value.tag == display + "#" + std::to_string(r.value.number), "tag %s number %d", r.value.tag.c_str(), r.value.number);
        CHECK(r.value.number >= 1000 && r.value.number <= 9999, "number %d", r.value.number);
        p.tag = r.value.tag;
        std::string err;
        CHECK(p.id->set_tag(p.tag, &err), "set_tag: %s", err.c_str());
        CHECK(p.id->tag() == p.tag && fs::exists(p.dir / "online_account.json"), "account file of %s", p.name.c_str());
    }

    LinkDeps deps(Player& me, const std::string& room) {
        LinkDeps d;
        d.identity = me.id->keys();
        d.pins = me.pins.get();
        // Only what the service told this player: a host's guests from join_request / the invite answer (a guest's host is named
        // by join's host_tag, so a guest's table stays empty).
        Player* known = &me;
        d.tag_of = [known](const Key32& h) {
            const auto it = known->names.find(h);
            return it == known->names.end() ? std::string() : it->second;
        };
        d.relay = relay_addr;
        d.dir = me.dir;
        d.room = room;
        Player* pme = &me;
        d.server_ms = [pme]() { return pme->server_ms(); };
        return d;  // real UDP sockets (SystemUdp) and the system resolver: the defaults
    }

    // ---- E2E state on disk ----

    static Blob e2e_blob(const fs::path& file) {
        Blob b;
        REQUIRE(read_file(file, b.bytes, 4096), "no E2E file " + file.filename().string());
        return b;
    }
    // One APP packet sealed by a restored host state (the counter mark is taken as written: nothing is stored).
    static Bytes sealed_by(HostE2E& host, const Bytes& plain) {
        const Blob b = host.save();
        host.counter_mark_written(b.mark);
        const auto app = host.seal_app(plain, 0);
        REQUIRE(app.has_value(), "the restored host state cannot seal");
        return *app;
    }

    // ---- messages through the carrier ----

    static Bytes make_msg(char dir, std::uint32_t round, std::uint32_t i) {
        Bytes m = {'S', 'K', std::uint8_t(dir), std::uint8_t(round), std::uint8_t(i >> 24), std::uint8_t(i >> 16), std::uint8_t(i >> 8),
                   std::uint8_t(i)};
        const std::size_t n = 20 + (i * 37u) % 180u;
        for (std::size_t k = 0; k < n; k++) m.push_back(std::uint8_t(i * 131u + k * 17u + std::uint8_t(dir)));
        return m;
    }
    // Both directions: `count` messages from A to B (host to guest slot `b_slot`) and from B to A through the two carriers, paced in
    // batches; every message must arrive exactly once with the right content from the right peer. False if anything is missing.
    // ORDER is deliberately not asserted: the carrier passes UDP datagrams and promises none (netplay::Session above numbers and
    // reorders its own), even though loopback happens to keep it.
    bool exchange(int count, std::uint32_t round, int b_slot, const char* what) {
        auto ca = A.link->carrier();
        auto cb = B.link->carrier();
        std::vector<char> got_at_b(count, 0), got_at_a(count, 0);
        int sent = 0, ok_a = 0, ok_b = 0, bad = 0;
        const std::uint64_t out_a0 = A.link->stats().app_out, out_b0 = B.link->stats().app_out;
        auto take = [&](netplay::Session::Carrier& c, std::vector<char>& got, char dir, std::uint64_t want_peer, int& ok) {
            std::uint64_t peer;
            Bytes m;
            while (c.receive(peer, m)) {
                if (m.size() < 8 || m[0] != 'S' || m[1] != 'K' || m[2] != std::uint8_t(dir) || m[3] != std::uint8_t(round) || peer != want_peer) {
                    bad++;
                    continue;
                }
                const std::uint32_t i = std::uint32_t(m[4]) << 24 | std::uint32_t(m[5]) << 16 | std::uint32_t(m[6]) << 8 | m[7];
                if (i >= std::uint32_t(count) || m != make_msg(dir, round, i) || got[i]) {
                    bad++;
                    continue;
                }
                got[i] = 1;
                ok++;
            }
        };
        const auto until = deadline_in(30000);
        while ((ok_a < count || ok_b < count) && Clk::now() < until) {
            for (int k = 0; k < 20 && sent < count; k++, sent++) {
                ca.send(std::uint64_t(b_slot), make_msg('a', round, std::uint32_t(sent)));
                cb.send(0, make_msg('b', round, std::uint32_t(sent)));
            }
            pump_all();
            take(cb, got_at_b, 'a', 0, ok_b);
            take(ca, got_at_a, 'b', std::uint64_t(b_slot), ok_a);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        pump_all();
        CHECK(A.link->stats().app_out - out_a0 == std::uint64_t(count), "%s: host sent %llu of %d", what,
              (unsigned long long)(A.link->stats().app_out - out_a0), count);
        CHECK(B.link->stats().app_out - out_b0 == std::uint64_t(count), "%s: guest sent %llu of %d", what,
              (unsigned long long)(B.link->stats().app_out - out_b0), count);
        CHECK(ok_a == count && ok_b == count && bad == 0, "%s: host got %d/%d, guest got %d/%d, %d bad or repeated", what, ok_a, count, ok_b, count, bad);
        if (ok_a != count || ok_b != count) {
            std::string miss_a, miss_b;
            for (int i = 0; i < count && miss_a.size() < 80; i++) if (!got_at_a[i]) miss_a += std::to_string(i) + " ";
            for (int i = 0; i < count && miss_b.size() < 80; i++) if (!got_at_b[i]) miss_b += std::to_string(i) + " ";
            std::fprintf(stderr, "  (%s: missing at host: %s| missing at guest: %s| epochs %u/%u, host app_bad %llu keyx_limited %llu, guest app_bad %llu, states %d/%d)\n", what,
                         miss_a.c_str(), miss_b.c_str(), A.link->epoch(), B.link->epoch(), (unsigned long long)A.link->stats().app_bad,
                         (unsigned long long)A.link->stats().keyx_limited, (unsigned long long)B.link->stats().app_bad, int(A.link->state()), int(B.link->state()));
        }
        return ok_a == count && ok_b == count && bad == 0;
    }

    bool both_keyed(int b_slot) {
        if (!A.link || !B.link) return false;
        if (A.link->state() != LinkState::Ready || B.link->state() != LinkState::Ready) return false;
        bool b_keyed = false;
        for (const auto& m : A.link->members())
            if (m.slot == b_slot && m.keyed) b_keyed = true;
        return b_keyed && A.link->epoch() == B.link->epoch() && A.link->epoch() > 0;
    }

    // Keyed, and the epoch has not changed for `quiet_ms`: a rekey (a new epoch) in flight loses the messages sent under the old one.
    bool wait_stable(int b_slot, int timeout_ms, int quiet_ms = 2000) {
        std::uint32_t seen = 0;
        auto since = Clk::now();
        return wait_until(timeout_ms, [&] {
            if (!both_keyed(b_slot)) {
                seen = 0;
                return false;
            }
            if (A.link->epoch() != seen) {
                seen = A.link->epoch();
                since = Clk::now();
            }
            return Clk::now() - since >= std::chrono::milliseconds(quiet_ms);
        });
    }

    // ---- API steps ----

    struct Listed {
        std::string listing_id;
        RoomTicket host_ticket;
    };

    // A publishes a (public) listing and makes its room; B finds the listing.
    Listed publish_and_room() {
        ListingSpec spec;
        spec.preset = 0;
        spec.place = 1;
        spec.slots = 3;
        spec.build = "1";
        spec.rom = kRom;
        spec.show_tag = true;
        auto pub = A.api->publish_listing(spec);
        REQUIRE(pub.ok, "publish listing: " + pub.error_code + " " + pub.message);
        CHECK(pub.value.id.size() == 32 && pub.value.expires_s > 0, "listing id/expiry");
        CHECK(!pub.value.muted_until_ms, "a new listing must not be muted");
        auto room = A.api->create_room_for_listing(pub.value.id);
        REQUIRE(room.ok, "create room: " + room.error_code + " " + room.message);
        CHECK(room.value.slot == 0 && room.value.room.size() == 32, "room answer slot %d", room.value.slot);
        return {pub.value.id, room.value};
    }

    // B asks to join, A answers (accept: `accept`). Returns B's event (join_accepted or join_declined) in `ev`.
    // The result code of the host's answer is returned in `answer_ok`.
    void ask_to_join(const std::string& listing_id, bool accept, Event& ev, bool& got_event, bool& answer_ok, int wait_ms = 8000) {
        std::string pending;
        {
            Result<PendingJoin> r;
            // A leaving link can take a moment to free B's place: 409 already_joined is retried for a few seconds.
            for (int i = 0; i < 20; i++) {
                r = B.api->join_listing(listing_id);
                if (r.ok || r.error_code != "already_joined") break;
                settle_ms(300);
            }
            REQUIRE(r.ok, "join listing: " + r.error_code + " " + r.message);
            pending = r.value.pending_id;
        }
        Event jr;
        const bool saw = next_event(A, 8000, [&](const Event& e) { return e.type == Event::Type::JoinRequest && e.id == pending; }, jr);
        REQUIRE(saw, "the host never got join_request");
        CHECK(jr.tag == B.tag, "join_request tag %s", jr.tag.c_str());
        CHECK(jr.key_hash == B.hash(), "join_request key_hash is not the hash of B's key");
        if (accept) A.names[jr.key_hash] = jr.tag;  // (as the service does, before the answer goes out)
        auto ans = A.api->answer_join(pending, accept);
        answer_ok = ans.ok;
        got_event = next_event(B, wait_ms,
                               [&](const Event& e) { return e.type == Event::Type::JoinAccepted || e.type == Event::Type::JoinDeclined; }, ev);
        if (got_event) CHECK(ev.id == pending, "the answer does not name the pending join (%s)", ev.id.c_str());
    }

    // ---- the scenario ----

    void run() {
        say("start the server");
        REQUIRE(server.start(), "the server did not come up (see its log)");
        relay_addr = "127.0.0.1:" + std::to_string(relay_port);

        // ---- 1. two accounts ----
        make_player(A, "A", 90'000);  // A's clock is 90 s AHEAD of the server's for the whole run
        make_player(B, "B", 0);
        {
            auto ch = A.api->challenge();
            REQUIRE(ch.ok, "challenge: " + ch.error_code);
            CHECK(ch.value.difficulty >= 1 && ch.value.difficulty <= 8, "difficulty %d (the test config asks for 4)", ch.value.difficulty);
        }
        // No waiting out the server's warm-up: for one skew after its start every signed request (registration included) answers
        // `401 clock` with Retry-After, which the Api waits out inside the call (wire doc 2.2), keeping its clock offset.
        say("register");
        register_player(A, "Ash");
        CHECK(!A.warmups.empty(), "the first registration did not meet the server's warm-up");
        for (const std::uint64_t ms : A.warmups) CHECK(ms >= 1000 && ms <= kWarmupMs + 1000, "a warm-up wait of %llu ms", (unsigned long long)ms);
        settle_ms(1500);  // (registrations are limited per source address and /24: a second apart)
        register_player(B, "Brock");
        CHECK(A.tag != B.tag, "tags differ");
        // The +90 s clock of A was corrected by the first signed call (401 clock without Retry-After, X-Server-Time); B's was fine.
        CHECK(std::llabs(A.api->clock_offset_ms() + 90'000) < 3000, "A's offset %lld ms (want about -90000)", (long long)A.api->clock_offset_ms());
        CHECK(std::llabs(B.api->clock_offset_ms()) < 3000, "B's offset %lld ms (want about 0)", (long long)B.api->clock_offset_ms());
        say("both registered; A's clock offset corrected to %lld ms", (long long)A.api->clock_offset_ms());

        // ---- 2. friends and presence ----
        {
            PresenceState town;
            town.kind = PresenceState::Kind::Town;
            PresenceState online;
            online.kind = PresenceState::Kind::Online;
            CHECK(A.api->presence(town, false).ok, "A presence");
            CHECK(B.api->presence(online, false).ok, "B presence");
            auto fr = A.api->friend_request(B.tag);
            REQUIRE(fr.ok, "friend request: " + fr.error_code);
            CHECK(fr.value == FriendRequestStatus::Pending, "request should be pending");
            Event e;
            CHECK(next_event(B, 8000, [&](const Event& x) { return x.type == Event::Type::FriendRequest && x.tag == A.tag; }, e),
                  "B never got friend_request");
            auto inc = B.api->friend_requests();
            CHECK(inc.ok && inc.value.incoming.size() == 1 && inc.value.incoming[0] == A.tag, "B's incoming requests");
            REQUIRE(B.api->friend_accept(A.tag).ok, "friend accept");
            CHECK(next_event(A, 8000, [&](const Event& x) { return x.type == Event::Type::FriendAccepted && x.tag == B.tag; }, e),
                  "A never got friend_accepted");
            auto fa = A.api->friends();
            auto fb = B.api->friends();
            REQUIRE(fa.ok && fb.ok, "friends lists");
            CHECK(fa.value.size() == 1 && fa.value[0].tag == B.tag && fa.value[0].status == "online", "A sees B as '%s'",
                  fa.value.empty() ? "-" : fa.value[0].status.c_str());
            CHECK(fb.value.size() == 1 && fb.value[0].tag == A.tag && fb.value[0].status == "in_town", "B sees A as '%s'",
                  fb.value.empty() ? "-" : fb.value[0].status.c_str());
            say("friends and presence ok");
        }

        // ---- 3. listing, room, join, answer, join_accepted ----
        Listed l1 = publish_and_room();
        {
            auto ls = B.api->listings("", -1);
            REQUIRE(ls.ok, "listings: " + ls.error_code);
            const Listing* mine = nullptr;
            for (const auto& x : ls.value)
                if (x.id == l1.listing_id) mine = &x;
            REQUIRE(mine != nullptr, "B does not find A's listing");
            CHECK(mine->tag && *mine->tag == A.tag, "listing tag");
            CHECK(mine->friend_ && mine->slots == 3 && mine->rom == kRom, "listing fields (friend %d slots %d)", mine->friend_, mine->slots);
        }
        A.link = RelayLink::host(deps(A, l1.host_ticket.room), l1.host_ticket.ticket);
        REQUIRE(A.link->state() != LinkState::Failed, "host link: " + A.link->error());
        REQUIRE(wait_until(10000, [&] { return A.link->state() == LinkState::Ready; }), "the host never connected to the relay");
        say("A hosts room %.8s...", l1.host_ticket.room.c_str());

        Event acc;
        bool got = false, ans_ok = false;
        ask_to_join(l1.listing_id, true, acc, got, ans_ok);
        REQUIRE(ans_ok && got && acc.type == Event::Type::JoinAccepted, "B did not get join_accepted");
        CHECK(acc.host_key_hash == A.hash(), "join_accepted host_key_hash is not the hash of A's key");
        say("join accepted; B holds a ticket and the host's key hash");

        // ---- 4. first contact with a WRONG expected hash: refused ----
        {
            Key32 wrong = acc.host_key_hash;
            wrong[0] ^= 0x80;
            B.link = RelayLink::join(deps(B, "g1-" + l1.listing_id), acc.ticket, A.tag, wrong);
            REQUIRE(B.link->state() != LinkState::Failed, "join link: " + B.link->error());
            CHECK(wait_until(10000, [&] { return B.count(Kind::PinRefused) > 0; }), "a wrong host hash was not refused with PinRefused");
            CHECK(B.link->state() != LinkState::Failed && B.count(Kind::PinChanged) == 0, "refused for another reason (state %d, PinChanged %d)",
                  int(B.link->state()), B.count(Kind::PinChanged));
            CHECK(B.link->state() != LinkState::Ready && B.link->epoch() == 0, "B must not key with a host whose key hash is not the expected one");
            settle_ms(1500);
            CHECK(!B.pins->pinned(A.tag), "the wrong-hash host must not be pinned");
            for (const auto& m : A.link->members()) CHECK(!m.keyed, "the host keyed a guest that refused it");
            B.link->leave();
            CHECK(wait_until(5000, [&] { return B.link->state() == LinkState::Closed; }), "B's link did not close after leave");
            say("a wrong expected host hash: refused, nothing sent to the host");
            B.link.reset();
            B.link_events.clear();
        }

        // ---- 5. rejoin with a NEW ticket, right hash ----
        got = false;
        ask_to_join(l1.listing_id, true, acc, got, ans_ok);
        REQUIRE(ans_ok && got && acc.type == Event::Type::JoinAccepted, "B did not get a second join_accepted");
        CHECK(acc.host_key_hash == A.hash(), "second join_accepted host_key_hash");
        B.link = RelayLink::join(deps(B, "g2-" + l1.listing_id), acc.ticket, A.tag, acc.host_key_hash);
        REQUIRE(B.link->state() != LinkState::Failed, "join link: " + B.link->error());
        REQUIRE(wait_until(15000, [&] { return both_keyed(B.link->slot()); }), "A and B did not get keyed (host epoch " + std::to_string(A.link->epoch()) + ", guest epoch " + std::to_string(B.link->epoch()) + ")");
        const int b_slot = B.link->slot();
        CHECK(b_slot >= 1 && b_slot <= 3, "guest slot %d", b_slot);
        CHECK(B.pins->pinned(A.tag) && *B.pins->pinned(A.tag) == A.id->keys().pub, "B pinned A's key");
        CHECK(A.pins->pinned(B.tag) && *A.pins->pinned(B.tag) == B.id->keys().pub, "A pinned B's key");
        say("keyed: epoch %u, B in slot %d", A.link->epoch(), b_slot);

        // ---- 6. 1000 messages each way through the carrier ----
        say("1000 messages each way");
        exchange(1000, 1, b_slot, "first exchange");
        CHECK(A.link->stats().app_bad == 0 && B.link->stats().app_bad == 0, "bodies that did not open: %llu/%llu",
              (unsigned long long)A.link->stats().app_bad, (unsigned long long)B.link->stats().app_bad);

        // ---- 7. report ----
        CHECK(B.link->report(0), "report(0) found no member");
        pump_all();
        {
            const SeenLinkEvent* r = B.link->state() == LinkState::Ready ? B.first(Kind::Report) : nullptr;
            REQUIRE(r != nullptr, "no Report event");
            CHECK(r->ev.tag == A.tag, "report tag %s", r->ev.tag.c_str());
            auto rep = B.api->report_tag(r->ev.tag, 2);
            CHECK(rep.ok, "report_tag: %s %d", rep.error_code.c_str(), rep.status);
        }

        // ---- 8. kick: B stops decrypting ----
        // B's link closes on the kick (and A refuses to send to it), so nothing that arrives at B can show this. The keys do: both
        // E2E files as they are BEFORE the kick are kept (B's is deleted when its link closes), and the host's file after the kick
        // says what A seals under now and for whom.
        {
            const fs::path host_file = A.dir / ("online_e2e_" + l1.host_ticket.room + ".bin");
            const fs::path guest_file = B.dir / ("online_e2e_g2-" + l1.listing_id + ".bin");
            const std::uint32_t epoch_before = A.link->epoch();
            const Blob guest_before = e2e_blob(guest_file), host_before = e2e_blob(host_file);
            auto old_guest = GuestE2E::restore(guest_before, B.id->keys());
            auto old_host = HostE2E::restore(host_before, A.id->keys());
            REQUIRE(old_guest && old_host, "the E2E files from before the kick do not restore");
            const Key32 b_hash = B.hash();
            auto registered = [&](const HostE2E& h) {
                for (const auto& g : h.guests())
                    if (g.key_hash == b_hash) return true;
                return false;
            };
            // the control: before the kick B's state opens what A's state seals (so the refusal below is not vacuous)
            {
                const Bytes plain = make_msg('a', 8, 0);
                GuestE2E g = *old_guest;
                const auto app = sealed_by(*old_host, plain);
                CHECK(g.epoch() == epoch_before && old_host->epoch() == epoch_before && registered(*old_host),
                      "state before the kick: guest epoch %u, host epoch %u, link %u", g.epoch(), old_host->epoch(), epoch_before);
                const auto open = g.open_app(app, 0);
                REQUIRE(open && *open == plain, "control: B's state from before the kick must open A's packet of that time");
            }
            // What the host's file says after the kick: a newer epoch, B not among its guests, and B's old state opens nothing of it.
            auto check_host_without_b = [&](const char* when) {
                auto h = HostE2E::restore(e2e_blob(host_file), A.id->keys());
                REQUIRE(h.has_value(), "the host's E2E file does not restore");
                CHECK(h->epoch() > epoch_before, "%s: the host did not rekey (epoch %u)", when, h->epoch());
                CHECK(!registered(*h), "%s: the host's new epoch %u is still made for the kicked guest", when, h->epoch());
                GuestE2E g = *old_guest;
                const auto app = sealed_by(*h, make_msg('a', 9, 0));
                CHECK(!g.open_app(app, 0), "%s: B's state from before the kick opens what A seals now", when);
            };
            CHECK(A.link->kick(std::uint8_t(b_slot)), "kick refused");
            check_host_without_b("at once");  // (kick() writes the new epoch before the relay has answered)
            CHECK(wait_until(10000, [&] { return B.link->state() == LinkState::Closed; }), "B's link did not close after the kick");
            const SeenLinkEvent* c = B.first(Kind::Closed);
            CHECK(c && c->ev.reason == 3, "B's Closed reason %d (want 3, kicked)", c ? c->ev.reason : -1);
            settle_ms(500);  // the relay's PEER(kicked) has reached the host too
            check_host_without_b("after the relay's answer");
            CHECK(!A.link->send(std::uint64_t(b_slot), make_msg('a', 9, 1)), "the host still sends to the kicked guest");
            say("kicked: B closed (reason 3), host rekeyed to epoch %u without B", A.link->epoch());
        }
        // The kicked key cannot come back to THAT room (wire doc 3.6): however the server refuses it (the join, the request never
        // reaching the host, the answer, the ticket), the player must not end up keyed.
        {
            std::string how;
            Event ev;
            auto jr = B.api->join_listing(l1.listing_id);
            how = "join_listing " + (jr.ok ? std::string("ok") : jr.error_code);
            if (jr.ok) {
                const std::string pending = jr.value.pending_id;
                Event req;
                if (next_event(A, 3000, [&](const Event& e) { return e.type == Event::Type::JoinRequest && e.id == pending; }, req)) {
                    auto an = A.api->answer_join(pending, true);
                    how += ", host got the request, answer " + (an.ok ? std::string("ok") : an.error_code);
                    got = next_event(B, 4000, [&](const Event& e) { return e.type == Event::Type::JoinAccepted || e.type == Event::Type::JoinDeclined; }, ev);
                    how += got ? (ev.type == Event::Type::JoinAccepted ? ", join_accepted" : ", join_declined") : ", no event for B";
                } else {
                    how += ", the host never got the request";
                    got = false;
                }
            }
            if (got && ev.type == Event::Type::JoinAccepted) {
                B.link.reset();
                B.link_events.clear();
                B.link = RelayLink::join(deps(B, "g3-" + l1.listing_id), ev.ticket, A.tag, ev.host_key_hash);
                settle_ms(4000);
                CHECK(!both_keyed(b_slot) && B.link->state() != LinkState::Ready, "a kicked player got back into the room");
                how += ", relay state " + std::to_string(int(B.link->state()));
            }
            say("kicked player asks again: %s", how.c_str());
        }

        // ---- 9. a new room: B joins again with a new ticket, exchange again ----
        say("A leaves room 1 and makes a new one");
        A.link->leave();
        CHECK(wait_until(5000, [&] { return A.link->state() == LinkState::Closed; }), "A's link did not close after leave");
        B.link.reset();
        B.link_events.clear();
        A.link.reset();
        A.link_events.clear();
        A.events.clear();
        B.events.clear();
        Listed l2 = publish_and_room();
        CHECK(l2.host_ticket.room != l1.host_ticket.room, "the new listing got the old (closed) room");
        A.link = RelayLink::host(deps(A, l2.host_ticket.room), l2.host_ticket.ticket);
        REQUIRE(A.link->state() != LinkState::Failed, "host link: " + A.link->error());
        REQUIRE(wait_until(10000, [&] { return A.link->state() == LinkState::Ready; }), "the host never connected (room 2)");
        got = false;
        ask_to_join(l2.listing_id, true, acc, got, ans_ok);
        REQUIRE(ans_ok && got && acc.type == Event::Type::JoinAccepted, "B did not get join_accepted for room 2");
        B.link = RelayLink::join(deps(B, "g4-" + l2.listing_id), acc.ticket, A.tag, acc.host_key_hash);
        REQUIRE(B.link->state() != LinkState::Failed, "join link: " + B.link->error());
        REQUIRE(wait_until(15000, [&] { return both_keyed(B.link->slot()); }), "room 2: not keyed");
        const int b2 = B.link->slot();
        CHECK(B.pins->pinned(A.tag) && *B.pins->pinned(A.tag) == A.id->keys().pub, "pin still matches");
        exchange(200, 2, b2, "room 2 exchange");

        // ---- 10. SIGTERM: DRAIN, GONE(restart), restart on the same database and secret, both resume (A first) ----
        say("SIGTERM to the server");
        const int seq_term = seq;
        const std::uint32_t epoch_pre = A.link->epoch();
        server.term();
        int exit_code = -1;
        std::uint32_t round = 3;
        // Keep exchanging during the drain: the relay still relays for drain_s.
        {
            auto ca = A.link->carrier();
            auto cb = B.link->carrier();
            int sent_a = 0, sent_b = 0, got_a = 0, got_b = 0;
            const auto until = deadline_in(15000);
            const bool drain_seen = wait_until(8000, [&] { return A.link->state() == LinkState::Ready && A.count(Kind::Drain) > 0 && B.count(Kind::Drain) > 0; });
            CHECK(drain_seen, "no DRAIN on both links (A %d, B %d)", A.count(Kind::Drain), B.count(Kind::Drain));
            for (int i = 0; i < 20 && Clk::now() < until; i++) {
                if (A.link->state() == LinkState::Ready) {
                    ca.send(std::uint64_t(b2), make_msg('a', std::uint8_t(round), std::uint32_t(i)));
                    sent_a++;
                }
                if (B.link->state() == LinkState::Ready) {
                    cb.send(0, make_msg('b', std::uint8_t(round), std::uint32_t(i)));
                    sent_b++;
                }
                settle_ms(10);
            }
            settle_ms(300);
            std::uint64_t peer;
            Bytes m;
            while (cb.receive(peer, m)) got_b += m.size() > 8 && m[2] == 'a' && m[3] == std::uint8_t(round);
            while (ca.receive(peer, m)) got_a += m.size() > 8 && m[2] == 'b' && m[3] == std::uint8_t(round);
            CHECK(sent_a > 0 && sent_b > 0 && got_b == sent_a && got_a == sent_b, "messages during the drain: host sent %d guest got %d, guest sent %d host got %d", sent_a, got_b, sent_b, got_a);
        }
        const SeenLinkEvent* da = A.first(Kind::Drain);
        const SeenLinkEvent* db = B.first(Kind::Drain);
        CHECK(da && db && da->ev.value == kDrainSeconds && db->ev.value == kDrainSeconds, "DRAIN seconds %u/%u (want %d)", da ? da->ev.value : 0,
              db ? db->ev.value : 0, kDrainSeconds);
        auto restart_seen = [&](Player& p) {
            for (const auto& e : p.link_events)
                if (e.seq > seq_term && e.ev.kind == Kind::Reconnecting && e.ev.reason == 7) return true;
            return false;
        };
        CHECK(wait_until(15000, [&] { return restart_seen(A) && restart_seen(B); }), "GONE(restart) was not seen by both (A %d, B %d)", restart_seen(A), restart_seen(B));
        say("DRAIN and GONE(restart) seen by both; waiting for the server to exit");
        CHECK(wait_until(15000, [&] { return server.reaped(exit_code); }), "the server did not exit after SIGTERM");
        CHECK(server.pid == 0 && exit_code == 0, "server exit code %d (want 0)", exit_code);
        say("restart the server on the same database and secret");
        REQUIRE(server.start(), "the server did not come up again (see its log)");
        const bool resumed = wait_until(30000, [&] { return A.count(Kind::Resumed) > 0 && B.count(Kind::Resumed) > 0; });
        CHECK(resumed, "both did not resume (A resumed %d, B resumed %d; states %d/%d)", A.count(Kind::Resumed), B.count(Kind::Resumed), int(A.link->state()),
              int(B.link->state()));
        const SeenLinkEvent* ra = A.first(Kind::Resumed, seq_term + 1);
        const SeenLinkEvent* rb = B.first(Kind::Resumed, seq_term + 1);
        CHECK(ra && rb && ra->seq < rb->seq, "the host resumes first (A at %d, B at %d)", ra ? ra->seq : -1, rb ? rb->seq : -1);
        CHECK(A.count(Kind::ResumeFailed) == 0 && B.count(Kind::ResumeFailed) == 0 && A.count(Kind::Closed) == 0 && B.count(Kind::Closed) == 0, "a resume failed or a link closed");
        REQUIRE(wait_until(20000, [&] { return both_keyed(b2) && A.link->epoch() > epoch_pre; }),
                "not keyed again after the restart (epochs " + std::to_string(A.link->epoch()) + "/" + std::to_string(B.link->epoch()) + ")");
        say("both resumed (A first), new epoch %u", A.link->epoch());
        // (the host rekeys on the resume and again for the guest's KEYX: messages sent in between are lost, the Session above resends)
        REQUIRE(wait_stable(b2, 20000), "the epoch did not settle after the restart");
        exchange(300, 4, b2, "exchange after the restart");

        // ---- 11. invitation: the answer names the invitee's key, and that name alone lets the host key the guest ----
        say("invite B into a new room");
        {
            B.link->leave();
            A.link->leave();
            CHECK(wait_until(5000, [&] { return A.link->state() == LinkState::Closed && B.link->state() == LinkState::Closed; }), "room 2 links did not close");
            A.link.reset();
            B.link.reset();
            B.link_events.clear();
            A.names.clear();  // (nothing learned from the join requests helps below)
            std::string typed = B.tag;  // spelled another way: the server resolves it and names the registered tag
            for (char& ch : typed) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            REQUIRE(typed != B.tag, "no other spelling of " + B.tag);
            auto room = A.api->create_room_for_invite(typed);
            REQUIRE(room.ok, "create invite room: " + room.error_code + " " + room.message);
            CHECK(room.value.invitee.tag == B.tag, "the create answer names %s, not %s", room.value.invitee.tag.c_str(), B.tag.c_str());
            CHECK(room.value.invitee.key_hash == B.hash(), "the create answer's key_hash is not the hash of B's key");
            auto inv = A.api->invite(room.value.room, typed);
            REQUIRE(inv.ok, "invite: " + inv.error_code + " " + std::to_string(inv.status));
            CHECK(inv.value.tag == B.tag, "the invite answer names %s, not %s", inv.value.tag.c_str(), B.tag.c_str());
            CHECK(inv.value.key_hash == B.hash(), "the invite answer's key_hash is not the hash of B's key");
            A.names[inv.value.key_hash] = inv.value.tag;
            Event iv;
            REQUIRE(next_event(B, 8000, [&](const Event& e) { return e.type == Event::Type::Invite && e.room == room.value.room; }, iv), "B got no invite");
            CHECK(iv.tag == A.tag, "invite tag %s", iv.tag.c_str());
            auto g = B.api->accept_invite(room.value.room);
            REQUIRE(g.ok, "accept invite: " + g.error_code + " " + g.message);
            CHECK(g.value.host_key_hash == A.hash(), "the invitation's host_key_hash is not the hash of A's key");
            A.link = RelayLink::host(deps(A, room.value.room), room.value.ticket);
            REQUIRE(A.link->state() != LinkState::Failed, "host link: " + A.link->error());
            REQUIRE(wait_until(10000, [&] { return A.link->state() == LinkState::Ready; }), "the host never connected (invite room)");
            B.link = RelayLink::join(deps(B, "g5-" + room.value.room), g.value.ticket, A.tag, g.value.host_key_hash);
            REQUIRE(B.link->state() != LinkState::Failed, "join link: " + B.link->error());
            REQUIRE(wait_until(15000, [&] { return both_keyed(B.link->slot()); }), "invite room: not keyed");
            exchange(50, 5, B.link->slot(), "invited exchange");
        }

        // ---- 12. DELETE /v1/me for B (after the restart; if the warm-up still runs, the Api waits it out inside the call) ----
        say("DELETE /v1/me for B");
        {
            auto before = A.api->friends();  // (so that the empty list below is the deletion's doing)
            CHECK(before.ok && before.value.size() == 1 && before.value[0].tag == B.tag, "A does not list B before the deletion (%s, %zu)",
                  before.error_code.c_str(), before.value.size());
            auto del = B.api->delete_me();
            CHECK(del.ok, "DELETE /v1/me: %s %d", del.error_code.c_str(), del.status);
            auto again = B.api->friends();
            CHECK(!again.ok && again.error_code == "unauthorized", "B's key still works after the deletion (%s %d)", again.error_code.c_str(), again.status);
            auto fa = A.api->friends();
            CHECK(fa.ok && fa.value.empty(), "A still lists %zu friends after B's account was deleted", fa.value.size());
            std::string err;
            CHECK(B.id->forget(&err), "forget: %s", err.c_str());
            CHECK(!fs::exists(B.dir / "online_key.bin"), "B's key file is still there");
            B.link->leave();
            wait_until(3000, [&] { return B.link->state() == LinkState::Closed; });
        }

        // ---- 13. A's skewed clock: still corrected, still working after a restart of the server ----
        {
            CHECK(std::llabs(A.api->clock_offset_ms() + 90'000) < 3000, "A's offset after everything: %lld ms", (long long)A.api->clock_offset_ms());
            auto fr = A.api->friend_requests();
            CHECK(fr.ok, "A's signed request with the corrected clock: %s %d", fr.error_code.c_str(), fr.status);
            CHECK(std::llabs(A.server_ms() - std::int64_t(Clock().now_ms())) < 3000, "A's server-scale time is off");
            // A fresh Api with the same skewed clock and no offset yet: the 401 clock answer teaches it again.
            ApiConfig cfg;
            cfg.base_url = "http://127.0.0.1:" + std::to_string(server.http_port);
            cfg.audience = "interop.test";
            cfg.build_header = "1";
            cfg.scratch = A.dir / "scratch";
            Api fresh(cfg, *A.id, Transport{}, &A.clock);
            CHECK(fresh.clock_offset_ms() == 0, "fresh Api starts at offset 0");
            auto fl = fresh.friends();
            CHECK(fl.ok && std::llabs(fresh.clock_offset_ms() + 90'000) < 3000, "fresh Api: %s %d offset %lld", fl.error_code.c_str(), fl.status,
                  (long long)fresh.clock_offset_ms());
        }
        A.link->leave();
        wait_until(3000, [&] { return A.link->state() == LinkState::Closed; });
        say("done");
    }
};

int free_ports() {
    auto bind0 = [](int type) -> int {
        const int s = socket(AF_INET, type, 0);
        if (s < 0) return -1;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        socklen_t n = sizeof a;
        if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || getsockname(s, reinterpret_cast<sockaddr*>(&a), &n) != 0) {
            close(s);
            return -1;
        }
        const int port = ntohs(a.sin_port);
        close(s);
        return port;
    };
    const int tcp = bind0(SOCK_STREAM), udp = bind0(SOCK_DGRAM);
    if (tcp < 0 || udp < 0) return 1;
    std::printf("%d %d\n", tcp, udp);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--free-ports") return free_ports();
    if (argc != 6) {
        std::fprintf(stderr, "usage: online_interop --free-ports | <server binary> <config> <workdir> <http port> <relay port>\n");
        return 2;
    }
    if (!crypto_init()) {
        std::fprintf(stderr, "crypto_init failed\n");
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGALRM, on_alarm);
    alarm(kOverallSeconds);
    Scenario sc;
    sc.server.bin = argv[1];
    sc.server.config = argv[2];
    sc.work = argv[3];
    sc.server.http_port = std::atoi(argv[4]);
    sc.relay_port = std::atoi(argv[5]);
    sc.server.log = sc.work / "server.log";
    sc.server.pidfile = sc.work / "server.pid";
    bool aborted = false;
    try {
        sc.run();
    } catch (const Abort&) {
        aborted = true;
    }
    // Never leave the server running: stop it here (the script's trap is the second line of defence).
    sc.server.stop_hard();
    if (failures || aborted) {
        std::fprintf(stderr, "online_interop: %d check(s) failed%s\n", failures, aborted ? ", scenario aborted" : "");
        const std::string log = slurp(sc.server.log);
        const std::size_t from = log.size() > 3000 ? log.size() - 3000 : 0;
        std::fprintf(stderr, "---- server log (last lines; it holds counters only, no addresses, keys or tags) ----\n%s----\n", log.substr(from).c_str());
        return 1;
    }
    std::puts("online_interop: all checks passed");
    return 0;
}

#endif  // __linux__
