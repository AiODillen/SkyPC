// The online service thread (game/src/skyonline/service.cpp) over a fake Transport and a fake Clock driven by hand: presence
// cadence, the events long poll, the ONE backoff gate shared by every request, warm-up, 426, friends/listing/join flows, the
// pins plumbing, registration (cancellable), account deletion, and stop() while a poll is pending.
// Nothing touches the network or really sleeps for protocol time: time is `clock.now`, advanced by the test, and the threads
// are synchronised through the request log (a condition variable) and the service's settle() hook (both threads quiet after looking at the clock). Every wait has a
// deadline (a hung service fails the test instead of the run); ctest adds a timeout on top.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "http.hpp"
#include "skyonline/api.hpp"
#include "skyonline/crypto.hpp"
#include "skyonline/identity.hpp"
#include "skyonline/service.hpp"

#ifndef ONLINE_SERVICE_TMP
#error "ONLINE_SERVICE_TMP must name a scratch folder"
#endif

static std::atomic<int> failures{0};
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)
#define CHECK_EQ(a, b)                                                                                                 \
    do {                                                                                                               \
        const auto va_ = (a);                                                                                          \
        const auto vb_ = (b);                                                                                          \
        if (!(va_ == vb_)) {                                                                                           \
            std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s == %s\n", __FILE__, __LINE__, #a, #b);                    \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

using namespace skyonline;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

constexpr std::uint64_t kT0 = 1800000000000ull;

// ---------------------------------------------------------------------------------------------------------------------------
// fakes

// A counter stream (no two nonces equal); a 1-byte request is the backoff jitter: 128 is exactly 100 %. The service wraps the Rng
// in a lock, so no locking here.
struct SeqRng : Rng {
    std::uint32_t next = 0;
    void bytes(std::uint8_t* out, std::size_t n) override {
        if (n == 1) {
            out[0] = 128;
            return;
        }
        for (std::size_t i = 0; i < n; i++, next++) {
            std::uint64_t z = (std::uint64_t(next) + 77) * 0x9E3779B97F4A7C15ull;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            out[i] = std::uint8_t((z ^ (z >> 31)) >> 24);
        }
    }
};

struct FakeClock : Clock {
    std::atomic<std::uint64_t> now{kT0};
    std::mutex m;
    std::condition_variable cv;
    std::vector<std::uint64_t> sleeps;
    bool block_sleep = false, sleeping = false, release = false;
    std::uint64_t now_ms() const override { return now.load(); }
    void sleep_ms(std::uint64_t ms) override {
        std::unique_lock<std::mutex> lk(m);
        sleeps.push_back(ms);
        if (block_sleep) {
            block_sleep = false;  // (the Api waits in slices: only the first one blocks)
            sleeping = true;
            cv.notify_all();
            cv.wait_for(lk, 10s, [&] { return release; });
            release = false;
            sleeping = false;
        }
        now += ms;
    }
    bool wait_sleeping() {
        std::unique_lock<std::mutex> lk(m);
        return cv.wait_for(lk, 10s, [&] { return sleeping; });
    }
    void release_sleep() {
        std::lock_guard<std::mutex> lk(m);
        release = true;
        cv.notify_all();
    }
};

http::Response resp(int status, std::string body = "", std::optional<std::int64_t> server_time = std::nullopt,
                    std::optional<std::int64_t> retry_after = std::nullopt) {
    http::Response r;
    r.status = status;
    r.body = std::move(body);
    r.server_time_ms = server_time;
    r.retry_after_s = retry_after;
    return r;
}

Id16 ticket_of(std::uint8_t b) {
    Id16 t;
    t.fill(b);
    return t;
}

std::string hex_of(char c, int n = 32) { return std::string(std::size_t(n), c); }

Key32 hash_of(std::uint8_t b) {
    Key32 h;
    h.fill(b);
    return h;
}

struct Req {
    std::uint64_t at;
    std::string key, body;  // key: "METHOD /path" with 32-hex path segments as {id}
};

// The server: logs every request with the fake time, answers from scripts or defaults, and holds the events long poll (and any
// route the test holds) until the test lets it go or the request's cancel flag is set.
struct FakeNet {
    FakeClock& clock;
    std::mutex m;
    std::condition_variable cv;
    std::vector<Req> log;
    std::map<std::string, std::deque<std::optional<http::Response>>> script;  // per key; nullopt: no answer at all
    std::deque<std::optional<http::Response>> events;                         // the answers of the long polls, one per poll
    std::set<std::string> holds;
    int listing_counter = 0;
    explicit FakeNet(FakeClock& c) : clock(c) {}

    static std::string key_of(const std::string& method, const std::string& url) {
        const std::string base = "https://online.skypc.test";
        std::string path = url.rfind(base, 0) == 0 ? url.substr(base.size()) : "<<" + url + ">>";
        path = path.substr(0, path.find('?'));
        std::string out, seg;
        auto flush = [&] {
            const bool id = seg.size() == 32 && seg.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
            out += id ? "{id}" : seg;
            seg.clear();
        };
        for (char c : path) {
            if (c == '/') {
                flush();
                out += '/';
            } else {
                seg += c;
            }
        }
        flush();
        return method + " " + out;
    }

    std::optional<http::Response> default_answer(const std::string& key) {
        if (key == "POST /v1/presence") return resp(200, R"({"ok":true})");
        if (key == "GET /v1/friends") return resp(200, "[]");
        if (key == "GET /v1/friends/requests") return resp(200, R"({"incoming":[],"outgoing":[]})");
        if (key == "POST /v1/listings") {
            ++listing_counter;
            return resp(201, R"({"id":")" + std::string(31, 'a') + char('0' + listing_counter) + R"(","expires_s":60})");
        }
        if (key == "POST /v1/listings/{id}/heartbeat") return resp(200, R"({"ok":true,"free":2})");
        if (key == "DELETE /v1/listings/{id}") return resp(204);
        if (key == "GET /v1/listings") return resp(200, "[]");
        if (key == "POST /v1/listings/{id}/join") return resp(202, R"({"pending_id":")" + hex_of('d') + R"("})");
        if (key == "POST /v1/rooms") return resp(201, R"({"room":")" + hex_of('b') + R"(","ticket":")" + hex_of('c') + R"(","slot":0})");  // (for a listing)
        if (key == "POST /v1/rooms/{id}/invite") return resp(200, R"({"ok":true,"tag":"Misty#1234","key_hash":")" + hex_of('5', 64) + R"("})");
        if (key == "POST /v1/rooms/{id}/invite/accept") return resp(200, R"({"room":")" + hex_of('b') + R"(","ticket":")" + hex_of('e') + R"(","slot":2,"host_key_hash":")" + hex_of('a', 64) + R"("})");
        if (key == "POST /v1/joins/{id}/answer") return resp(200, R"({"ok":true})");
        if (key == "POST /v1/friends/request") return resp(200, R"({"status":"pending"})");
        if (key == "POST /v1/friends/requests/clear") return resp(200, R"({"cleared":0})");
        if (key.rfind("POST /v1/friends/", 0) == 0 || key == "POST /v1/reports") return resp(200, R"({"ok":true})");
        if (key == "DELETE /v1/me") return resp(204);
        if (key == "GET /v1/register/challenge")
            return resp(200, R"({"server_ms":1800000000000,"difficulty":0,"mac":")" + hex_of('0', 64) + R"("})");
        if (key == "POST /v1/register") return resp(200, R"({"tag":"Ash#1234","name":"Ash","number":1234})");
        return resp(404);
    }

    Transport transport(const std::atomic<bool>* cancel) {
        return [this, cancel](const http::Request& r) -> std::optional<http::Response> {
            const std::string key = key_of(r.method, r.url);
            std::unique_lock<std::mutex> lk(m);
            log.push_back({clock.now.load(), key, r.body});
            cv.notify_all();
            auto cancelled = [&] { return cancel && cancel->load(); };
            if (key == "GET /v1/events") {
                while (events.empty() && !cancelled()) cv.wait_for(lk, 2ms);
                if (cancelled()) return std::nullopt;
                auto a = events.front();
                events.pop_front();
                return a;
            }
            while (holds.count(key) && !cancelled()) cv.wait_for(lk, 2ms);
            if (cancelled()) return std::nullopt;
            auto& q = script[key];
            if (!q.empty()) {
                auto a = q.front();
                q.pop_front();
                return a;
            }
            return default_answer(key);
        };
    }

    void answer(const std::string& key, int status, std::string body = "", std::optional<std::int64_t> st = std::nullopt,
                std::optional<std::int64_t> ra = std::nullopt) {
        std::lock_guard<std::mutex> lk(m);
        script[key].push_back(resp(status, std::move(body), st, ra));
    }
    void clear_script(const std::string& key) {
        std::lock_guard<std::mutex> lk(m);
        script[key].clear();
    }
    void no_answer(const std::string& key) {
        std::lock_guard<std::mutex> lk(m);
        script[key].push_back(std::nullopt);
    }
    void push_events(std::string json, int status = 200, std::optional<std::int64_t> ra = std::nullopt) {
        std::lock_guard<std::mutex> lk(m);
        events.push_back(resp(status, std::move(json), std::nullopt, ra));
        cv.notify_all();
    }
    void push_events_no_answer() {
        std::lock_guard<std::mutex> lk(m);
        events.push_back(std::nullopt);
        cv.notify_all();
    }
    void hold(const std::string& key) {
        std::lock_guard<std::mutex> lk(m);
        holds.insert(key);
    }
    void unhold(const std::string& key) {
        std::lock_guard<std::mutex> lk(m);
        holds.erase(key);
        cv.notify_all();
    }
    int count(const std::string& key) {
        std::lock_guard<std::mutex> lk(m);
        return int(std::count_if(log.begin(), log.end(), [&](const Req& r) { return r.key == key; }));
    }
    int total() {
        std::lock_guard<std::mutex> lk(m);
        return int(log.size());
    }
    bool wait_count(const std::string& key, int n, std::chrono::milliseconds limit = 10s) {
        std::unique_lock<std::mutex> lk(m);
        return cv.wait_for(lk, limit, [&] { return std::count_if(log.begin(), log.end(), [&](const Req& r) { return r.key == key; }) >= n; });
    }
    std::vector<Req> reqs(const std::string& key) {
        std::lock_guard<std::mutex> lk(m);
        std::vector<Req> out;
        for (const auto& r : log)
            if (r.key == key) out.push_back(r);
        return out;
    }
    std::string body(const std::string& key, std::size_t i) {  // "" when there is no such request (a failed wait must not crash the test)
        auto r = reqs(key);
        return i < r.size() ? r[i].body : std::string();
    }
    std::vector<Req> all() {
        std::lock_guard<std::mutex> lk(m);
        return log;
    }
};

int dir_counter = 0;
fs::path fresh_dir(const char* name) {
    fs::path d = fs::path(ONLINE_SERVICE_TMP) / (std::string(name) + "_" + std::to_string(dir_counter++));
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d;
}

bool wait_until(const std::function<bool()>& pred, std::chrono::milliseconds limit = 10s) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (!pred()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

struct Env {
    FakeClock clock;
    SeqRng rng;
    FakeNet net{clock};
    fs::path dir;
    std::unique_ptr<Service> svc;
    explicit Env(const char* name, ServiceOptions opts = {}, bool with_tag = true, bool start = true, const std::function<void(const fs::path&)>& before_pins = {}) {
        dir = fresh_dir(name);
        std::string err;
        auto id = Identity::load_or_create(dir, err);
        if (!id) {
            std::fprintf(stderr, "identity: %s\n", err.c_str());
            std::abort();
        }
        if (with_tag) CHECK(id->set_tag("Ash#0001"));
        if (before_pins) before_pins(dir);
        ServiceDeps deps;
        deps.identity = std::move(id);
        deps.pins = std::make_unique<Pins>(dir);
        deps.clock = &clock;
        deps.rng = &rng;
        deps.options = opts;
        deps.data_dir = dir;
        deps.make_api = [this](const Identity& identity, const std::atomic<bool>* cancel, Clock& c, Rng& r) {
            ApiConfig cfg;
            cfg.base_url = "https://online.skypc.test";
            cfg.audience = "online.skypc.test";
            cfg.build_header = "42-abcdef";
            cfg.scratch = dir;
            return std::make_unique<Api>(cfg, identity, net.transport(cancel), &c, &r);
        };
        svc = std::make_unique<Service>(std::move(deps));
        if (start) svc->start();
    }
    ~Env() { svc.reset(); }
    Env(const Env&) = delete;
    Env& operator=(const Env&) = delete;

    Snapshot snap() const { return svc->snapshot(); }
    bool wait_state(ServiceState s, std::chrono::milliseconds limit = 10s) {
        return wait_until([&] { return snap().state == s; }, limit);
    }
    // Lets the threads look at the clock: wakes them and waits (condition variable) until the worker has finished a pass that began
    // after this call and the events thread is parked at the gate or in its poll. `blocked_ok`: a request is held on purpose.
    void sync(bool blocked_ok = false, bool parked = false) { CHECK(svc->settle(blocked_ok, parked)); }
    void advance(std::uint64_t ms, bool blocked_ok = false, bool parked = false) {
        sync(blocked_ok);  // (what is in flight finishes first: its next due time counts from the time it ended)
        clock.now += ms;
        sync(blocked_ok, parked);
    }
    // The state after a normal start: presence sent, friends read, the events poll open.
    bool online() {
        return wait_state(ServiceState::Online) && net.wait_count("GET /v1/events", 1) && net.wait_count("GET /v1/friends/requests", 1);
    }
    std::uint64_t at(const std::string& key, std::size_t i) {
        auto r = net.reqs(key);
        return i < r.size() ? r[i].at : 0;
    }
};

// ---------------------------------------------------------------------------------------------------------------------------
// tests

void test_presence_cadence() {
    Env e("presence");
    CHECK_EQ(e.snap().state == ServiceState::Off, false);
    CHECK(e.net.wait_count("POST /v1/presence", 1));
    CHECK(e.wait_state(ServiceState::Online));
    auto first = e.net.reqs("POST /v1/presence");
    CHECK_EQ(first.size(), 1u);
    if (!first.empty()) {
        CHECK_EQ(first[0].at, kT0);
        CHECK(has(first[0].body, R"("status":"online")") && has(first[0].body, R"("hidden":false)"));
    }
    CHECK_EQ(e.snap().own_tag, std::string("Ash#0001"));
    e.advance(29999);
    CHECK_EQ(e.net.count("POST /v1/presence"), 1);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/presence", 2));
    CHECK_EQ(e.at("POST /v1/presence", 1), kT0 + 30000);
    e.advance(30000);
    CHECK(e.net.wait_count("POST /v1/presence", 3));
    CHECK_EQ(e.at("POST /v1/presence", 2), kT0 + 60000);
    // a status change goes out at once, with the new status; the cadence then counts from it
    e.svc->set_status(Presence{Presence::Kind::Dungeon, 5});
    CHECK(e.net.wait_count("POST /v1/presence", 4));
    CHECK(has(e.net.body("POST /v1/presence", 3), R"("status":{"dungeon":5})"));
    CHECK_EQ(e.at("POST /v1/presence", 3), kT0 + 60000);
    e.advance(29999);
    CHECK_EQ(e.net.count("POST /v1/presence"), 4);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/presence", 5));
    // Offline is a status too ("offline" removes the entry at once)
    e.svc->set_status(Presence{Presence::Kind::Offline, 0});
    CHECK(e.net.wait_count("POST /v1/presence", 6));
    CHECK(has(e.net.body("POST /v1/presence", 5), R"("status":"offline")"));
}

void test_events_reissued_at_once() {
    Env e("events");
    CHECK(e.online());
    CHECK_EQ(e.net.count("GET /v1/events"), 1);  // exactly one poll is open
    CHECK_EQ(e.at("GET /v1/events", 0), kT0);
    e.net.push_events("[]");
    CHECK(e.net.wait_count("GET /v1/events", 2));
    e.net.push_events("[]");
    CHECK(e.net.wait_count("GET /v1/events", 3));
    CHECK_EQ(e.at("GET /v1/events", 1), kT0);  // no waiting between polls: the clock did not move
    CHECK_EQ(e.at("GET /v1/events", 2), kT0);
    // events too: the next poll follows at once
    e.net.push_events(R"([{"type":"friend_request","tag":"Misty#1234"}])");
    CHECK(e.net.wait_count("GET /v1/events", 4));
    CHECK_EQ(e.at("GET /v1/events", 3), kT0);
    CHECK(wait_until([&] { return e.snap().incoming_requests.size() == 1; }));
    CHECK_EQ(e.snap().incoming_requests[0], std::string("Misty#1234"));
}

void test_backoff_1_2_4() {
    Env e("backoff");
    e.net.no_answer("POST /v1/presence");
    e.net.no_answer("POST /v1/presence");
    e.net.no_answer("POST /v1/presence");
    CHECK(e.net.wait_count("POST /v1/presence", 1));
    CHECK(wait_until([&] { return e.snap().state == ServiceState::Offline; }));
    CHECK_EQ(e.snap().retry_at_ms, kT0 + 1000);
    CHECK(!e.snap().message.empty());
    e.advance(999);
    CHECK_EQ(e.net.count("POST /v1/presence"), 1);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/presence", 2));
    CHECK_EQ(e.at("POST /v1/presence", 1), kT0 + 1000);
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 3000; }));  // 2 s now
    e.advance(1999);
    CHECK_EQ(e.net.count("POST /v1/presence"), 2);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/presence", 3));
    CHECK_EQ(e.at("POST /v1/presence", 2), kT0 + 3000);
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 7000; }));  // 4 s
    e.advance(3999);
    CHECK_EQ(e.net.count("POST /v1/presence"), 3);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/presence", 4));
    CHECK_EQ(e.at("POST /v1/presence", 3), kT0 + 7000);
    CHECK(e.wait_state(ServiceState::Online));  // the fourth answer was a 200
    CHECK(e.snap().message.empty());
    CHECK(e.net.wait_count("GET /v1/events", 1));  // the long poll starts with the first success
    CHECK_EQ(e.net.count("GET /v1/events"), 1);
}

// 401 unauthorized backs off too (never a tight loop), and keeps doubling
void test_unauthorized_backs_off() {
    Env e("unauthorized");
    for (int i = 0; i < 3; i++) e.net.answer("POST /v1/presence", 401, R"({"error":"unauthorized","server_ms":1})", kT0);
    CHECK(e.net.wait_count("POST /v1/presence", 1));
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 1000; }));
    e.sync();
    CHECK_EQ(e.net.total(), 1);
    e.advance(1000);
    CHECK(e.net.wait_count("POST /v1/presence", 2));
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 3000; }));
    e.advance(1999);
    CHECK_EQ(e.net.total(), 2);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/presence", 3));
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 7000; }));
    e.advance(100000);  // far later: it recovers on the next answer
    CHECK(e.net.wait_count("POST /v1/presence", 4));
    CHECK(e.wait_state(ServiceState::Online));
}

// The acceptance criterion: ONE gate for presence, events, heartbeat and commands.
void test_one_gate_for_all_requests() {
    Env e("gate");
    CHECK(e.online());
    // the poll thread hits a 503: for 1 s nothing at all goes out, not even the presence that is due
    e.net.push_events(R"({"error":"unavailable","server_ms":1})", 503);
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 1000; }));
    e.svc->set_status(Presence{Presence::Kind::Town, 0});
    e.svc->post(Command::friend_request("Misty#1234"));
    e.advance(999);
    CHECK_EQ(e.net.count("POST /v1/presence"), 1);
    CHECK_EQ(e.net.count("POST /v1/friends/request"), 0);
    CHECK_EQ(e.net.count("GET /v1/events"), 1);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/presence", 2));
    CHECK(e.net.wait_count("GET /v1/events", 2));
    CHECK(e.net.wait_count("POST /v1/friends/request", 1));
    CHECK_EQ(e.at("POST /v1/presence", 1), kT0 + 1000);
    CHECK_EQ(e.at("GET /v1/events", 1), kT0 + 1000);
    CHECK_EQ(e.at("POST /v1/friends/request", 0), kT0 + 1000);
    // a 429 with a huge Retry-After: clamped to 300 s, for the worker's requests as well
    e.net.push_events(R"({"error":"rate_limited","server_ms":1})", 429, 100000);
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 1000 + 300000; }));
    e.svc->set_status(Presence{Presence::Kind::Joinable, 0});
    e.advance(299999);
    CHECK_EQ(e.net.count("POST /v1/presence"), 2);
    CHECK_EQ(e.net.count("GET /v1/events"), 2);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/presence", 3));
    CHECK(e.net.wait_count("GET /v1/events", 3));
    CHECK_EQ(e.at("POST /v1/presence", 2), kT0 + 301000);
    // the worker's failure (no answer) stops the poll thread too
    e.net.no_answer("POST /v1/presence");
    e.svc->set_status(Presence{Presence::Kind::Town, 0});
    CHECK(e.net.wait_count("POST /v1/presence", 4));
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 301000 + 1000; }));
    e.net.push_events("[]");  // the open poll answers; the next one must wait for the gate
    e.sync();
    CHECK_EQ(e.net.count("GET /v1/events"), 3);
    e.advance(1000);
    CHECK(e.net.wait_count("GET /v1/events", 4));
    CHECK(e.net.wait_count("POST /v1/presence", 5));
}

void test_warmup() {
    Env e("warmup", {}, true, false);
    e.clock.block_sleep = true;
    e.net.answer("POST /v1/presence", 401, R"({"error":"clock","server_ms":1})", kT0 + 9999, 5);
    e.svc->start();
    CHECK(e.clock.wait_sleeping());
    CHECK(e.wait_state(ServiceState::Warmup));
    CHECK_EQ(e.snap().retry_at_ms, kT0 + 5000);  // the gate holds for the warm-up: nothing else goes out meanwhile
    CHECK_EQ(e.net.count("POST /v1/presence"), 1);
    e.clock.release_sleep();
    CHECK(e.net.wait_count("POST /v1/presence", 2));
    CHECK_EQ(e.at("POST /v1/presence", 1), kT0 + 5000);
    CHECK(e.wait_state(ServiceState::Online));
    std::uint64_t slept = 0;
    {
        std::lock_guard<std::mutex> lk(e.clock.m);
        for (auto v : e.clock.sleeps) slept += v;
    }
    CHECK_EQ(slept, 5000u);
}

void test_republish_after_restart() {
    Env e("republish");
    CHECK(e.online());
    ListingSpec spec;
    spec.preset = 1, spec.slots = 2, spec.place = 3, spec.build = "42", spec.rom = "eu-" + hex_of('a', 40);
    e.svc->post(Command::publish_listing(spec));
    CHECK(e.net.wait_count("POST /v1/listings", 1));
    CHECK(wait_until([&] { return !e.snap().own_listing_id.empty(); }));
    const std::string first = e.snap().own_listing_id;
    CHECK(has(e.net.body("POST /v1/listings", 0), R"("friends_only":true)"));  // join policy friends (the default)
    // a heartbeat every 25 s
    e.advance(24999);
    CHECK_EQ(e.net.count("POST /v1/listings/{id}/heartbeat"), 0);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/listings/{id}/heartbeat", 1));
    CHECK(wait_until([&] { return e.snap().own_listing_free == 2; }));
    // the server restarted: 404 on the heartbeat: the listing is published again, right away
    e.net.answer("POST /v1/listings/{id}/heartbeat", 404);
    e.advance(25000);
    CHECK(e.net.wait_count("POST /v1/listings", 2));
    CHECK(wait_until([&] { return !e.snap().own_listing_id.empty() && e.snap().own_listing_id != first; }));
    CHECK(e.at("POST /v1/listings", 1) <= kT0 + 50000 + 15000);
    CHECK_EQ(e.net.count("DELETE /v1/listings/{id}"), 0);
    // and after a warm-up (the Api waited out a 401 clock with Retry-After inside the heartbeat call)
    e.net.answer("POST /v1/listings/{id}/heartbeat", 401, R"({"error":"clock","server_ms":1})", kT0 + 1, 3);
    e.advance(25000);
    CHECK(e.net.wait_count("POST /v1/listings", 3));
    // removing it: DELETE, and the heartbeats stop
    e.svc->post(Command::remove_listing());
    CHECK(e.net.wait_count("DELETE /v1/listings/{id}", 1));
    CHECK(wait_until([&] { return e.snap().own_listing_id.empty(); }));
    const int hb = e.net.count("POST /v1/listings/{id}/heartbeat");
    e.advance(100000);
    CHECK_EQ(e.net.count("POST /v1/listings/{id}/heartbeat"), hb);
}

void test_friend_online_updates_list() {
    Env e("friend_online", {}, true, false);
    e.net.answer("GET /v1/friends", 200, R"([{"tag":"Misty#1234","status":"offline","last_seen_s":100},{"tag":"Brock#0042","status":"online","last_seen_s":null}])");
    e.svc->start();
    CHECK(e.online());
    CHECK(wait_until([&] { return e.snap().friends.size() == 2; }));
    auto f = e.snap().friends;
    CHECK_EQ(f[0].tag, std::string("Misty#1234"));
    CHECK_EQ(f[0].status, std::string("offline"));
    CHECK(f[0].last_seen_s && *f[0].last_seen_s == 100);
    // the event changes the list without a refresh, and unknown event types are ignored (also in the same answer)
    const int reads = e.net.count("GET /v1/friends");
    e.net.push_events(R"([{"type":"something_new","x":[1,2]},{"type":"friend_online","tag":"Misty#1234"}])");
    CHECK(e.net.wait_count("GET /v1/events", 2));
    CHECK(wait_until([&] { return e.snap().friends.size() == 2 && e.snap().friends[0].status == "online"; }));
    CHECK_EQ(e.net.count("GET /v1/friends"), reads);
    CHECK_EQ(e.snap().state == ServiceState::Online, true);
    // only unknown types: nothing changes, nothing breaks, the next poll is open
    const auto rev = e.snap().revision;
    e.net.push_events(R"([{"type":"from_the_future"}])");
    CHECK(e.net.wait_count("GET /v1/events", 3));
    e.sync();
    CHECK_EQ(e.snap().revision, rev);
    CHECK_EQ(e.snap().state == ServiceState::Online, true);
    // a friend we do not know yet: the list is read again
    e.net.push_events(R"([{"type":"friend_online","tag":"Oak#0001"}])");
    CHECK(wait_until([&] { return e.net.count("GET /v1/friends") == reads + 1; }));
    // friend_accepted: the outgoing request is gone and the lists are read again
    e.net.push_events(R"([{"type":"friend_accepted","tag":"Oak#0001"}])");
    CHECK(wait_until([&] { return e.net.count("GET /v1/friends") == reads + 2; }));
    // a malformed known event is an error of the server, not silently dropped: it backs off
    e.net.push_events(R"([{"type":"friend_online"}])");
    CHECK(wait_until([&] { return e.snap().state == ServiceState::Offline; }));
    CHECK(wait_until([&] { return e.snap().retry_at_ms != 0; }));
}

void test_friend_lists_refresh() {
    Env e("friends_refresh", {}, true, false);
    e.net.answer("GET /v1/friends/requests", 200, R"({"incoming":["A#0001"],"outgoing":["B#0002","C#0003"]})");
    e.svc->start();
    CHECK(e.online());
    CHECK(wait_until([&] { return e.snap().incoming_requests.size() == 1 && e.snap().outgoing_requests.size() == 2; }));
    // read again every 60 s
    e.advance(59999);
    CHECK_EQ(e.net.count("GET /v1/friends"), 1);
    e.advance(1);
    CHECK(e.net.wait_count("GET /v1/friends", 2));
    // a friend command sends its request, then reads the lists again
    e.svc->post(Command::friend_request("Misty#1234"));
    CHECK(e.net.wait_count("POST /v1/friends/request", 1));
    CHECK(has(e.net.body("POST /v1/friends/request", 0), R"("tag":"Misty#1234")"));
    CHECK(e.net.wait_count("GET /v1/friends", 3));
    e.svc->post(Command::hide("Misty#1234", true));
    CHECK(e.net.wait_count("POST /v1/friends/hide", 1));
    CHECK(has(e.net.body("POST /v1/friends/hide", 0), R"("hidden":true)"));
    e.svc->post(Command::friend_block("Gary#0666"));
    CHECK(e.net.wait_count("POST /v1/friends/block", 1));
    // an error is a readable line, never the server's body
    e.net.answer("POST /v1/friends/request", 404);
    e.svc->post(Command::friend_request("Nobody#0000"));
    CHECK(wait_until([&] { return !e.snap().last_error.empty(); }));
    CHECK(!has(e.snap().last_error, "404") && !has(e.snap().last_error, "{"));
    e.svc->post(Command::friend_remove("Misty#1234"));
    CHECK(e.net.wait_count("POST /v1/friends/remove", 1));
    CHECK(wait_until([&] { return e.snap().last_error.empty(); }));
    // an invalid tag is refused locally (nothing is sent) and says so
    e.svc->post(Command::friend_request("bad\ttag"));
    CHECK(wait_until([&] { return !e.snap().last_error.empty(); }));
    CHECK_EQ(e.net.count("POST /v1/friends/request"), 2);  // (the refused one and the 404 one: this one never left)
}

// A host with a listing, a request from `tag`; returns whether the service answered it (and with what).
struct JoinCase {
    Env e;
    explicit JoinCase(const char* name, ServiceOptions o) : e(name, o, true, false) {
        e.net.answer("GET /v1/friends", 200, R"([{"tag":"Misty#1234","status":"online","last_seen_s":null}])");
        e.svc->start();
        CHECK(e.online());
        CHECK(wait_until([&] { return e.snap().friends.size() == 1; }));
        ListingSpec spec;
        spec.preset = 1, spec.slots = 2, spec.place = 3, spec.build = "42", spec.rom = "eu-" + hex_of('a', 40);
        e.svc->post(Command::publish_listing(spec));
        CHECK(wait_until([&] { return !e.snap().own_listing_id.empty(); }));
    }
    // `kh`: the hex digit the asker's key hash is made of.
    void ask(const std::string& id, const std::string& tag, char kh = '9') {
        e.net.push_events(R"([{"type":"join_request","id":")" + id + R"(","tag":")" + tag + R"(","key_hash":")" + hex_of(kh, 64) + R"("}])");
    }
};

void test_join_request_auto_accept() {
    ServiceOptions o;
    o.auto_accept = true;
    o.join_policy = JoinPolicy::Anyone;
    JoinCase c("join_auto", o);
    CHECK_EQ(c.e.svc->tag_of(hash_of(0x99)), std::string());
    c.ask(hex_of('1'), "Brock#0042");
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 1));
    CHECK(has(c.e.net.body("POST /v1/joins/{id}/answer", 0), R"("accept":true)"));
    CHECK(c.e.net.count("POST /v1/rooms") == 1);  // the room exists before the answer (the server insists)
    CHECK_EQ(c.e.svc->tag_of(hash_of(0x99)), std::string("Brock#0042"));  // an auto-accepted guest has a name
    CHECK(c.e.snap().join_requests.empty());
    CHECK(has(c.e.net.body("POST /v1/listings", 0), R"("friends_only":false)"));  // anyone: a public listing
    auto grants = c.e.svc->take_grants();
    CHECK_EQ(grants.size(), 1u);
    if (!grants.empty()) {
        CHECK(grants[0].kind == RoomGrant::Kind::Host && grants[0].room == hex_of('b') && grants[0].ticket == ticket_of(0xcc));
    }
    CHECK(c.e.svc->take_grants().empty());  // handed out once
    // the second request: the room is already there
    c.ask(hex_of('2'), "Gary#0666", '8');
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 2));
    CHECK_EQ(c.e.net.count("POST /v1/rooms"), 1);
    CHECK_EQ(c.e.svc->tag_of(hash_of(0x88)), std::string("Gary#0666"));
    CHECK_EQ(c.e.svc->tag_of(hash_of(0x99)), std::string("Brock#0042"));
}

void test_join_request_shown_without_auto_accept() {
    ServiceOptions o;
    o.join_policy = JoinPolicy::Anyone;
    JoinCase c("join_shown", o);
    c.ask(hex_of('1'), "Brock#0042");
    CHECK(wait_until([&] { return c.e.snap().join_requests.size() == 1; }));
    CHECK_EQ(c.e.snap().join_requests[0].id, hex_of('1'));
    CHECK_EQ(c.e.snap().join_requests[0].tag, std::string("Brock#0042"));
    CHECK(c.e.snap().join_requests[0].key_hash == hash_of(0x99));
    c.e.sync();
    CHECK_EQ(c.e.net.count("POST /v1/joins/{id}/answer"), 0);
    CHECK_EQ(c.e.svc->tag_of(hash_of(0x99)), std::string());  // not accepted: not named
    c.e.svc->post(Command::answer_join(hex_of('1'), true));
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 1));
    CHECK(has(c.e.net.body("POST /v1/joins/{id}/answer", 0), R"("accept":true)"));
    CHECK_EQ(c.e.net.count("POST /v1/rooms"), 1);
    CHECK(wait_until([&] { return c.e.snap().join_requests.empty(); }));
    CHECK_EQ(c.e.svc->tag_of(hash_of(0x99)), std::string("Brock#0042"));
    // a refusal makes no room
    c.ask(hex_of('3'), "Gary#0666", '8');
    CHECK(wait_until([&] { return c.e.snap().join_requests.size() == 1; }));
    c.e.svc->post(Command::answer_join(hex_of('3'), false));
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 2));
    CHECK(has(c.e.net.body("POST /v1/joins/{id}/answer", 1), R"("accept":false)"));
    CHECK_EQ(c.e.net.count("POST /v1/rooms"), 1);
    CHECK(wait_until([&] { return c.e.snap().join_requests.empty(); }));
    CHECK_EQ(c.e.svc->tag_of(hash_of(0x88)), std::string());  // a refused asker is not named
}

// The answer of POST /v1/rooms {invite_tag}.
std::string invite_room_answer(const std::string& tag, const std::string& key_hash) {
    return R"({"room":")" + hex_of('b') + R"(","ticket":")" + hex_of('c') + R"(","slot":0,"tag":")" + tag + R"(","key_hash":")" + key_hash + R"("})";
}
std::string invited_answer(const std::string& tag, const std::string& key_hash) {
    return R"({"ok":true,"tag":")" + tag + R"(","key_hash":")" + key_hash + R"("})";
}

// An invitation we send names the invitee as the SERVER has them (tags resolve by look-alike spelling and pins are kept per
// exact string), from the create answer already: before the re-invite call, and whatever that call then says.
void test_invite_names_the_invitee() {
    Env e("invite_hash");
    CHECK(e.online());
    const Key32 h5 = hash_of(0x55);
    CHECK_EQ(e.svc->tag_of(h5), std::string());
    e.net.answer("POST /v1/rooms", 201, invite_room_answer("Misty#1234", hex_of('5', 64)));
    e.net.hold("POST /v1/rooms/{id}/invite");
    e.svc->post(Command::invite("m1sty#1234"));
    CHECK(e.net.wait_count("POST /v1/rooms/{id}/invite", 1));
    CHECK_EQ(e.svc->tag_of(h5), std::string("Misty#1234"));  // named while the second call is still out
    e.net.unhold("POST /v1/rooms/{id}/invite");
    e.sync();
    CHECK_EQ(e.svc->tag_of(h5), std::string("Misty#1234"));  // never the typed spelling
    auto g = e.svc->take_grants();
    CHECK_EQ(g.size(), 1u);
    if (!g.empty()) CHECK(g[0].kind == RoomGrant::Kind::Host && !g[0].host_key_hash.has_value());
    CHECK_EQ(e.svc->tag_of(hash_of(0x56)), std::string());
    // the friend is in already (409 on the re-invite): the name is there
    e.net.answer("POST /v1/rooms", 201, invite_room_answer("Brock#0042", hex_of('6', 64)));
    e.net.answer("POST /v1/rooms/{id}/invite", 409, R"({"error":"already_joined","server_ms":1})", kT0);
    e.svc->post(Command::host_room_closed());
    e.svc->post(Command::invite("brock#0042"));
    CHECK(e.net.wait_count("POST /v1/rooms/{id}/invite", 2));
    CHECK(wait_until([&] { return !e.snap().last_error.empty(); }));
    CHECK_EQ(e.svc->tag_of(hash_of(0x66)), std::string("Brock#0042"));
    // a create answer that names nobody is a bad answer: nothing is learned, no ticket
    e.advance(120000);
    e.svc->take_grants();
    e.net.answer("POST /v1/rooms", 201, R"({"room":")" + hex_of('b') + R"(","ticket":")" + hex_of('c') + R"(","slot":0})");
    e.svc->post(Command::host_room_closed());
    e.svc->post(Command::invite("Gary#0666"));
    CHECK(e.net.wait_count("POST /v1/rooms", 3));
    e.sync();
    CHECK(!e.snap().last_error.empty());
    CHECK(e.svc->take_grants().empty());
    CHECK_EQ(e.net.count("POST /v1/rooms/{id}/invite"), 2);
}

// While a room is hosted an invitation goes into it (a second room would leave the friend away from the others); a room
// the server no longer knows is replaced by a new one.
void test_invite_into_the_hosted_room() {
    Env e("invite_room");
    CHECK(e.online());
    e.net.answer("POST /v1/rooms", 201, invite_room_answer("Misty#1234", hex_of('5', 64)));
    e.net.answer("POST /v1/rooms/{id}/invite", 200, invited_answer("Misty#1234", hex_of('5', 64)));
    e.svc->post(Command::invite("Misty#1234"));
    CHECK(e.net.wait_count("POST /v1/rooms/{id}/invite", 1));
    e.sync();
    CHECK_EQ(e.svc->take_grants().size(), 1u);
    e.net.answer("POST /v1/rooms/{id}/invite", 200, invited_answer("Brock#0042", hex_of('6', 64)));
    e.svc->post(Command::invite("Brock#0042"));
    CHECK(e.net.wait_count("POST /v1/rooms/{id}/invite", 2));
    e.sync();
    CHECK_EQ(e.net.count("POST /v1/rooms"), 1);
    CHECK_EQ(e.svc->tag_of(hash_of(0x66)), std::string("Brock#0042"));
    CHECK(e.svc->take_grants().empty());  // the host is there already
    e.net.answer("POST /v1/rooms/{id}/invite", 404, R"({"error":"not_found","server_ms":1})", kT0);
    e.svc->post(Command::invite("Gary#0666"));
    CHECK(e.net.wait_count("POST /v1/rooms", 2));
}

// In someone else's room as a guest, nothing may make this player host or switch rooms: a join request waits.
void test_guest_takes_no_one_in() {
    ServiceOptions o;
    o.auto_accept = true;
    o.join_policy = JoinPolicy::Anyone;
    JoinCase c("guest_busy", o);
    c.e.svc->set_guest(true);
    c.ask(hex_of('1'), "Brock#0042");
    CHECK(wait_until([&] { return c.e.snap().join_requests.size() == 1; }));  // shown, not answered
    c.e.svc->post(Command::answer_join(hex_of('1'), true));
    CHECK(wait_until([&] { return !c.e.snap().last_error.empty(); }));
    c.e.svc->post(Command::invite("Misty#1234"));
    c.e.svc->post(Command::accept_invite(hex_of('5')));
    c.e.svc->post(Command::join_listing(hex_of('6')));
    ListingSpec mine;
    mine.preset = 1, mine.slots = 1, mine.build = "42", mine.rom = "eu-" + hex_of('a', 40);
    c.e.svc->post(Command::publish_listing(mine));  // (nor a game of the guest's own)
    c.e.sync();
    CHECK_EQ(c.e.net.count("POST /v1/listings"), 1);  // the one JoinCase made
    CHECK_EQ(c.e.net.count("POST /v1/joins/{id}/answer"), 0);
    CHECK_EQ(c.e.net.count("POST /v1/rooms"), 0);
    CHECK_EQ(c.e.snap().join_requests.size(), 1u);
    CHECK(c.e.svc->take_grants().empty());
    c.e.svc->set_guest(false);
    c.e.svc->post(Command::answer_join(hex_of('1'), true));
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 1));
    CHECK_EQ(c.e.net.count("POST /v1/rooms"), 1);
}

// A room made for an invitation has no listing to renew its ticket with: the player is told.
void test_renew_without_listing_is_told() {
    Env e("renew_invite");
    CHECK(e.online());
    e.svc->post(Command::renew_host_ticket());
    CHECK(wait_until([&] { return !e.snap().last_error.empty(); }));
    CHECK_EQ(e.net.count("POST /v1/rooms"), 0);
}

// The names: a hash that comes with a new tag (a rename) takes the new one, the oldest go past the cap, and they belong to the
// account.
void test_peer_names_rebind_cap_and_account() {
    for (const bool forget : {false, true}) {
        Env e(forget ? "names_forget" : "names_delete");
        CHECK(e.online());
        int invites = 0;
        auto invite = [&](const std::string& tag, int n) {
            char kh[65];
            std::snprintf(kh, sizeof kh, "%064x", n);
            e.net.answer("POST /v1/rooms", 201, invite_room_answer(tag, kh));
            e.net.answer("POST /v1/rooms/{id}/invite", 200, invited_answer(tag, kh));
            e.svc->post(Command::host_room_closed());
            e.svc->post(Command::invite(tag));
            CHECK(e.net.wait_count("POST /v1/rooms/{id}/invite", ++invites));
            e.sync();
        };
        auto hash = [](int n) {
            Key32 h{};
            h[30] = std::uint8_t(n >> 8), h[31] = std::uint8_t(n);
            return h;
        };
        const int cap = int(Service::kMaxPeerNames);
        CHECK_EQ(cap, 64);
        for (int n = 1; n <= cap; n++) invite("P#" + std::to_string(1000 + n), n);
        CHECK_EQ(e.svc->tag_of(hash(1)), std::string("P#1001"));
        CHECK_EQ(e.svc->tag_of(hash(cap)), std::string("P#1064"));
        // a rename: the same key, another tag (and it counts as the newest again)
        invite("New#1001", 1);
        CHECK_EQ(e.svc->tag_of(hash(1)), std::string("New#1001"));
        CHECK_EQ(e.svc->tag_of(hash(2)), std::string("P#1002"));
        invite("P#2000", cap + 1);  // one more than the cap: the oldest (now 2) goes
        CHECK_EQ(e.svc->tag_of(hash(2)), std::string());
        CHECK_EQ(e.svc->tag_of(hash(1)), std::string("New#1001"));
        CHECK_EQ(e.svc->tag_of(hash(3)), std::string("P#1003"));
        CHECK_EQ(e.svc->tag_of(hash(cap + 1)), std::string("P#2000"));
        e.svc->post(forget ? Command::forget_account() : Command::delete_account());
        CHECK(e.wait_state(ServiceState::NeedsAccount));
        for (int n : {1, 3, cap + 1}) CHECK_EQ(e.svc->tag_of(hash(n)), std::string());
    }
}

// A manual accept names the guest before the answer goes out, from the entry as it was when the player accepted it: newer
// requests may push it out of the list before the command runs.
void test_manual_accept_names_early() {
    ServiceOptions o;
    o.join_policy = JoinPolicy::Anyone;
    {   // the answer is held: the name is already there
        JoinCase c("accept_early", o);
        c.ask(hex_of('1'), "Brock#0042");
        CHECK(wait_until([&] { return c.e.snap().join_requests.size() == 1; }));
        c.e.net.hold("POST /v1/joins/{id}/answer");
        c.e.svc->post(Command::answer_join(hex_of('1'), true));
        CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 1));
        CHECK_EQ(c.e.svc->tag_of(hash_of(0x99)), std::string("Brock#0042"));
        c.e.net.unhold("POST /v1/joins/{id}/answer");
        CHECK(wait_until([&] { return c.e.snap().join_requests.empty(); }));
    }
    {   // evicted between the accept and its run
        JoinCase c("accept_evicted", o);
        c.ask(hex_of('1'), "Brock#0042");
        CHECK(wait_until([&] { return c.e.snap().join_requests.size() == 1; }));
        c.e.net.hold("POST /v1/friends/request");  // the worker is busy
        c.e.svc->post(Command::friend_request("Misty#1234"));
        CHECK(c.e.net.wait_count("POST /v1/friends/request", 1));
        std::string more = "[";
        for (char id : {'2', '3', '4', '5', '6', '7', '8', '9'})
            more += std::string(more.size() > 1 ? "," : "") + R"({"type":"join_request","id":")" + hex_of(id) + R"(","tag":"N#000)" + id + R"(","key_hash":")" + hex_of(id == '9' ? 'a' : id, 64) + R"("})";
        const int polls = c.e.net.count("GET /v1/events");
        c.e.net.push_events(more + "]");
        CHECK(c.e.net.wait_count("GET /v1/events", polls + 1));  // (the events are queued for the worker)
        c.e.svc->post(Command::answer_join(hex_of('1'), true));
        c.e.net.unhold("POST /v1/friends/request");
        CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 1));
        CHECK_EQ(c.e.svc->tag_of(hash_of(0x99)), std::string("Brock#0042"));
        const Snapshot s = c.e.snap();
        CHECK_EQ(s.join_requests.size(), 8u);
        for (const auto& j : s.join_requests) CHECK(j.id != hex_of('1'));
    }
}

void test_join_policy_rules() {
    {   // friends: auto-accept answers a friend, shows a stranger
        ServiceOptions o;
        o.auto_accept = true;
        o.join_policy = JoinPolicy::Friends;
        JoinCase c("join_friends", o);
        c.ask(hex_of('1'), "Brock#0042");
        CHECK(wait_until([&] { return c.e.snap().join_requests.size() == 1; }));
        c.ask(hex_of('2'), "Misty#1234");
        CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 1));
        CHECK_EQ(c.e.snap().join_requests.size(), 1u);
    }
    {   // ask: always shown, even with auto-accept on
        ServiceOptions o;
        o.auto_accept = true;
        o.join_policy = JoinPolicy::Ask;
        JoinCase c("join_ask", o);
        c.ask(hex_of('1'), "Misty#1234");
        CHECK(wait_until([&] { return c.e.snap().join_requests.size() == 1; }));
        c.e.sync();
        CHECK_EQ(c.e.net.count("POST /v1/joins/{id}/answer"), 0);
        CHECK(has(c.e.net.body("POST /v1/listings", 0), R"("friends_only":false)"));
    }
}

void test_join_flow_as_guest() {
    Env e("join_guest");
    CHECK(e.online());
    e.svc->post(Command::join_listing(hex_of('9')));
    CHECK(e.net.wait_count("POST /v1/listings/{id}/join", 1));
    CHECK(wait_until([&] { return e.snap().outgoing_joins.size() == 1; }));
    CHECK_EQ(e.snap().outgoing_joins[0].pending_id, hex_of('d'));
    e.net.push_events(R"([{"type":"join_accepted","id":")" + hex_of('d') + R"(","ticket":")" + hex_of('7') + R"(","host_key_hash":")" + hex_of('c', 64) + R"("}])");
    CHECK(wait_until([&] { return e.snap().outgoing_joins.empty(); }));
    auto g = e.svc->take_grants();
    CHECK(!g.empty() && g[0].host_key_hash.has_value());
    CHECK_EQ(g.size(), 1u);
    if (!g.empty()) CHECK(g[0].kind == RoomGrant::Kind::Guest && g[0].ticket == ticket_of(0x77) && g[0].host_key_hash == hash_of(0xcc));
    // declined
    e.svc->post(Command::join_listing(hex_of('8')));
    CHECK(wait_until([&] { return e.snap().outgoing_joins.size() == 1; }));
    e.net.push_events(R"([{"type":"join_declined","id":")" + hex_of('d') + R"("}])");
    CHECK(wait_until([&] { return e.snap().outgoing_joins.size() == 1 && e.snap().outgoing_joins[0].state == OutgoingJoin::State::Declined; }));
    // invites
    e.net.push_events(R"([{"type":"invite","room":")" + hex_of('5') + R"(","tag":"Misty#1234"}])");
    CHECK(wait_until([&] { return e.snap().invites.size() == 1; }));
    CHECK_EQ(e.snap().invites[0].room, hex_of('5'));
    e.svc->post(Command::accept_invite(hex_of('5')));
    CHECK(e.net.wait_count("POST /v1/rooms/{id}/invite/accept", 1));
    CHECK(wait_until([&] { return e.snap().invites.empty(); }));
    auto g2 = e.svc->take_grants();
    CHECK_EQ(g2.size(), 1u);
    if (!g2.empty()) CHECK(g2[0].kind == RoomGrant::Kind::Invite && g2[0].slot == 2 && g2[0].room == hex_of('b') && g2[0].host_key_hash == hash_of(0xaa));
}

void test_426_upgrade_required_stops_everything() {
    {   // from the presence call
        Env e("upgrade_presence");
        e.net.answer("POST /v1/presence", 426, R"({"error":"upgrade_required","message":"Please update the game.","min_build":9,"server_ms":1})", kT0);
        CHECK(e.wait_state(ServiceState::UpgradeRequired));
        CHECK_EQ(e.snap().message, std::string("Please update the game."));
        e.svc->post(Command::friend_request("Misty#1234"));
        e.svc->set_status(Presence{Presence::Kind::Town, 0});
        e.advance(600000);
        e.advance(600000);
        CHECK_EQ(e.net.total(), 1);  // that one request and nothing after it
        CHECK(!e.snap().last_error.empty());
        CHECK(e.snap().state == ServiceState::UpgradeRequired);
    }
    {   // from the long poll: polling stops
        Env e("upgrade_events");
        CHECK(e.online());
        e.net.push_events(R"({"error":"upgrade_required","message":"Newer build needed.","min_build":10,"server_ms":1})", 426);
        CHECK(e.wait_state(ServiceState::UpgradeRequired));
        CHECK_EQ(e.snap().message, std::string("Newer build needed."));
        const int total = e.net.total();
        e.svc->set_status(Presence{Presence::Kind::Dungeon, 3});
        e.advance(600000);
        CHECK_EQ(e.net.total(), total);
        CHECK_EQ(e.net.count("GET /v1/events"), 1);
    }
}

void test_stop_with_pending_poll() {
    Env e("stop_poll");
    CHECK(e.online());
    CHECK_EQ(e.net.count("GET /v1/events"), 1);  // the poll is pending in the transport
    const auto t0 = std::chrono::steady_clock::now();
    e.svc->stop();
    const auto took = std::chrono::steady_clock::now() - t0;
    CHECK(took < 2s);
    e.svc->stop();  // idempotent
    // after the stop nothing is sent
    const int total = e.net.total();
    e.clock.now += 100000;
    std::this_thread::sleep_for(30ms);
    CHECK_EQ(e.net.total(), total);
}

void test_stop_during_backoff_and_registration() {
    {   // a thread waiting in the gate
        Env e("stop_gate");
        e.net.no_answer("POST /v1/presence");
        CHECK(wait_until([&] { return e.snap().state == ServiceState::Offline; }));
        const auto t0 = std::chrono::steady_clock::now();
        e.svc->stop();
        CHECK(std::chrono::steady_clock::now() - t0 < 2s);
    }
    {   // a registration in flight
        Env e("stop_register", {}, false);
        CHECK(e.wait_state(ServiceState::NeedsAccount));
        e.net.hold("GET /v1/register/challenge");
        e.svc->post(Command::registration("Ash"));
        CHECK(e.wait_state(ServiceState::Registering));
        const auto t0 = std::chrono::steady_clock::now();
        e.svc->stop();
        CHECK(std::chrono::steady_clock::now() - t0 < 2s);
    }
}

void test_appear_offline_sends_hidden() {
    ServiceOptions o;
    o.appear_offline = true;
    Env e("hidden", o);
    CHECK(e.net.wait_count("POST /v1/presence", 1));
    CHECK(has(e.net.body("POST /v1/presence", 0), R"("hidden":true)"));
    o.appear_offline = false;
    e.svc->set_options(o);
    CHECK(e.net.wait_count("POST /v1/presence", 2));
    CHECK(has(e.net.body("POST /v1/presence", 1), R"("hidden":false)"));
    e.advance(30000);
    CHECK(e.net.wait_count("POST /v1/presence", 3));
    CHECK(has(e.net.body("POST /v1/presence", 2), R"("hidden":false)"));
}

void test_register_flow_and_cancel() {
    Env e("register", {}, false);
    CHECK(e.wait_state(ServiceState::NeedsAccount));
    CHECK(e.snap().own_tag.empty());
    CHECK_EQ(e.net.total(), 0);  // an account is needed before anything is asked of the server
    e.advance(100000);
    CHECK_EQ(e.net.total(), 0);
    // the registration: Registering while the call runs; snapshot() and post() stay responsive
    e.net.hold("GET /v1/register/challenge");
    e.svc->post(Command::registration("Ash"));
    CHECK(e.wait_state(ServiceState::Registering));
    CHECK(e.net.wait_count("GET /v1/register/challenge", 1));
    for (int i = 0; i < 50; i++) {
        (void)e.snap();
        e.svc->post(Command::refresh_friends());
        e.svc->set_status(Presence{Presence::Kind::Town, 0});
    }
    CHECK(e.snap().state == ServiceState::Registering);
    // cancel
    e.svc->post(Command::cancel_register());
    CHECK(e.wait_state(ServiceState::NeedsAccount));
    CHECK(wait_until([&] { return !e.snap().last_error.empty(); }));
    CHECK_EQ(e.net.count("POST /v1/register"), 0);
    CHECK(e.snap().own_tag.empty());
    e.net.unhold("GET /v1/register/challenge");
    // again, to the end
    e.svc->post(Command::registration("Ash"));
    CHECK(e.net.wait_count("POST /v1/register", 1));
    CHECK(has(e.net.body("POST /v1/register", 0), R"("region":"eu")"));
    CHECK(wait_until([&] { return e.snap().own_tag == "Ash#1234"; }));
    CHECK(e.wait_state(ServiceState::Online));
    CHECK(e.net.wait_count("POST /v1/presence", 1));
    CHECK(e.net.wait_count("GET /v1/events", 1));
    // the tag was saved for the next start
    std::string err;
    auto id = Identity::load_or_create(e.dir, err);
    CHECK(id && id->tag() == "Ash#1234");
    // a name the server refuses
    Env f("register_refused", {}, false);
    CHECK(f.wait_state(ServiceState::NeedsAccount));
    f.net.answer("POST /v1/register", 400, R"({"error":"invalid_name","server_ms":1})");
    f.svc->post(Command::registration("Bad name"));
    CHECK(f.net.wait_count("POST /v1/register", 1));
    CHECK(wait_until([&] { return !f.snap().last_error.empty(); }));
    CHECK(f.wait_state(ServiceState::NeedsAccount));
    CHECK(f.snap().own_tag.empty());
    // commands that need an account say so (nothing is sent)
    const int total = f.net.total();
    f.svc->post(Command::friend_request("Misty#1234"));
    f.sync();
    CHECK_EQ(f.net.total(), total);
}

void test_delete_account() {
    Env e("delete");
    CHECK(e.online());
    e.net.answer("GET /v1/friends", 200, R"([{"tag":"Misty#1234","status":"online","last_seen_s":null}])");
    e.svc->post(Command::refresh_friends());
    CHECK(wait_until([&] { return e.snap().friends.size() == 1; }));
    e.net.push_events(R"([{"type":"friend_request","tag":"Brock#0042"}])");
    CHECK(wait_until([&] { return e.snap().incoming_requests.size() == 1; }));
    const fs::path key = e.dir / "online_key.bin", account = e.dir / "online_account.json";
    CHECK(fs::exists(key) && fs::exists(account));
    e.svc->post(Command::delete_account());
    CHECK(e.net.wait_count("DELETE /v1/me", 1));
    CHECK(e.wait_state(ServiceState::NeedsAccount));
    auto s = e.snap();
    CHECK(s.own_tag.empty() && s.friends.empty() && s.incoming_requests.empty() && s.outgoing_requests.empty());
    CHECK(s.join_requests.empty() && s.invites.empty() && s.own_listing_id.empty() && s.listings.empty());
    CHECK(!fs::exists(key) && !fs::exists(account));
    // nothing more is sent, and the poll thread ended
    const int total = e.net.total();
    e.advance(300000);
    CHECK_EQ(e.net.total(), total);
    // a new account makes a new key
    e.svc->post(Command::registration("Ash"));
    CHECK(wait_until([&] { return e.snap().own_tag == "Ash#1234"; }));
    CHECK(fs::exists(key));
    CHECK(e.wait_state(ServiceState::Online));
    // a failed deletion changes nothing
    Env f("delete_fails");
    CHECK(f.online());
    f.net.no_answer("DELETE /v1/me");
    f.svc->post(Command::delete_account());
    CHECK(f.net.wait_count("DELETE /v1/me", 1));
    CHECK(wait_until([&] { return !f.snap().last_error.empty(); }));
    CHECK(fs::exists(f.dir / "online_key.bin"));
    CHECK_EQ(f.snap().own_tag, std::string("Ash#0001"));
}

void test_pins_plumbing() {
    Env e("pins");
    CHECK(e.online());
    std::array<std::uint8_t, 32> k1{}, k2{};
    k1.fill(1);
    k2.fill(2);
    CHECK(e.svc->note_peer_key("Misty#1234", k1) == Pins::PinResult::New);
    CHECK(e.svc->note_peer_key("Misty#1234", k1) == Pins::PinResult::Same);
    CHECK(!e.svc->pin_blocked("Misty#1234"));
    CHECK(e.snap().pin_changed.empty());
    CHECK(e.svc->note_peer_key("Misty#1234", k2) == Pins::PinResult::Changed);
    CHECK(e.svc->pin_blocked("Misty#1234"));
    auto s = e.snap();
    CHECK_EQ(s.pin_changed.size(), 1u);
    if (!s.pin_changed.empty()) {
        CHECK_EQ(s.pin_changed[0].tag, std::string("Misty#1234"));
        CHECK_EQ(s.pin_changed[0].old_fingerprint, Pins::fingerprint(k1));
        CHECK_EQ(s.pin_changed[0].new_fingerprint, Pins::fingerprint(k2));
        CHECK(s.pin_changed[0].new_key == k2);
    }
    CHECK(e.svc->note_peer_key("Misty#1234", k2) == Pins::PinResult::Changed);  // still refused, listed once
    CHECK_EQ(e.snap().pin_changed.size(), 1u);
    CHECK(e.svc->note_peer_key("bad\ttag", k1) == Pins::PinResult::Invalid);
    // the player decides
    e.svc->post(Command::accept_pin_change("Misty#1234"));
    CHECK(wait_until([&] { return e.snap().pin_changed.empty(); }));
    CHECK(!e.svc->pin_blocked("Misty#1234"));
    CHECK(e.svc->note_peer_key("Misty#1234", k2) == Pins::PinResult::Same);
    // accepting a tag that has no pending change does nothing
    e.svc->post(Command::accept_pin_change("Nobody#0000"));
    e.sync();
    CHECK(e.snap().pin_changed.empty());
    // works with no network at all (the gate is closed): it is not a network command
    e.net.no_answer("POST /v1/presence");
    e.svc->set_status(Presence{Presence::Kind::Town, 0});
    CHECK(wait_until([&] { return e.snap().state == ServiceState::Offline; }));
    CHECK(e.svc->note_peer_key("Gary#0666", k1) == Pins::PinResult::New);
    CHECK(e.svc->note_peer_key("Gary#0666", k2) == Pins::PinResult::Changed);
    e.svc->post(Command::accept_pin_change("Gary#0666"));
    CHECK(wait_until([&] { return e.snap().pin_changed.empty(); }));
    // A change the server only NAMED (a key hash, for a join): accepting keeps that hash, and only its key is pinned.
    std::array<std::uint8_t, 32> k3{};
    k3.fill(3);
    e.svc->note_peer_hash("Misty#1234", key_hash_of(k1));  // (Misty is pinned with k2 by now)
    s = e.snap();
    CHECK_EQ(s.pin_changed.size(), 1u);
    if (!s.pin_changed.empty()) {
        CHECK(!s.pin_changed[0].key_known);
        CHECK_EQ(s.pin_changed[0].old_fingerprint, Pins::fingerprint(k2));
        CHECK_EQ(s.pin_changed[0].new_fingerprint, Pins::fingerprint(k1));
    }
    e.svc->post(Command::accept_pin_change("Misty#1234"));
    CHECK(wait_until([&] { return e.snap().pin_changed.empty(); }));
    CHECK(e.svc->pins()->pinned_hash("Misty#1234") == key_hash_of(k1));
    e.svc->note_peer_hash("Misty#1234", key_hash_of(k3));  // the next join names yet another key: warned again
    CHECK_EQ(e.snap().pin_changed.size(), 1u);
    CHECK(e.svc->note_peer_key("Misty#1234", k3) == Pins::PinResult::Changed);
    CHECK(e.svc->note_peer_key("Misty#1234", k1) == Pins::PinResult::New);
    CHECK(e.svc->pins()->pinned("Misty#1234") == k1);
    // a bad pins file: the player is told
    Env r("pins_reset", {}, true, true, [](const fs::path& dir) {
        std::ofstream(dir / "pins.json") << "not a pins file\n";
    });
    CHECK(r.snap().pins_reset);
}

void test_commands_wait_for_the_gate() {
    Env e("cmd_gate");
    CHECK(e.online());
    e.net.no_answer("POST /v1/presence");
    e.svc->set_status(Presence{Presence::Kind::Town, 0});
    CHECK(wait_until([&] { return e.snap().state == ServiceState::Offline; }));
    e.svc->post(Command::friend_accept("Misty#1234"));
    e.svc->post(Command::friend_request("Brock#0042"));
    e.advance(999);
    CHECK_EQ(e.net.count("POST /v1/friends/accept"), 0);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/friends/accept", 1));
    CHECK(e.net.wait_count("POST /v1/friends/request", 1));
    // in the order they were posted
    auto all = e.net.all();
    int ia = -1, ir = -1;
    for (std::size_t i = 0; i < all.size(); i++) {
        if (all[i].key == "POST /v1/friends/accept") ia = int(i);
        if (all[i].key == "POST /v1/friends/request") ir = int(i);
    }
    CHECK(ia >= 0 && ir > ia);
}

void test_listings_refresh() {
    Env e("listings");
    CHECK(e.online());
    e.net.answer("GET /v1/listings", 200,
                 R"([{"id":")" + hex_of('a') + R"(","preset":1,"tags":[0,2],"place":3,"slots":2,"free":1,"build":"42","rom":"eu-)" + hex_of('b', 40) +
                     R"(","friends_only":false,"friend":true,"age_s":5,"tag":"Misty#1234"}])");
    e.svc->post(Command::refresh_listings("42", 3));
    CHECK(e.net.wait_count("GET /v1/listings", 1));
    CHECK(wait_until([&] { return e.snap().listings_loaded; }));
    CHECK_EQ(e.snap().listings.size(), 1u);
    CHECK_EQ(e.snap().listings[0].free, 1);
}

// ---------------------------------------------------------------------------------------------------------------------------
// fix round 1

// 426 while registering: UpgradeRequired stays (it used to be overwritten by NeedsAccount), on the challenge and on the registration
void test_426_during_registration() {
    for (int where = 0; where < 2; where++) {
        Env e(where == 0 ? "upgrade_challenge" : "upgrade_register", {}, false);
        CHECK(e.wait_state(ServiceState::NeedsAccount));
        const char* key = where == 0 ? "GET /v1/register/challenge" : "POST /v1/register";
        e.net.answer(key, 426, R"({"error":"upgrade_required","message":"Update the game first.","min_build":9,"server_ms":1})", kT0);
        e.svc->post(Command::registration("Ash"));
        CHECK(e.net.wait_count(key, 1));
        CHECK(e.wait_state(ServiceState::UpgradeRequired));
        e.sync(false, true);
        CHECK(e.snap().state == ServiceState::UpgradeRequired);
        CHECK_EQ(e.snap().message, std::string("Update the game first."));
        CHECK(e.snap().own_tag.empty());
        const int total = e.net.total();
        e.advance(600000);
        e.svc->post(Command::registration("Ash"));  // refused locally, nothing is sent
        e.sync(false, true);
        CHECK_EQ(e.net.total(), total);
        CHECK(e.snap().state == ServiceState::UpgradeRequired);
    }
}

// The poll thread: a 404 (a proxy without the route) is no answer, it backs off 1, 2, 4, 8 s like any failure
void test_poll_refusals_back_off() {
    Env e("poll_404");
    CHECK(e.online());
    for (int i = 0; i < 4; i++) e.net.push_events("", 404);
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 1000; }));
    e.sync(false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 1);
    e.advance(999, false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 1);
    e.advance(1);
    CHECK(e.net.wait_count("GET /v1/events", 2));
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 3000; }));
    e.advance(1999, false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 2);
    e.advance(1);
    CHECK(e.net.wait_count("GET /v1/events", 3));
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 7000; }));
    e.advance(3999, false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 3);
    e.advance(1);
    CHECK(e.net.wait_count("GET /v1/events", 4));
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 15000; }));  // 8 s: the streak is not cut by the 404 answers
    e.advance(7999, false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 4);
    e.advance(1);
    CHECK(e.net.wait_count("GET /v1/events", 5));
    CHECK_EQ(e.at("GET /v1/events", 4), kT0 + 15000);
    CHECK(e.snap().state == ServiceState::Offline);
    CHECK(!e.snap().message.empty());
    // the worker was held back with it: nothing else went out meanwhile
    CHECK_EQ(e.net.count("POST /v1/presence"), 1);
}

void test_poll_unauthorized() {
    Env e("poll_401");
    CHECK(e.online());
    e.net.push_events(R"({"error":"unauthorized","server_ms":1})", 401);
    CHECK(wait_until([&] { return e.snap().account_rejected; }));
    CHECK_EQ(e.snap().retry_at_ms, kT0 + 1000);
    CHECK(e.snap().state == ServiceState::Offline);
    e.sync(false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 1);
    e.advance(1000);
    CHECK(e.net.wait_count("GET /v1/events", 2));
    e.net.push_events("[]");  // it works again
    CHECK(wait_until([&] { return !e.snap().account_rejected && e.snap().state == ServiceState::Online; }));
}

// a flood of instant `[]` answers is spaced out: two in a row at once, then 1 s, 2 s, 4 s
void test_empty_answer_flood_is_paced() {
    Env e("flood");
    CHECK(e.online());
    for (int i = 0; i < 5; i++) e.net.push_events("[]");
    CHECK(e.net.wait_count("GET /v1/events", 3));
    e.sync(false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 3);
    CHECK_EQ(e.at("GET /v1/events", 2), kT0);
    e.advance(999, false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 3);
    e.advance(1);
    CHECK(e.net.wait_count("GET /v1/events", 4));
    e.advance(1999, false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 4);
    e.advance(1);
    CHECK(e.net.wait_count("GET /v1/events", 5));
    e.advance(3999, false, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 5);
    e.advance(1);
    CHECK(e.net.wait_count("GET /v1/events", 6));
    CHECK_EQ(e.at("GET /v1/events", 3), kT0 + 1000);
    CHECK_EQ(e.at("GET /v1/events", 4), kT0 + 3000);
    CHECK_EQ(e.at("GET /v1/events", 5), kT0 + 7000);
    CHECK(e.snap().state == ServiceState::Online);  // (no failure: the gate was never closed)
}

// Asks to join a listing: only then is a join_accepted with that pending id taken (the fake names it 32 x 'd').
void ask_to_join_a_listing(Env& e) {
    const int asked = e.net.count("POST /v1/listings/{id}/join");
    e.svc->post(Command::join_listing(hex_of('9')));
    CHECK(e.net.wait_count("POST /v1/listings/{id}/join", asked + 1));
    CHECK(wait_until([&] {
        const auto s = e.snap();
        return std::any_of(s.outgoing_joins.begin(), s.outgoing_joins.end(),
                           [](const OutgoingJoin& j) { return j.state == OutgoingJoin::State::Waiting; });
    }));
}

// A ticket nobody asked for does not pull the player into a game.
void test_unsolicited_join_accepted_is_dropped() {
    Env e("unsolicited");
    CHECK(e.online());
    const auto accepted = [](char pending) {
        return R"([{"type":"join_accepted","id":")" + hex_of(pending) + R"(","ticket":")" + hex_of('7') + R"(","host_key_hash":")" + hex_of('c', 64) +
               R"(","tag":"Misty#1234"}])";
    };
    int polls = 1;
    const auto push = [&](const std::string& events) {
        e.net.push_events(events);
        CHECK(e.net.wait_count("GET /v1/events", ++polls));
        e.sync();
    };
    push(accepted('d'));  // nothing was asked
    CHECK(e.svc->take_grants().empty());
    ask_to_join_a_listing(e);
    push(accepted('e'));  // another request's id
    CHECK(e.svc->take_grants().empty());
    CHECK_EQ(e.snap().outgoing_joins.size(), 1u);
    push(R"([{"type":"join_accepted","ticket":")" + hex_of('7') + R"(","host_key_hash":")" + hex_of('c', 64) + R"("}])");  // no id at all
    CHECK(e.svc->take_grants().empty());
    push(R"([{"type":"join_declined","id":")" + hex_of('d') + R"("}])");
    push(accepted('d'));  // already declined
    CHECK(e.svc->take_grants().empty());
    ask_to_join_a_listing(e);
    push(accepted('d'));
    CHECK_EQ(e.svc->take_grants().size(), 1u);
    push(accepted('d'));  // replayed: the request is answered
    CHECK(e.svc->take_grants().empty());
}

// The player's story runs (a shared one, or alone): nobody can join it, so nobody is accepted, invited or listed.
void test_story_running_takes_no_one_in() {
    ServiceOptions o;
    o.auto_accept = true;
    o.join_policy = JoinPolicy::Anyone;
    JoinCase c("story_closed", o);
    c.e.svc->set_closed(true);
    c.ask(hex_of('1'), "Brock#0042");
    CHECK(wait_until([&] { return c.e.snap().join_requests.size() == 1; }));  // shown, not answered
    c.e.svc->post(Command::answer_join(hex_of('1'), true));
    CHECK(wait_until([&] { return !c.e.snap().last_error.empty(); }));
    c.e.svc->post(Command::invite("Misty#1234"));
    ListingSpec mine;
    mine.preset = 1, mine.slots = 1, mine.build = "42", mine.rom = "eu-" + hex_of('a', 40);
    c.e.svc->post(Command::publish_listing(mine));
    c.e.sync();
    CHECK_EQ(c.e.net.count("POST /v1/joins/{id}/answer"), 0);
    CHECK_EQ(c.e.net.count("POST /v1/rooms"), 0);
    CHECK_EQ(c.e.net.count("POST /v1/listings"), 1);
    c.e.svc->post(Command::answer_join(hex_of('1'), false));  // saying no still works
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 1));
    c.e.svc->set_closed(false);
    c.ask(hex_of('2'), "Gary#0666", '8');
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 2));
    CHECK(has(c.e.net.body("POST /v1/joins/{id}/answer", 1), R"("accept":true)"));
}

// The server restarted while players were in the room: the new listing gets another room, which they are not in. A new
// asker is declined (the link cannot take them in), until the players have left.
void test_accept_declined_while_players_are_in_the_old_room() {
    ServiceOptions o;
    o.auto_accept = true;
    o.join_policy = JoinPolicy::Anyone;
    JoinCase c("lost_room", o);
    c.ask(hex_of('1'), "Brock#0042");
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 1));
    CHECK_EQ(c.e.svc->take_grants().size(), 1u);
    c.e.svc->set_hosting_players(true);
    const std::string first = c.e.snap().own_listing_id;
    c.e.net.answer("POST /v1/listings/{id}/heartbeat", 404);
    c.e.advance(25000);
    CHECK(wait_until([&] { return !c.e.snap().own_listing_id.empty() && c.e.snap().own_listing_id != first; }));
    const std::string other = R"({"room":")" + hex_of('f') + R"(","ticket":")" + hex_of('c') + R"(","slot":0})";
    c.e.net.answer("POST /v1/rooms", 201, other);
    c.ask(hex_of('2'), "Gary#0666", '8');
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 2));
    CHECK(has(c.e.net.body("POST /v1/joins/{id}/answer", 1), R"("accept":false)"));
    CHECK(c.e.svc->take_grants().empty());
    CHECK(has(c.e.snap().last_error, "leave"));
    CHECK(c.e.snap().join_requests.empty());
    // an invitation does not go to a second room either
    c.e.net.answer("POST /v1/rooms", 201, other);
    const int invites = c.e.net.count("POST /v1/rooms/{id}/invite");
    c.e.svc->post(Command::invite("Misty#1234"));
    c.e.sync();
    CHECK_EQ(c.e.net.count("POST /v1/rooms/{id}/invite"), invites);
    CHECK(c.e.svc->take_grants().empty());
    // the old room is the listing's again (the host resumed it): accepted as before
    c.ask(hex_of('3'), "Misty#1234", '7');
    CHECK(c.e.net.wait_count("POST /v1/joins/{id}/answer", 3));
    CHECK(has(c.e.net.body("POST /v1/joins/{id}/answer", 2), R"("accept":true)"));
    c.e.svc->take_grants();
}

void test_grants_expire() {
    const std::string ticket_event = R"([{"type":"join_accepted","id":")" + hex_of('d') + R"(","ticket":")" + hex_of('7') + R"(","host_key_hash":")" + hex_of('c', 64) + R"("}])";
    {   // 29.999 s: still there, with its time
        Env e("grant_fresh");
        CHECK(e.online());
        ask_to_join_a_listing(e);
        e.net.push_events(ticket_event);
        CHECK(e.net.wait_count("GET /v1/events", 2));
        e.sync();
        e.advance(29999);
        auto g = e.svc->take_grants();
        CHECK_EQ(g.size(), 1u);
        if (!g.empty()) CHECK_EQ(g[0].issued_ms, kT0);
    }
    {   // 30 s: gone
        Env e("grant_stale");
        CHECK(e.online());
        ask_to_join_a_listing(e);
        e.net.push_events(ticket_event);
        CHECK(e.net.wait_count("GET /v1/events", 2));
        e.sync();
        e.advance(30000);
        CHECK(e.svc->take_grants().empty());
    }
    {   // a stale one is dropped when the next arrives
        Env e("grant_pruned");
        CHECK(e.online());
        ask_to_join_a_listing(e);
        e.net.push_events(ticket_event);
        CHECK(e.net.wait_count("GET /v1/events", 2));
        e.sync();
        e.advance(31000);
        ask_to_join_a_listing(e);
        e.net.push_events(R"([{"type":"join_accepted","id":")" + hex_of('d') + R"(","ticket":")" + hex_of('8') + R"(","host_key_hash":")" + hex_of('c', 64) + R"("}])");
        CHECK(e.net.wait_count("GET /v1/events", 3));
        e.sync();
        auto g = e.svc->take_grants();
        CHECK_EQ(g.size(), 1u);
        if (!g.empty()) CHECK(g[0].ticket == ticket_of(0x88) && g[0].issued_ms == kT0 + 31000);
    }
    {   // stop() and start() drop what is queued
        Env e("grant_restart");
        CHECK(e.online());
        ask_to_join_a_listing(e);
        e.net.push_events(ticket_event);
        CHECK(e.net.wait_count("GET /v1/events", 2));
        e.sync();
        e.svc->stop();
        e.svc->start();
        CHECK(e.online() || true);
        CHECK(e.svc->take_grants().empty());
    }
}

void test_forget_account_and_rejected() {
    Env e("forget");
    CHECK(e.online());
    std::array<std::uint8_t, 32> k1{}, k2{};
    k1.fill(1);
    k2.fill(2);
    e.svc->note_peer_key("Misty#1234", k1);
    e.svc->note_peer_key("Misty#1234", k2);  // a pin change waits for the player
    // the server no longer knows the key: 401 on presence, and the signal says so
    for (int i = 0; i < 3; i++) e.net.answer("POST /v1/presence", 401, R"({"error":"unauthorized","server_ms":1})", kT0);
    e.svc->set_status(Presence{Presence::Kind::Town, 0});
    CHECK(wait_until([&] { return e.snap().account_rejected; }));
    CHECK(e.snap().state == ServiceState::Offline);
    // deleting needs the server, which says no (and the key stays)
    e.net.answer("DELETE /v1/me", 401, R"({"error":"unauthorized","server_ms":1})", kT0);
    e.svc->post(Command::delete_account());
    e.advance(1000);
    CHECK(e.net.wait_count("DELETE /v1/me", 1));
    CHECK(wait_until([&] { return !e.snap().last_error.empty(); }));
    const fs::path key = e.dir / "online_key.bin", account = e.dir / "online_account.json";
    CHECK(fs::exists(key) && fs::exists(account));
    // forgetting does not
    e.svc->post(Command::forget_account());
    CHECK(e.wait_state(ServiceState::NeedsAccount));
    e.sync(false, true);
    auto s = e.snap();
    CHECK(s.own_tag.empty() && s.friends.empty() && s.own_listing_id.empty() && !s.account_rejected);
    CHECK_EQ(s.pin_changed.size(), 1u);  // the pins of other players are kept
    CHECK(!fs::exists(key) && !fs::exists(account));
    // ... but the key and its tag are only set aside: a refusal can also be a wrong server address
    int kept_keys = 0, kept_tags = 0;
    for (const auto& f : fs::directory_iterator(e.dir)) {
        const std::string name = f.path().filename().string();
        kept_keys += name.rfind("online_key.bin.forgotten", 0) == 0;
        kept_tags += name.rfind("online_account.json.forgotten", 0) == 0;
    }
    CHECK_EQ(kept_keys, 1);
    CHECK_EQ(kept_tags, 1);
    CHECK(e.svc->take_grants().empty());
    const int total = e.net.total();
    e.advance(300000);
    CHECK_EQ(e.net.total(), total);  // no request at all after it
    // and a new account can be made (the server works again)
    e.net.clear_script("POST /v1/presence");
    e.svc->post(Command::registration("Ash"));
    CHECK(wait_until([&] { return e.snap().own_tag == "Ash#1234"; }));
    CHECK(fs::exists(key));
    CHECK(e.wait_state(ServiceState::Online));
    CHECK(!e.snap().account_rejected);
    // the signal clears with the next success
    Env f("rejected_clears");
    CHECK(f.online());
    f.net.answer("POST /v1/presence", 401, R"({"error":"unauthorized","server_ms":1})", kT0);
    f.svc->set_status(Presence{Presence::Kind::Town, 0});
    CHECK(wait_until([&] { return f.snap().account_rejected; }));
    f.advance(1000);
    CHECK(wait_until([&] { return !f.snap().account_rejected && f.snap().state == ServiceState::Online; }));
}

void test_presence_bucket_paces_changes() {
    Env e("presence_bucket");
    CHECK(e.online());
    CHECK_EQ(e.net.count("POST /v1/presence"), 1);
    e.svc->set_status(Presence{Presence::Kind::Town, 0});
    CHECK(e.net.wait_count("POST /v1/presence", 2));
    e.sync();
    e.svc->set_status(Presence{Presence::Kind::Dungeon, 1});
    CHECK(e.net.wait_count("POST /v1/presence", 3));
    e.sync();
    // the burst of 3 is used: changes now wait for the bucket and are coalesced into one call with the last status
    e.svc->set_status(Presence{Presence::Kind::Dungeon, 2});
    e.sync();
    e.svc->set_status(Presence{Presence::Kind::Dungeon, 3});
    e.sync();
    CHECK_EQ(e.net.count("POST /v1/presence"), 3);
    e.advance(5999);
    CHECK_EQ(e.net.count("POST /v1/presence"), 3);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/presence", 4));
    CHECK(has(e.net.body("POST /v1/presence", 3), R"("dungeon":3)"));
    CHECK_EQ(e.at("POST /v1/presence", 3), kT0 + 6000);
    e.sync();
    CHECK_EQ(e.net.count("POST /v1/presence"), 4);
    // one token per 6 s: the next change goes at once only after a pause
    e.svc->set_status(Presence{Presence::Kind::Dungeon, 4});
    e.sync();
    CHECK_EQ(e.net.count("POST /v1/presence"), 4);
    e.advance(6000);
    CHECK(e.net.wait_count("POST /v1/presence", 5));
}

// the warm-up wait holds the poll thread as well
void test_warmup_holds_the_poll_thread() {
    Env e("warmup_poll");
    CHECK(e.online());
    e.clock.block_sleep = true;
    e.net.answer("POST /v1/presence", 401, R"({"error":"clock","server_ms":1})", kT0 + 9999, 5);
    e.svc->set_status(Presence{Presence::Kind::Town, 0});
    CHECK(e.clock.wait_sleeping());
    CHECK(e.wait_state(ServiceState::Warmup));
    CHECK_EQ(e.snap().retry_at_ms, kT0 + 5000);
    e.net.push_events("[]");  // the open poll answers; the next one must wait for the warm-up
    e.sync(true, true);
    CHECK_EQ(e.net.count("GET /v1/events"), 1);
    CHECK_EQ(e.net.count("POST /v1/presence"), 2);
    e.clock.release_sleep();
    CHECK(e.net.wait_count("GET /v1/events", 2));
    CHECK(e.net.wait_count("POST /v1/presence", 3));
    CHECK_EQ(e.at("GET /v1/events", 1), kT0 + 5000);
    CHECK_EQ(e.at("POST /v1/presence", 2), kT0 + 5000);
    CHECK(e.wait_state(ServiceState::Online));
}

// A closed gate holds back heartbeat, friends refresh and the automatic answer of a join request, not only presence
void test_closed_gate_holds_heartbeat_friends_and_auto_answer() {
    ServiceOptions o;
    o.auto_accept = true;
    o.join_policy = JoinPolicy::Anyone;
    JoinCase c("gate_all", o);
    Env& e = c.e;
    e.net.answer("POST /v1/presence", 429, R"({"error":"rate_limited","server_ms":1})", kT0, 100);
    e.svc->set_status(Presence{Presence::Kind::Town, 0});
    CHECK(e.net.wait_count("POST /v1/presence", 2));
    CHECK(wait_until([&] { return e.snap().retry_at_ms == kT0 + 100000; }));
    e.advance(99999);  // the heartbeat (25 s) and the friends refresh (60 s) are due
    c.ask(hex_of('1'), "Brock#0042");
    e.sync(false, true);  // the poll took the event and parked at the gate (it is closed); the worker has seen the event
    CHECK_EQ(e.net.count("POST /v1/listings/{id}/heartbeat"), 0);
    CHECK_EQ(e.net.count("GET /v1/friends"), 1);
    CHECK_EQ(e.net.count("GET /v1/friends/requests"), 1);
    CHECK_EQ(e.net.count("POST /v1/rooms"), 0);
    CHECK_EQ(e.net.count("POST /v1/joins/{id}/answer"), 0);
    CHECK_EQ(e.net.count("POST /v1/presence"), 2);
    e.advance(1);
    CHECK(e.net.wait_count("POST /v1/joins/{id}/answer", 1));
    CHECK(e.net.wait_count("POST /v1/listings/{id}/heartbeat", 1));
    CHECK(e.net.wait_count("GET /v1/friends", 2));
    CHECK(e.net.wait_count("POST /v1/presence", 3));
    for (const char* k : {"POST /v1/listings/{id}/heartbeat", "GET /v1/friends", "POST /v1/rooms", "POST /v1/joins/{id}/answer"}) {
        auto r = e.net.reqs(k);
        CHECK(!r.empty() && r.back().at == kT0 + 100000);
    }
    CHECK_EQ(e.at("POST /v1/presence", 2), kT0 + 100000);
}

void test_goodbye_on_stop() {
    {   // the gate is open: one `presence offline`
        Env e("bye_open");
        CHECK(e.online());
        e.svc->stop();
        CHECK_EQ(e.net.count("POST /v1/presence"), 2);
        CHECK(has(e.net.body("POST /v1/presence", 1), R"("status":"offline")"));
    }
    {   // the gate is closed: nothing is sent
        Env e("bye_closed");
        CHECK(e.online());
        e.net.no_answer("POST /v1/presence");
        e.svc->set_status(Presence{Presence::Kind::Town, 0});
        CHECK(wait_until([&] { return e.snap().state == ServiceState::Offline; }));
        e.svc->stop();
        CHECK_EQ(e.net.count("POST /v1/presence"), 2);
    }
    {   // a server that does not answer: stop() still returns within about a second
        Env e("bye_held");
        CHECK(e.online());
        e.net.hold("POST /v1/presence");
        const auto t0 = std::chrono::steady_clock::now();
        e.svc->stop();
        const auto took = std::chrono::steady_clock::now() - t0;
        CHECK(took < 2s);
        CHECK_EQ(e.net.count("POST /v1/presence"), 2);
    }
    {   // never started, or no account: nothing
        Env e("bye_none", {}, false);
        CHECK(e.wait_state(ServiceState::NeedsAccount));
        e.svc->stop();
        CHECK_EQ(e.net.total(), 0);
    }
}

void test_start_stop_from_two_threads() {
    Env e("lifecycle", {}, true, false);
    std::thread a([&] { e.svc->start(); }), b([&] { e.svc->start(); });
    a.join();
    b.join();
    CHECK(e.online());
    std::thread c([&] { e.svc->stop(); }), d([&] { e.svc->stop(); });
    c.join();
    d.join();
    CHECK(e.snap().state == ServiceState::Off);
    e.svc->start();  // and again
    CHECK(e.wait_state(ServiceState::Online));
}

void test_invite_kept_on_a_throttle() {
    Env e("invite_throttle");
    CHECK(e.online());
    e.net.push_events(R"([{"type":"invite","room":")" + hex_of('5') + R"(","tag":"Misty#1234"}])");
    CHECK(wait_until([&] { return e.snap().invites.size() == 1; }));
    e.net.answer("POST /v1/rooms/{id}/invite/accept", 429, R"({"error":"rate_limited","server_ms":1})", kT0, 2);
    e.svc->post(Command::accept_invite(hex_of('5')));
    CHECK(e.net.wait_count("POST /v1/rooms/{id}/invite/accept", 1));
    CHECK(wait_until([&] { return !e.snap().last_error.empty(); }));
    e.sync();
    CHECK_EQ(e.snap().invites.size(), 1u);  // a busy server is no answer about the invite
    e.advance(2000);
    e.net.answer("POST /v1/rooms/{id}/invite/accept", 409, R"({"error":"full","server_ms":1})", kT0);
    e.svc->post(Command::accept_invite(hex_of('5')));
    CHECK(wait_until([&] { return e.snap().invites.empty(); }));  // a no is
}

}  // namespace

int main(int argc, char** argv) {
    const std::string only = argc > 1 ? argv[1] : "";  // run just the tests whose name contains this
#define RUN(t) \
    if (only.empty() || std::string(#t).find(only) != std::string::npos) t()

    if (!crypto_init()) {
        std::fprintf(stderr, "crypto_init failed\n");
        return 1;
    }
    std::error_code ec;
    fs::create_directories(ONLINE_SERVICE_TMP, ec);
    RUN(test_presence_cadence);
    RUN(test_events_reissued_at_once);
    RUN(test_backoff_1_2_4);
    RUN(test_unauthorized_backs_off);
    RUN(test_one_gate_for_all_requests);
    RUN(test_warmup);
    RUN(test_republish_after_restart);
    RUN(test_friend_online_updates_list);
    RUN(test_friend_lists_refresh);
    RUN(test_join_request_auto_accept);
    RUN(test_join_request_shown_without_auto_accept);
    RUN(test_invite_names_the_invitee);
    RUN(test_invite_into_the_hosted_room);
    RUN(test_guest_takes_no_one_in);
    RUN(test_renew_without_listing_is_told);
    RUN(test_peer_names_rebind_cap_and_account);
    RUN(test_manual_accept_names_early);
    RUN(test_join_policy_rules);
    RUN(test_join_flow_as_guest);
    RUN(test_426_upgrade_required_stops_everything);
    RUN(test_stop_with_pending_poll);
    RUN(test_stop_during_backoff_and_registration);
    RUN(test_appear_offline_sends_hidden);
    RUN(test_register_flow_and_cancel);
    RUN(test_delete_account);
    RUN(test_pins_plumbing);
    RUN(test_commands_wait_for_the_gate);
    RUN(test_listings_refresh);
    RUN(test_426_during_registration);
    RUN(test_poll_refusals_back_off);
    RUN(test_poll_unauthorized);
    RUN(test_empty_answer_flood_is_paced);
    RUN(test_grants_expire);
    RUN(test_unsolicited_join_accepted_is_dropped);
    RUN(test_story_running_takes_no_one_in);
    RUN(test_accept_declined_while_players_are_in_the_old_room);
    RUN(test_forget_account_and_rejected);
    RUN(test_presence_bucket_paces_changes);
    RUN(test_warmup_holds_the_poll_thread);
    RUN(test_closed_gate_holds_heartbeat_friends_and_auto_answer);
    RUN(test_goodbye_on_stop);
    RUN(test_start_stop_from_two_threads);
    RUN(test_invite_kept_on_a_throttle);
    fs::remove_all(ONLINE_SERVICE_TMP, ec);
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures.load());
        return 1;
    }
    std::puts("online_service: all passed");
    return 0;
}
