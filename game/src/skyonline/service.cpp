#include "skyonline/service.hpp"
#include "skyonline/wire.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace skyonline {
namespace {

using Ms = std::chrono::milliseconds;

constexpr std::uint64_t kPresenceEveryMs = 30000;   // wire doc section 7
constexpr std::uint64_t kHeartbeatEveryMs = 25000;  // 20 to 30 s (a listing lives 60 s)
constexpr std::uint64_t kFriendsEveryMs = 60000;    // reads are 60 per minute at most
constexpr std::uint64_t kRepublishRetryMs = 5000;   // the server forgot the listing: re-publish well inside 15 s
constexpr double kPresenceBurst = 3;                // the server's bucket: 12 a minute (one per 5 s), burst 3
constexpr std::uint64_t kPresenceRefillMs = 6000;  // a little slower than the server's own 5 s: never ahead of it
constexpr std::uint64_t kMaxHoldMs = 301000;        // the longest legal wait (Retry-After 300 s) plus a second: a due time further away is a clock jump
constexpr std::size_t kMaxQueued = 64, kMaxDeferred = 32, kMaxJoinRequests = 8, kMaxInvites = 16, kMaxOutgoing = 8, kMaxGrants = 8;
constexpr std::size_t kMaxPinChanges = 64;
constexpr std::uint64_t kGrantTtlMs = 30000;        // a ticket is valid 30 s (wire doc 2.7): older ones are dropped
constexpr std::uint64_t kFastPollMs = 2000;         // a poll that answers `[]` sooner than this is a fast empty answer
constexpr int kFastEmptiesAllowed = 2;              // this many in a row are polled again at once; then 1 s, 2 s, 4 s ... up to 30 s
constexpr std::uint64_t kGoodbyeMs = 1000;          // the best-effort `presence offline` of stop() gets this long (real time)
constexpr Ms kSlice{1000};  // the longest a thread sleeps without looking at the clock again

// Things the server answers that are about the SERVER being unwell (or us being refused as a whole), not about one action: they
// close the gate. Everything else (404, 409, 400, `too_soon`, ...) is an answer and ends a failure streak.
bool is_failure(const std::string& code, int status) {
    if (code == "network" || code == "unauthorized" || code == "clock" || code == "rate_limited" || code == "unavailable" ||
        code == "timeout" || code == "bad_response" || code == "bad_config" || code == "rng")
        return true;
    return status >= 500;
}
bool is_throttle(const std::string& code, int status) { return code == "rate_limited" || code == "unavailable" || status == 503 || status == 429; }

// What the player is told. The server's own words are never shown (only its short error code, which the Api has already
// checked to be a plain token).
std::string describe_code(const std::string& code, const std::string& message) {
    if (code == "network") return "Could not reach the server.";
    if (code == "cancelled") return "Cancelled.";
    if (code == "rate_limited" || code == "unavailable") return "The server is busy. Try again in a moment.";
    if (code == "too_soon") return "This account is too new for that: new accounts wait 30 minutes.";
    if (code == "unauthorized") return "The server did not accept this account's key.";
    if (code == "clock") return "The clock of this computer is too far off.";
    if (code == "not_found" || code == "http_404") return "Not possible: unknown player, blocked, or not allowed.";
    if (code == "conflict") return "That is already done, or already taken.";
    if (code == "name_taken" || code == "name_full") return "That name is taken. Choose another.";
    if (code == "invalid_name") return "That name is not allowed.";
    if (code == "invalid") return "The server refused the request.";
    if (code == "limit") return "A limit was reached (friends, requests or rooms).";
    if (code == "full") return "The room is full.";
    if (code == "busy") return "The host has too many open requests.";
    if (code == "already_joined") return "Already in that room.";
    if (code == "no_room") return "The room is not ready yet.";
    if (code == "pow" || code == "pow_too_hard" || code == "pow_exhausted") return "Registration failed (proof of work). Try again.";
    if (code == "bad_response") return "The server gave an unexpected answer.";
    if (code == "bad_config") return "The server address is not usable.";
    if (code == "invalid_args") return message.empty() ? "That input is not valid." : message;  // (a local message of the Api)
    if (code == "upgrade_required") return message.empty() ? "Please update the game." : message;
    return "The server answered: " + code;
}

template <class R>
R cancelled_result() {
    R r;
    r.error_code = "cancelled";
    return r;
}

template <class R>
std::string describe(const R& r) {
    return describe_code(r.error_code, r.message);
}

bool contains_tag(const std::vector<std::string>& v, const std::string& tag) { return std::find(v.begin(), v.end(), tag) != v.end(); }

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------
// the one gate

namespace {

// Who makes a call, and how its refusals count.
struct CallOpts {
    int lane = 0;                  // 0 the worker, 1 the events thread (each has its own failure streak)
    bool strict = false;           // every answer that is not a success is a failure (the poll: a 404 from a proxy is no answer)
    std::uint64_t not_before = 0;  // the lane's own pacing time
};

// Lane 0 is the worker, lane 1 the events thread. A lane's phase is for the test hook (settle): 0 not running, 1 busy, 2 inside a
// request, 3 parked in the gate, 4 (worker) idle, waiting for work.
class Gate {
public:
    explicit Gate(Clock& clock) : clock_(clock) {}

    // Blocks until no failure delay is pending (and `not_before`, a pacing time of this lane, has come). False when `cancel` is
    // set or the gate was halted (426).
    bool wait_open(const std::atomic<bool>& cancel, int lane, std::uint64_t not_before = 0) {
        std::unique_lock<std::mutex> lk(m_);
        for (;;) {
            lanes_[lane].checks++;
            poke();
            if (cancel.load() || halted_) return false;
            const std::uint64_t now = clock_.now_ms();
            if (until_ > now + kMaxHoldMs) until_ = now;  // the clock went back
            if (not_before > now + kMaxHoldMs) not_before = now;
            const std::uint64_t target = std::max(until_, not_before);
            if (now >= target) return true;
            set_phase(lane, 3);
            cv_.wait_for(lk, std::min<Ms>(Ms(target - now), kSlice));
            set_phase(lane, 1);
        }
    }
    bool open() {
        std::lock_guard<std::mutex> lk(m_);
        const std::uint64_t now = clock_.now_ms();
        if (until_ > now + kMaxHoldMs) until_ = now;
        return now >= until_;
    }
    std::uint64_t until() const {
        std::lock_guard<std::mutex> lk(m_);
        return until_;
    }
    // A failure of `lane`: returns the attempt number (0 for the first of that lane's streak); the caller computes the delay and
    // calls hold_for. The streak is per lane (a success of the other thread does not cut it short), the delay is shared.
    int begin_failure(int lane) {
        std::lock_guard<std::mutex> lk(m_);
        return failures_[lane]++;
    }
    void hold_for(std::uint64_t ms) { hold_until(clock_.now_ms() + ms); }
    void hold_until(std::uint64_t t) {
        std::lock_guard<std::mutex> lk(m_);
        until_ = std::max(until_, std::min(t, clock_.now_ms() + kMaxHoldMs));
        cv_.notify_all();
    }
    void success(int lane) {
        std::lock_guard<std::mutex> lk(m_);
        failures_[lane] = 0;
    }
    void halt() {
        std::lock_guard<std::mutex> lk(m_);
        halted_ = true;
        cv_.notify_all();
    }
    // A new start (clear_halt) or a new account: no delay, no streak.
    void reset(bool clear_halt) {
        std::lock_guard<std::mutex> lk(m_);
        if (clear_halt) halted_ = false;
        failures_[0] = failures_[1] = 0;
        until_ = 0;
    }
    void wake() {
        std::lock_guard<std::mutex> lk(m_);
        cv_.notify_all();
    }

    // ---- for the test hook ----
    void set_phase(int lane, int phase) {
        lanes_[lane].phase = phase;
        poke();
    }
    int phase(int lane) const { return lanes_[lane].phase.load(); }
    std::uint64_t checks(int lane) const { return lanes_[lane].checks.load(); }
    void poke() {
        { std::lock_guard<std::mutex> lk(sm_); }
        scv_.notify_all();
    }
    template <class P>
    bool settle_wait(P pred, std::chrono::milliseconds limit) {
        std::unique_lock<std::mutex> lk(sm_);
        return scv_.wait_for(lk, limit, pred);
    }

private:
    struct Lane {
        std::atomic<int> phase{0};
        std::atomic<std::uint64_t> checks{0};
    };
    Clock& clock_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::uint64_t until_ = 0;
    int failures_[2] = {0, 0};
    bool halted_ = false;
    Lane lanes_[2];
    std::mutex sm_;
    std::condition_variable scv_;
};

// The Rng both threads' Apis share.
class LockedRng : public Rng {
public:
    explicit LockedRng(Rng& base) : base_(base) {}
    void bytes(std::uint8_t* out, std::size_t n) override {
        std::lock_guard<std::mutex> lk(m_);
        base_.bytes(out, n);
    }

private:
    Rng& base_;
    std::mutex m_;
};

}  // namespace

ApiFactory default_api_factory(ApiConfig config) {
    return [config](const Identity& identity, const std::atomic<bool>*, Clock& clock, Rng& rng) {
        return std::make_unique<Api>(config, identity, Transport{}, &clock, &rng);
    };
}

// ---------------------------------------------------------------------------------------------------------------------------
// the service

struct Service::Impl {
    // deps
    ApiFactory make_api;
    std::optional<Identity> identity;
    std::unique_ptr<Pins> pins;
    Clock& base_clock;
    LockedRng rng;
    Gate gate;
    std::filesystem::path data_dir;

    // shared with the game thread (m)
    mutable std::mutex m;
    std::condition_variable cv;
    Snapshot snap;
    std::deque<Command> queue;
    std::vector<Event> inbox;
    std::vector<RoomGrant> grants;
    std::deque<std::pair<Key32, std::string>> peer_names;  // key hash -> tag (Service::tag_of), oldest first
    Presence status;
    bool status_dirty = true;
    ServiceOptions opts;
    bool opts_changed = false, wake_flag = false;
    std::mutex pins_m, lifecycle_m;
    std::atomic<std::int64_t> clock_offset{0};  // the worker's Api's (server_now_ms)
    std::atomic<bool> guest{false};             // set_guest
    std::atomic<bool> closed{false};            // set_closed
    std::atomic<bool> hosting_players{false};   // set_hosting_players

    std::atomic<bool> stop_flag{false}, worker_cancel{false}, events_cancel{false}, abort_register{false}, halted{false}, warmup_seen{false};
    std::atomic<std::uint64_t> pass_begin{0}, pass_end{0};
    std::thread worker, events_thread;

    // the worker's own (no lock)
    std::unique_ptr<Api> api;
    std::deque<Command> deferred;
    bool registered = false;
    bool connected = false;  // the first presence call worked: the events thread runs
    bool presence_dirty = true, friends_dirty = false, republish_pending = false;
    std::uint64_t next_presence = 0, next_friends = 0, next_hb = 0, republish_at = 0;
    double presence_tokens = kPresenceBurst;  // our own copy of the server's presence bucket (answered calls only)
    std::uint64_t presence_tokens_at = 0;
    bool has_listing = false;
    std::string own_id, room_for;
    std::string live_room;  // the room the relay layer hosts (from our own room requests): invitations go into it
    ListingSpec own_spec;
    Presence cur_status;
    ServiceOptions cur_opts;
    // the events thread's pacing of fast empty answers (events thread only)
    int fast_empties = 0;

    Impl(ServiceDeps& d)
        : make_api(std::move(d.make_api)),
          identity(std::move(d.identity)),
          pins(std::move(d.pins)),
          base_clock(d.clock ? *d.clock : system_clock()),
          rng(d.rng ? *d.rng : system_rng()),
          gate(base_clock),
          data_dir(std::move(d.data_dir)),
          status(),
          opts(d.options) {
        if (data_dir.empty() && identity) data_dir = identity->dir();
        registered = identity && !identity->tag().empty();
        snap.own_tag = registered ? identity->tag() : std::string();
        if (pins) {
            snap.pins_reset = pins->was_reset();
            snap.pins_error = pins->last_error();
        }
        cur_status = status;
        cur_opts = opts;
    }

    // ---- snapshot helpers (all take m) ----
    template <class F>
    void edit(F f) {
        std::lock_guard<std::mutex> lk(m);
        f(snap);
        snap.revision++;
    }
    void set_state(ServiceState s, std::string message = {}, std::uint64_t retry_at = 0) {
        std::lock_guard<std::mutex> lk(m);
        if (snap.state == s && snap.message == message && snap.retry_at_ms == retry_at) return;
        snap.state = s;
        snap.message = std::move(message);
        snap.retry_at_ms = retry_at;
        snap.revision++;
    }
    static bool connection_state(ServiceState s) {
        return s == ServiceState::Connecting || s == ServiceState::Warmup || s == ServiceState::Online || s == ServiceState::Offline;
    }
    void set_offline(const std::string& why, std::uint64_t retry_at) {
        std::lock_guard<std::mutex> lk(m);
        if (!connection_state(snap.state)) return;
        if (snap.state == ServiceState::Offline && snap.message == why && snap.retry_at_ms == retry_at) return;
        snap.state = ServiceState::Offline;
        snap.message = why;
        snap.retry_at_ms = retry_at;
        snap.revision++;
    }
    void set_online() {
        if (!gate.open()) return;  // a success of one thread does not hide the failure the other one is backing off from
        std::lock_guard<std::mutex> lk(m);
        if (snap.state != ServiceState::Connecting && snap.state != ServiceState::Warmup && snap.state != ServiceState::Offline) return;
        snap.state = ServiceState::Online;
        snap.message.clear();
        snap.retry_at_ms = 0;
        snap.revision++;
    }
    void set_error(const std::string& text) {
        edit([&](Snapshot& s) { s.last_error = text; });
    }
    void clear_error() {
        std::lock_guard<std::mutex> lk(m);
        if (snap.last_error.empty()) return;
        snap.last_error.clear();
        snap.revision++;
    }

    // ---- the gate in use ----

    // Called from inside an Api call (the wait observer): the warm-up wait of a server that is starting.
    void api_sleeping(std::uint64_t ms) {
        const std::uint64_t until = base_clock.now_ms() + ms;
        gate.hold_until(until);
        warmup_seen = true;
        std::lock_guard<std::mutex> lk(m);
        if (connection_state(snap.state)) {
            snap.state = ServiceState::Warmup;
            snap.message.clear();
            snap.retry_at_ms = until;
            snap.revision++;
        }
    }

    void halt(const std::string& message) {
        halted = true;
        gate.halt();
        events_cancel = true;
        set_state(ServiceState::UpgradeRequired, message.empty() ? "Please update the game." : message);
        cv.notify_all();
    }

    void set_rejected(bool v) {
        std::lock_guard<std::mutex> lk(m);
        if (snap.account_rejected == v) return;
        snap.account_rejected = v;
        snap.revision++;
    }

    // What every Api result goes through: the gate (failure delay or reset), 426, the connection state.
    template <class T>
    void note(Api& a, const Result<T>& r, const CallOpts& o) {
        if (r.error_code == "cancelled") return;
        if (r.error_code == "upgrade_required") {
            halt(r.message);
            return;
        }
        if (r.error_code == "unauthorized") set_rejected(true);
        else if (r.ok) set_rejected(false);
        const bool failure = is_failure(r.error_code, r.status);
        if (failure || (o.strict && !r.ok)) {
            const int attempt = gate.begin_failure(o.lane);
            gate.hold_for(a.next_delay_ms(attempt, is_throttle(r.error_code, r.status), r.retry_after_s));
            set_offline(failure ? describe(r) : std::string("The server gave an unexpected answer."), gate.until());
            return;
        }
        gate.success(o.lane);
        if (r.ok) set_online();
    }

    // The ONE way to make a request: waits for the gate, makes the call, notes the result.
    template <class F>
    auto call(Api& a, const std::atomic<bool>& cancel, F f, const CallOpts& o) -> decltype(f(a)) {
        using R = decltype(f(a));
        if (halted.load()) return cancelled_result<R>();
        if (!gate.wait_open(cancel, o.lane, o.not_before)) return cancelled_result<R>();
        gate.set_phase(o.lane, 2);
        R r = f(a);
        gate.set_phase(o.lane, 1);
        if (&a == api.get()) clock_offset = a.clock_offset_ms();  // (the worker's: only its thread gets here with it)
        note(a, r, o);
        return r;
    }
    template <class F>
    auto wcall(F f) -> decltype(f(*api)) {  // the worker's
        return call(*api, worker_cancel, std::move(f), CallOpts{});
    }

    // Reports a command's result; true when it worked.
    template <class T>
    bool report(const Result<T>& r) {
        if (r.error_code == "cancelled") return false;
        if (r.ok) {
            clear_error();
            return true;
        }
        set_error(describe(r));
        return false;
    }

    // ---- the worker ----

    void ensure_api() {
        if (api || !identity) return;
        api = make_api(*identity, &worker_cancel, base_clock, rng);
        api->set_cancel(&worker_cancel);
        api->set_wait_observer([this](std::uint64_t ms) { api_sleeping(ms); });
    }

    void clear_abort() {
        abort_register = false;
        if (!stop_flag.load()) {
            worker_cancel = false;
            if (stop_flag.load()) worker_cancel = true;  // (stop() came in between)
        }
    }

    void run() {
        // (a service that was stopped and started again begins from scratch: the events thread, the schedule, the listing)
        connected = has_listing = republish_pending = false;
        presence_dirty = true;
        friends_dirty = false;
        deferred.clear();
        ensure_api();
        if (registered) {
            set_state(ServiceState::Connecting);
            presence_dirty = true;
            next_presence = base_clock.now_ms();
        } else {
            set_state(ServiceState::NeedsAccount);
        }
        gate.set_phase(0, 1);
        while (!stop_flag.load()) {
            pass_begin++;
            pass();
            pass_end++;
            gate.poke();
            if (stop_flag.load()) break;
            wait_for_work();
        }
        stop_events();
        say_goodbye();
        api.reset();
        gate.set_phase(0, 0);
    }

    // stop(): one best-effort `presence offline` (the entry would live 45 s otherwise), only when the gate is open and the server
    // was reachable, on a thread of its own with its own cancel flag, for at most kGoodbyeMs of real time.
    void say_goodbye() {
        if (!registered || !connected || !identity || halted.load() || !gate.open()) return;
        std::atomic<bool> cancel{false};
        std::unique_ptr<Api> a = make_api(*identity, &cancel, base_clock, rng);
        a->set_cancel(&cancel);
        std::mutex dm;
        std::condition_variable dcv;
        bool done = false;
        const bool hidden = cur_opts.appear_offline;
        std::thread t([&] {
            a->presence(Presence{Presence::Kind::Offline, 0}, hidden);
            std::lock_guard<std::mutex> lk(dm);
            done = true;
            dcv.notify_all();
        });
        {
            std::unique_lock<std::mutex> lk(dm);
            if (!dcv.wait_for(lk, Ms(kGoodbyeMs), [&] { return done; })) cancel = true;
        }
        t.join();
    }

    void fix_time_jump(std::uint64_t now) {
        auto pull = [&](std::uint64_t& t, std::uint64_t interval) {
            if (t > now + interval + 1000) t = now;
        };
        pull(next_presence, kPresenceEveryMs);
        pull(next_hb, kHeartbeatEveryMs);
        pull(next_friends, kFriendsEveryMs);
        pull(republish_at, kRepublishRetryMs);
        if (presence_tokens_at > now) presence_tokens_at = now;
    }

    void refill_presence(std::uint64_t now) {
        if (now > presence_tokens_at) presence_tokens = std::min(kPresenceBurst, presence_tokens + double(now - presence_tokens_at) / double(kPresenceRefillMs));
        presence_tokens_at = now;
    }
    bool presence_budget(std::uint64_t now) {
        refill_presence(now);
        return presence_tokens >= 1.0;
    }
    std::uint64_t presence_budget_at(std::uint64_t now) {
        refill_presence(now);
        return presence_tokens >= 1.0 ? 0 : now + std::uint64_t((1.0 - presence_tokens) * double(kPresenceRefillMs)) + 1;
    }

    void pass() {
        if (abort_register.exchange(false)) {
            if (!stop_flag.load()) {
                worker_cancel = false;
                if (stop_flag.load()) worker_cancel = true;
            }
        }
        std::deque<Command> fresh;
        std::vector<Event> evs;
        {
            std::lock_guard<std::mutex> lk(m);
            fresh.swap(queue);
            evs.swap(inbox);
            if (status_dirty) {
                presence_dirty = true;
                status_dirty = false;
            }
            if (opts_changed) {
                presence_dirty = true;
                opts_changed = false;
            }
            cur_status = status;
            cur_opts = opts;
            wake_flag = false;
        }
        std::uint64_t now = base_clock.now_ms();
        fix_time_jump(now);
        for (const Event& e : evs) handle_event(e);
        for (Command& c : fresh) {
            if (deferred.size() >= kMaxDeferred) {
                set_error("Too many things are waiting for the server.");
                deferred.pop_front();
            }
            deferred.push_back(std::move(c));
        }
        run_deferred();
        scheduled();
    }

    void run_deferred() {
        std::size_t n = deferred.size();
        while (n-- > 0 && !stop_flag.load() && !deferred.empty()) {
            Command c = std::move(deferred.front());
            deferred.pop_front();
            if (!run_command(c)) deferred.push_back(std::move(c));
        }
    }

    static bool needs_network(Command::Type t) {
        return t != Command::Type::AcceptPinChange && t != Command::Type::CancelRegister && t != Command::Type::ForgetAccount &&
               t != Command::Type::HostRoomClosed;
    }

    // false: not now (the gate is closed): keep it for later.
    bool run_command(Command& c) {
        if (!needs_network(c.type)) {
            if (c.type == Command::Type::AcceptPinChange) exec_accept_pin(c);
            if (c.type == Command::Type::ForgetAccount) exec_forget();
            if (c.type == Command::Type::HostRoomClosed) live_room.clear(), room_for.clear();
            return true;
        }
        if (halted.load()) {
            set_error("Please update the game to play online.");
            return true;
        }
        if (c.type == Command::Type::Register) {
            exec_register(c);
            return true;
        }
        if (!registered || !api) {
            set_error("Make an account first.");
            return true;
        }
        if (!gate.open()) return false;
        exec(c);
        return true;
    }

    void exec(Command& c) {
        using T = Command::Type;
        switch (c.type) {
            case T::FriendRequest: friend_op(wcall([&](Api& a) { return a.friend_request(c.text); })); break;
            case T::FriendAccept: friend_op(wcall([&](Api& a) { return a.friend_accept(c.text); })); break;
            case T::FriendRemove: friend_op(wcall([&](Api& a) { return a.friend_remove(c.text); })); break;
            case T::FriendBlock: friend_op(wcall([&](Api& a) { return a.friend_block(c.text); })); break;
            case T::FriendUnblock: friend_op(wcall([&](Api& a) { return a.friend_unblock(c.text); })); break;
            case T::FriendHide: friend_op(wcall([&](Api& a) { return a.friend_hide(c.text, c.flag); })); break;
            case T::ClearRequests: friend_op(wcall([&](Api& a) { return a.friend_clear_requests(); })); break;
            case T::RefreshFriends: refresh_friends(); break;
            case T::PublishListing:
                if (!refused_as_guest() && !refused_as_closed()) exec_publish(c);
                break;
            case T::RemoveListing: exec_remove_listing(); break;
            case T::RefreshListings: {
                auto r = wcall([&](Api& a) { return a.listings(c.text2, c.number); });
                if (report(r)) edit([&](Snapshot& s) { s.listings = r.value, s.listings_loaded = true; });
                break;
            }
            case T::JoinListing: {
                if (refused_as_guest()) break;
                auto r = wcall([&](Api& a) { return a.join_listing(c.text); });
                if (report(r))
                    edit([&](Snapshot& s) {
                        s.outgoing_joins.push_back({r.value.pending_id, OutgoingJoin::State::Waiting});
                        if (s.outgoing_joins.size() > kMaxOutgoing) s.outgoing_joins.erase(s.outgoing_joins.begin());
                    });
                break;
            }
            case T::AnswerJoin: exec_answer_join(c); break;
            case T::AcceptInvite: {
                if (refused_as_guest()) break;
                std::string inviter;
                {
                    std::lock_guard<std::mutex> lk(m);
                    for (const InviteEntry& i : snap.invites)
                        if (i.room == c.text) inviter = i.tag;
                }
                auto r = wcall([&](Api& a) { return a.accept_invite(c.text); });
                if (report(r)) {
                    push_grant({RoomGrant::Kind::Invite, r.value.room, r.value.ticket, r.value.slot, inviter, r.value.host_key_hash});
                    edit([&](Snapshot& s) {
                        s.invites.erase(std::remove_if(s.invites.begin(), s.invites.end(), [&](const InviteEntry& i) { return i.room == c.text; }), s.invites.end());
                    });
                } else if (r.error_code != "cancelled" && !is_failure(r.error_code, r.status)) {
                    edit([&](Snapshot& s) {  // it is gone (expired, full, ...): do not keep offering it
                        s.invites.erase(std::remove_if(s.invites.begin(), s.invites.end(), [&](const InviteEntry& i) { return i.room == c.text; }), s.invites.end());
                    });
                }
                break;
            }
            case T::Invite: {
                if (refused_as_guest() || refused_as_closed()) break;
                if (has_listing && ensure_room() != Room::Ready) break;
                if (!live_room.empty()) {  // into the room the player already hosts
                    auto invited = wcall([&](Api& a) { return a.invite(live_room, c.text); });
                    if (invited.ok || invited.status != 404) {
                        if (report(invited)) name_peer(invited.value.key_hash, invited.value.tag);
                        break;
                    }
                    if (hosting_players) {  // (players are still linked to it: a second room would lead away from them)
                        set_error(kPlayersElsewhere);
                        break;
                    }
                    live_room.clear(), room_for.clear();  // it is gone: a new one
                }
                auto room = wcall([&](Api& a) { return a.create_room_for_invite(c.text); });
                if (!report(room)) break;
                live_room = room.value.room;
                // (the create has sent the invitation: its answer names the invitee, before any guest can be there; by the
                // server's tag, never by what was typed)
                name_peer(room.value.invitee.key_hash, room.value.invitee.tag);
                push_grant({RoomGrant::Kind::Host, room.value.room, room.value.ticket, room.value.slot});
                auto invited = wcall([&](Api& a) { return a.invite(room.value.room, c.text); });
                if (report(invited)) name_peer(invited.value.key_hash, invited.value.tag);
                break;
            }
            case T::ReportTag: report(wcall([&](Api& a) { return a.report_tag(c.text, c.number); })); break;
            case T::ReportListing: report(wcall([&](Api& a) { return a.report_listing(c.text, c.number); })); break;
            case T::DeleteAccount: exec_delete(); break;
            case T::RenewHostTicket:
                room_for.clear();
                if (has_listing) {
                    ensure_room();
                } else {
                    live_room.clear();
                    set_error("The room could not be connected again. Invite again to make a new one.");
                }
                break;
            case T::Register:
            case T::CancelRegister:
            case T::ForgetAccount:
            case T::HostRoomClosed:
            case T::AcceptPinChange: break;  // (handled before)
        }
    }

    template <class T>
    void friend_op(const Result<T>& r) {
        if (report(r) || (r.error_code != "network" && r.error_code != "cancelled")) friends_dirty = true;
    }

    // (m held) a ticket lives 30 s: older ones are of no use to the relay layer
    void prune_grants(std::uint64_t now) {
        grants.erase(std::remove_if(grants.begin(), grants.end(), [&](const RoomGrant& g) { return now >= g.issued_ms && now - g.issued_ms >= kGrantTtlMs; }),
                     grants.end());
    }
    // The server told us `tag` has this key hash, and the player lets them in (an accepted join request, an invitation).
    void name_peer(const Key32& hash, const std::string& tag) {
        std::lock_guard<std::mutex> lk(m);
        peer_names.erase(std::remove_if(peer_names.begin(), peer_names.end(), [&](const auto& p) { return p.first == hash; }), peer_names.end());
        peer_names.emplace_back(hash, tag);
        if (peer_names.size() > Service::kMaxPeerNames) peer_names.pop_front();
    }

    void push_grant(RoomGrant g) {
        const std::uint64_t now = base_clock.now_ms();
        g.issued_ms = now;
        std::lock_guard<std::mutex> lk(m);
        prune_grants(now);
        grants.push_back(std::move(g));
        if (grants.size() > kMaxGrants) grants.erase(grants.begin());
    }

    // ---- registration and the account ----

    void exec_register(Command& c) {
        if (registered) {
            set_error("There is an account already.");
            return;
        }
        if (!identity) {
            std::string err;
            identity = Identity::load_or_create(data_dir, err, rng);
            if (!identity) {
                set_error("Could not make the account key: " + err);
                set_state(ServiceState::NeedsAccount);
                return;
            }
        }
        ensure_api();
        set_state(ServiceState::Registering);
        auto r = wcall([&](Api& a) { return a.register_account(c.text, cur_opts.region); });
        if (halted.load()) return;  // a 426 (on the challenge or on the registration) has made the state UpgradeRequired: leave it
        const bool stopping = stop_flag.load();
        if (r.ok) {
            registered = true;
            std::string err;
            const bool saved = identity->set_tag(r.value.tag, &err);
            edit([&](Snapshot& s) {
                s.own_tag = r.value.tag;
                s.last_error = saved ? std::string() : "The account was made, but its tag could not be saved on this computer.";
            });
            presence_dirty = true;
            next_presence = base_clock.now_ms();
            set_state(ServiceState::Connecting);
            clear_abort();
            return;
        }
        if (r.error_code == "cancelled") {
            clear_abort();
            if (!stopping) set_error("Registration cancelled.");
        } else {
            report(r);
        }
        set_state(ServiceState::NeedsAccount);
    }

    void exec_delete() {
        auto r = wcall([&](Api& a) { return a.delete_me(); });
        if (!report(r)) return;
        drop_account();
    }

    // Forgotten here without the server (it does not accept this account): the key is set aside first, never deleted, since a
    // wrong server address or signing name looks the same as a lost account.
    void exec_forget() {
        if (!identity) return;
        stop_events();
        api.reset();  // (it refers to the identity)
        std::string err;
        if (!identity->set_aside(base_clock.now_ms(), &err)) {
            set_error(err);
            ensure_api();
            if (connected) start_events();
            return;
        }
        drop_account();
    }

    // The account is gone (deleted on the server, or forgotten here without the server: forget_account): the events thread ends,
    // the key and tag files are removed, the snapshot starts again. Pins stay (other people's public keys). No network.
    void drop_account() {
        if (!identity) return;
        stop_events();
        api.reset();  // (it refers to the identity)
        std::string err;
        const bool forgot = identity->forget(&err);
        identity.reset();
        registered = connected = has_listing = republish_pending = false;
        own_id.clear();
        room_for.clear();
        live_room.clear();
        deferred.clear();
        presence_dirty = true;
        friends_dirty = false;
        {
            std::lock_guard<std::mutex> lk(m);
            Snapshot fresh;
            fresh.state = halted.load() ? ServiceState::UpgradeRequired : ServiceState::NeedsAccount;  // (a 426 stays)
            if (halted.load()) fresh.message = snap.message;
            fresh.pin_changed = snap.pin_changed;
            fresh.pins_reset = snap.pins_reset;
            fresh.pins_error = snap.pins_error;
            fresh.revision = snap.revision + 1;
            if (!forgot) fresh.last_error = "The account is gone, but its key file could not be removed from this computer.";
            snap = std::move(fresh);
            grants.clear();
            peer_names.clear();
        }
        warmup_seen = false;
        gate.reset(false);
    }

    // ---- friends ----

    void refresh_friends() {
        friends_dirty = false;
        next_friends = base_clock.now_ms() + kFriendsEveryMs;
        auto f = wcall([&](Api& a) { return a.friends(); });
        if (f.ok) edit([&](Snapshot& s) { s.friends = f.value; });
        else return friends_failed(f);
        auto q = wcall([&](Api& a) { return a.friend_requests(); });
        if (q.ok) edit([&](Snapshot& s) { s.incoming_requests = q.value.incoming, s.outgoing_requests = q.value.outgoing; });
        else friends_failed(q);
    }
    template <class T>
    void friends_failed(const Result<T>& r) {
        if (r.error_code == "cancelled") return;
        set_error(describe(r));
        // (a failure closed the gate: try again when it opens; any other answer waits for the next round)
        if (is_failure(r.error_code, r.status)) next_friends = base_clock.now_ms();
    }

    // ---- listings and joins ----

    void exec_publish(Command& c) {
        ListingSpec spec = c.spec;
        if (cur_opts.join_policy == JoinPolicy::Friends) spec.friends_only = true;  // the UI cannot widen the player's policy
        auto r = wcall([&](Api& a) { return a.publish_listing(spec); });
        if (!report(r)) return;
        own_spec = spec;
        has_listing = true;
        own_id = r.value.id;
        room_for.clear();
        republish_pending = false;
        next_hb = base_clock.now_ms() + kHeartbeatEveryMs;
        edit([&](Snapshot& s) {
            s.own_listing_id = r.value.id;
            s.own_listing_free = -1;
            s.own_listing_slots = own_spec.slots;
            s.muted_until_ms = r.value.muted_until_ms;
        });
    }

    void exec_remove_listing() {
        if (!has_listing) return;
        const std::string id = own_id;
        has_listing = republish_pending = false;  // (without heartbeats it lapses within 60 s even if the delete is lost)
        own_id.clear();
        room_for.clear();
        edit([&](Snapshot& s) { s.own_listing_id.clear(), s.own_listing_free = s.own_listing_slots = -1; });
        report(wcall([&](Api& a) { return a.delete_listing(id); }));
    }

    static constexpr const char* kPlayersElsewhere =
        "Your room on the server changed while players are in your game, so nobody new can be added. Once they leave, open your game again.";

    // The room a new player of the listing goes into. Elsewhere: it is not the one the players of this game are in.
    enum class Room { Ready, Failed, Elsewhere };
    Room ensure_room() {
        if (!has_listing) {
            set_error("There is no listing of yours to accept into.");
            return Room::Failed;
        }
        if (room_for == own_id) return Room::Ready;
        const std::string id = own_id;
        auto r = wcall([&](Api& a) { return a.create_room_for_listing(id); });
        if (!report(r)) return Room::Failed;
        if (hosting_players && !live_room.empty() && r.value.room != live_room) {
            set_error(kPlayersElsewhere);
            return Room::Elsewhere;
        }
        room_for = id;
        live_room = r.value.room;
        push_grant({RoomGrant::Kind::Host, r.value.room, r.value.ticket, r.value.slot});
        return Room::Ready;
    }

    void remove_join_request(const std::string& id) {
        edit([&](Snapshot& s) {
            s.join_requests.erase(std::remove_if(s.join_requests.begin(), s.join_requests.end(), [&](const JoinRequestEntry& j) { return j.id == id; }),
                                  s.join_requests.end());
        });
    }
    void show_join_request(const std::string& id, const std::string& tag, const Key32& hash) {
        edit([&](Snapshot& s) {
            for (const auto& j : s.join_requests)
                if (j.id == id) return;
            s.join_requests.push_back({id, tag, hash});
            if (s.join_requests.size() > kMaxJoinRequests) s.join_requests.erase(s.join_requests.begin());
        });
    }

    bool refused_as_guest() {
        if (!guest) return false;
        set_error("You are in someone's game: leave it first.");
        return true;
    }

    bool refused_as_closed() {
        if (!closed) return false;
        set_error("Your story is already running: nobody can join it now. Go back to the start screen to play together.");
        return true;
    }

    void exec_answer_join(Command& c) {
        const bool autoanswer = c.number == 1;  // answered by the service itself: shown only if that fails
        const std::string id = c.text, tag = c.text2;
        bool accept = c.flag;
        auto fall_back_to_asking = [&] {
            if (autoanswer) show_join_request(id, tag, c.key_hash);
        };
        if (accept && (refused_as_guest() || refused_as_closed())) {  // (the request stays: it can be answered later)
            fall_back_to_asking();
            return;
        }
        bool elsewhere = false;
        if (accept) {
            const Room room = ensure_room();
            if (room == Room::Failed) {
                fall_back_to_asking();
                return;
            }
            if (room == Room::Elsewhere) accept = false, elsewhere = true;  // they could not be taken in: say no rather than leave them waiting
        }
        // Named BEFORE the answer goes out: the guest's PEER may reach the relay link while the answer is still on its way.
        // (tag and hash are in the command: from the event, or from the entry the player accepted, taken by post())
        if (accept && !tag.empty()) name_peer(c.key_hash, tag);
        auto r = wcall([&](Api& a) { return a.answer_join(id, accept); });
        const bool worked = report(r);
        if (worked || (r.error_code != "network" && r.error_code != "cancelled" && !is_failure(r.error_code, r.status))) remove_join_request(id);
        else fall_back_to_asking();
        if (worked && elsewhere) set_error(kPlayersElsewhere);  // (an answered call clears the error: say why again)
    }

    // ---- pins ----

    void exec_accept_pin(Command& c) {
        std::array<std::uint8_t, 32> key{}, hash{};
        bool found = false, key_known = true;
        {
            std::lock_guard<std::mutex> lk(m);
            for (const auto& p : snap.pin_changed)
                if (p.tag == c.text) {
                    key = p.new_key;
                    key_known = p.key_known;
                    hash = p.new_hash;
                    found = true;
                }
        }
        if (!found || !pins) return;
        bool ok;
        std::string perr;
        bool reset;
        {
            std::lock_guard<std::mutex> lk(pins_m);
            if (key_known) ok = pins->accept_change(c.text, key);
            else ok = pins->accept_hash(c.text, hash);
            perr = pins->last_error();
            reset = pins->was_reset();
        }
        edit([&](Snapshot& s) {
            s.pin_changed.erase(std::remove_if(s.pin_changed.begin(), s.pin_changed.end(), [&](const PinChange& p) { return p.tag == c.text; }), s.pin_changed.end());
            s.pins_error = perr;
            s.pins_reset = reset;
            if (!ok) s.last_error = "The new key was accepted, but could not be saved on this computer.";
        });
    }

    // ---- events (from the poll thread, applied here) ----

    bool is_friend(const std::string& tag) {
        std::lock_guard<std::mutex> lk(m);
        return std::any_of(snap.friends.begin(), snap.friends.end(), [&](const Friend& f) { return f.tag == tag; });
    }

    void handle_event(const Event& ev) {
        using T = Event::Type;
        switch (ev.type) {
            case T::FriendRequest:
                edit([&](Snapshot& s) {
                    if (!contains_tag(s.incoming_requests, ev.tag) && s.incoming_requests.size() < kMaxRequestTags) s.incoming_requests.push_back(ev.tag);
                });
                break;
            case T::FriendAccepted:
                edit([&](Snapshot& s) {
                    s.outgoing_requests.erase(std::remove(s.outgoing_requests.begin(), s.outgoing_requests.end(), ev.tag), s.outgoing_requests.end());
                });
                friends_dirty = true;
                break;
            case T::FriendOnline: {
                bool known = false;
                {
                    std::lock_guard<std::mutex> lk(m);
                    for (Friend& f : snap.friends)
                        if (f.tag == ev.tag) {
                            known = true;
                            if (f.status == "offline") {
                                f.status = "online";
                                f.dungeon.reset();
                                snap.revision++;
                            }
                        }
                }
                if (!known) friends_dirty = true;
                break;
            }
            case T::JoinRequest: {
                const bool automatic = cur_opts.auto_accept && cur_opts.join_policy != JoinPolicy::Ask &&
                                       (cur_opts.join_policy == JoinPolicy::Anyone || is_friend(ev.tag)) && !guest && !closed;
                if (automatic) {
                    Command c = Command::answer_join(ev.id, true);
                    c.number = 1;
                    c.text2 = ev.tag;
                    c.key_hash = ev.key_hash;
                    deferred.push_back(std::move(c));
                } else {
                    show_join_request(ev.id, ev.tag, ev.key_hash);
                }
                break;
            }
            case T::JoinAccepted: {
                // Only the answer to a request of one's own that still waits: a ticket nobody asked for pulls nobody anywhere.
                const auto waiting = [&](const OutgoingJoin& j) { return j.pending_id == ev.id && j.state == OutgoingJoin::State::Waiting; };
                bool asked;
                {
                    std::lock_guard<std::mutex> lk(m);
                    asked = std::any_of(snap.outgoing_joins.begin(), snap.outgoing_joins.end(), waiting);
                }
                if (!asked) break;
                push_grant({RoomGrant::Kind::Guest, std::string(), ev.ticket, -1, ev.tag, ev.host_key_hash});
                edit([&](Snapshot& s) { s.outgoing_joins.erase(std::remove_if(s.outgoing_joins.begin(), s.outgoing_joins.end(), waiting), s.outgoing_joins.end()); });
                break;
            }
            case T::JoinDeclined:
                edit([&](Snapshot& s) {
                    for (OutgoingJoin& j : s.outgoing_joins)
                        if (j.pending_id == ev.id) j.state = OutgoingJoin::State::Declined;
                });
                break;
            case T::Invite:
                edit([&](Snapshot& s) {
                    for (const auto& i : s.invites)
                        if (i.room == ev.room) return;
                    s.invites.push_back({ev.room, ev.tag});
                    if (s.invites.size() > kMaxInvites) s.invites.erase(s.invites.begin());
                });
                break;
        }
    }

    // ---- the schedule ----

    void scheduled() {
        if (!registered || !api || halted.load() || stop_flag.load()) return;
        std::uint64_t now = base_clock.now_ms();
        if (gate.open() && (presence_dirty || now >= next_presence) && presence_budget(now)) send_presence();
        if (stop_flag.load() || halted.load()) return;
        if (connected && gate.open() && (friends_dirty || base_clock.now_ms() >= next_friends)) refresh_friends();
        if (connected && has_listing && gate.open() && republish_pending && base_clock.now_ms() >= republish_at) republish();
        if (connected && has_listing && !republish_pending && gate.open() && base_clock.now_ms() >= next_hb) heartbeat();
        // the server restarted (a warm-up was waited out): its listings are gone
        if (warmup_seen.exchange(false) && has_listing && !republish_pending) {
            republish_pending = true;
            republish_at = base_clock.now_ms();
        }
    }

    void send_presence() {
        auto r = wcall([&](Api& a) { return a.presence(cur_status, cur_opts.appear_offline); });
        if (r.error_code == "cancelled") return;
        if (r.status != 0) presence_tokens -= 1.0;  // the server counted it
        if (r.ok) {
            presence_dirty = false;
            next_presence = base_clock.now_ms() + kPresenceEveryMs;
            if (!connected) {
                connected = true;
                friends_dirty = true;
                start_events();
            }
        } else if (r.error_code == "invalid_args") {
            presence_dirty = false;
            next_presence = base_clock.now_ms() + kPresenceEveryMs;
            set_error(describe(r));
        } else if (is_failure(r.error_code, r.status)) {
            next_presence = base_clock.now_ms();  // again as soon as the gate allows
        } else {
            presence_dirty = false;  // an answer that is no, not a failure of the server: not in a loop
            next_presence = base_clock.now_ms() + kPresenceEveryMs;
            set_error(describe(r));
        }
    }

    void heartbeat() {
        auto r = wcall([&](Api& a) { return a.heartbeat_listing(own_id); });
        if (r.error_code == "cancelled") return;
        if (r.ok) {
            next_hb = base_clock.now_ms() + kHeartbeatEveryMs;
            edit([&](Snapshot& s) { s.own_listing_free = r.value.free; });
        } else if (r.status == 404) {
            republish_pending = true;  // the server forgot it (a restart): publish it again
            republish_at = base_clock.now_ms();
        } else if (is_failure(r.error_code, r.status)) {
            next_hb = base_clock.now_ms();
        } else {
            next_hb = base_clock.now_ms() + kHeartbeatEveryMs;
        }
    }

    void republish() {
        auto r = wcall([&](Api& a) { return a.publish_listing(own_spec); });
        if (r.error_code == "cancelled") return;
        if (r.ok) {
            own_id = r.value.id;
            room_for.clear();
            republish_pending = false;
            next_hb = base_clock.now_ms() + kHeartbeatEveryMs;
            edit([&](Snapshot& s) {
                s.own_listing_id = r.value.id;
                s.own_listing_free = -1;
                s.muted_until_ms = r.value.muted_until_ms;
            });
        } else if (is_failure(r.error_code, r.status)) {
            republish_at = base_clock.now_ms();  // when the gate opens
        } else {
            republish_at = base_clock.now_ms() + kRepublishRetryMs;
        }
    }

    // How long the worker may sleep (ms; at most a slice).
    std::uint64_t next_due(std::uint64_t now) {
        std::uint64_t dt = std::uint64_t(kSlice.count());
        if (!registered || !api || halted.load()) return dt;
        const bool open = gate.open();
        const std::uint64_t gate_until = open ? 0 : gate.until();
        auto at = [&](std::uint64_t t) {
            if (!open) t = std::max(t, gate_until);
            dt = std::min(dt, t > now ? t - now : std::uint64_t(0));
        };
        at(presence_dirty ? std::max(now, presence_budget_at(now)) : next_presence);
        if (connected) {
            at(friends_dirty ? now : next_friends);
            if (has_listing) at(republish_pending ? republish_at : next_hb);
        }
        if (!deferred.empty()) at(now);
        return dt;
    }

    void wait_for_work() {
        const std::uint64_t dt = next_due(base_clock.now_ms());
        gate.set_phase(0, 4);  // (not under m: the test hook settle() takes m while it holds the hook's own lock)
        {
            std::unique_lock<std::mutex> lk(m);
            cv.wait_for(lk, Ms(std::max<std::uint64_t>(dt, 5)), [&] {
                return stop_flag.load() || !queue.empty() || !inbox.empty() || status_dirty || opts_changed || wake_flag;
            });
        }
        gate.set_phase(0, 1);
    }

    // ---- the events thread ----

    void start_events() {
        if (events_thread.joinable()) return;
        events_cancel = false;
        if (stop_flag.load() || halted.load()) events_cancel = true;
        fast_empties = 0;
        gate.set_phase(1, 1);
        std::unique_ptr<Api> ev = make_api(*identity, &events_cancel, base_clock, rng);
        ev->set_cancel(&events_cancel);
        ev->set_wait_observer([this](std::uint64_t ms) { api_sleeping(ms); });
        events_thread = std::thread([this, a = std::move(ev)]() mutable { events_loop(*a); });
    }

    void stop_events() {
        if (!events_thread.joinable()) return;
        events_cancel = true;
        gate.wake();
        events_thread.join();
        events_cancel = stop_flag.load() || halted.load();
    }

    void events_loop(Api& a) {
        std::uint64_t not_before = 0;
        while (!events_cancel.load()) {
            CallOpts o;
            o.lane = 1;
            o.strict = true;  // anything but a success of the poll (a 404 or 400 from a proxy too) backs off, doubling
            o.not_before = not_before;
            std::uint64_t t0 = base_clock.now_ms();
            auto r = call(a, events_cancel, [&](Api& x) {
                t0 = base_clock.now_ms();  // (after the gate and the pacing wait: only the poll itself counts)
                return x.events(25);
            }, o);
            if (r.error_code == "cancelled") break;
            not_before = 0;
            if (!r.ok) {
                fast_empties = 0;
                continue;  // (note() has closed the gate)
            }
            const std::uint64_t took = base_clock.now_ms() - t0;
            if (r.value.empty()) {
                // Poll again at once, but a server that answers `[]` at once, again and again, is not holding the poll: after a
                // few such answers space them out 1 s, 2 s, 4 s ... (up to 30 s).
                if (took < kFastPollMs) {
                    if (++fast_empties > kFastEmptiesAllowed) {
                        const int shift = std::min(fast_empties - kFastEmptiesAllowed - 1, 5);
                        not_before = base_clock.now_ms() + std::min<std::uint64_t>(std::uint64_t(1000) << shift, 30000);
                    }
                } else {
                    fast_empties = 0;
                }
                continue;
            }
            fast_empties = 0;
            {
                std::lock_guard<std::mutex> lk(m);
                for (Event& e : r.value) inbox.push_back(std::move(e));
                cv.notify_all();
            }
        }
        gate.set_phase(1, 0);
    }

    // ---- for the outside ----

    void start() {
        std::lock_guard<std::mutex> life(lifecycle_m);
        if (worker.joinable()) return;
        stop_flag = false;
        worker_cancel = false;
        events_cancel = false;
        abort_register = false;
        halted = false;
        warmup_seen = false;
        gate.reset(true);
        {
            std::lock_guard<std::mutex> lk(m);
            grants.clear();
            snap.account_rejected = false;
        }
        set_state(registered ? ServiceState::Connecting : ServiceState::NeedsAccount);
        worker = std::thread([this] { run(); });
    }

    void stop() {
        std::lock_guard<std::mutex> life(lifecycle_m);
        if (!worker.joinable()) return;
        stop_flag = true;
        worker_cancel = true;
        events_cancel = true;
        gate.wake();
        {
            std::lock_guard<std::mutex> lk(m);
            cv.notify_all();
        }
        worker.join();
        {
            std::lock_guard<std::mutex> lk(m);
            grants.clear();  // (a ticket does not outlive the service)
        }
        set_state(ServiceState::Off);
    }
};

// ---------------------------------------------------------------------------------------------------------------------------
// the public face

Service::Service(ServiceDeps deps) : impl_(std::make_unique<Impl>(deps)) {}

Service::~Service() { stop(); }

void Service::start() { impl_->start(); }
void Service::stop() { impl_->stop(); }

Snapshot Service::snapshot() const {
    std::lock_guard<std::mutex> lk(impl_->m);
    return impl_->snap;
}

void Service::post(Command command) {
    Impl& s = *impl_;
    if (command.type == Command::Type::CancelRegister) {
        // Not queued: the worker is busy inside the registration, so this is a flag the Api looks at.
        std::lock_guard<std::mutex> lk(s.m);
        if (s.snap.state == ServiceState::Registering) {
            s.abort_register = true;
            s.worker_cancel = true;
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lk(s.m);
        if (s.queue.size() >= kMaxQueued) {
            s.snap.last_error = "Too many things are waiting for the server.";
            s.snap.revision++;
            return;
        }
        if (command.type == Command::Type::AnswerJoin) {
            // Who is being accepted, as the player saw them: newer requests can push the entry out of the list before the
            // command runs.
            command.number = 0;  // (1 is the service's own auto-accept, which never comes this way)
            command.text2.clear();
            command.key_hash = {};
            for (const auto& j : s.snap.join_requests)
                if (j.id == command.text) command.text2 = j.tag, command.key_hash = j.key_hash;
        }
        s.queue.push_back(std::move(command));
    }
    s.cv.notify_all();
}

void Service::set_status(Presence status) {
    Impl& s = *impl_;
    {
        std::lock_guard<std::mutex> lk(s.m);
        if (s.status.kind == status.kind && s.status.dungeon == status.dungeon) return;  // (the game may call this every frame)
        s.status = status;
        s.status_dirty = true;
    }
    s.cv.notify_all();
}

void Service::set_options(ServiceOptions options) {
    Impl& s = *impl_;
    {
        std::lock_guard<std::mutex> lk(s.m);
        const ServiceOptions& o = s.opts;
        if (o.auto_accept == options.auto_accept && o.appear_offline == options.appear_offline && o.join_policy == options.join_policy &&
            o.region == options.region)
            return;
        s.opts = std::move(options);
        s.opts_changed = true;
    }
    s.cv.notify_all();
}

Pins::PinResult Service::note_peer_key(const std::string& tag, const std::array<std::uint8_t, 32>& ed_pub) {
    Impl& s = *impl_;
    if (!s.pins) return Pins::PinResult::Invalid;
    Pins::PinResult result;
    std::optional<std::array<std::uint8_t, 32>> old;  // the hash the tag was held to
    std::string perr;
    bool reset;
    {
        std::lock_guard<std::mutex> lk(s.pins_m);
        result = s.pins->check(tag, ed_pub);
        if (result == Pins::PinResult::Changed) old = s.pins->pinned_hash(tag);
        perr = s.pins->last_error();
        reset = s.pins->was_reset();
    }
    s.edit([&](Snapshot& snap) {
        snap.pins_error = perr;
        snap.pins_reset = reset;
        if (result != Pins::PinResult::Changed) return;
        for (PinChange& p : snap.pin_changed)
            if (p.tag == tag) {
                p.key_known = true;
                p.new_key = ed_pub;
                p.new_fingerprint = Pins::fingerprint(ed_pub);
                return;
            }
        if (snap.pin_changed.size() >= kMaxPinChanges) return;
        PinChange p;
        p.tag = tag;
        p.old_fingerprint = old ? Pins::fingerprint_of_hash(*old) : std::string();
        p.new_fingerprint = Pins::fingerprint(ed_pub);
        p.new_key = ed_pub;
        snap.pin_changed.push_back(std::move(p));
    });
    return result;
}

void Service::note_peer_hash(const std::string& tag, const Key32& key_hash) {
    Impl& s = *impl_;
    if (!s.pins) return;
    const auto old = s.pins->pinned_hash(tag);
    if (!old || *old == key_hash) return;
    s.edit([&](Snapshot& snap) {
        for (const PinChange& p : snap.pin_changed)
            if (p.tag == tag) return;  // (a change seen with the whole key is worth more than its hash)
        if (snap.pin_changed.size() >= kMaxPinChanges) return;
        PinChange p;
        p.tag = tag;
        p.old_fingerprint = Pins::fingerprint_of_hash(*old);
        p.new_fingerprint = Pins::fingerprint_of_hash(key_hash);
        p.key_known = false;
        p.new_hash = key_hash;
        snap.pin_changed.push_back(std::move(p));
    });
}

void Service::set_guest(bool guest) { impl_->guest = guest; }
void Service::set_closed(bool closed) { impl_->closed = closed; }
void Service::set_hosting_players(bool players) { impl_->hosting_players = players; }

Pins* Service::pins() { return impl_->pins.get(); }

std::int64_t Service::server_now_ms() const {
    return std::int64_t(impl_->base_clock.now_ms()) + impl_->clock_offset.load();
}

bool Service::pin_blocked(const std::string& tag) const {
    std::lock_guard<std::mutex> lk(impl_->m);
    return std::any_of(impl_->snap.pin_changed.begin(), impl_->snap.pin_changed.end(), [&](const PinChange& p) { return p.tag == tag; });
}

std::string Service::tag_of(const Key32& key_hash) const {
    std::lock_guard<std::mutex> lk(impl_->m);
    for (const auto& p : impl_->peer_names)
        if (p.first == key_hash) return p.second;
    return {};
}

std::vector<RoomGrant> Service::take_grants() {
    const std::uint64_t now = impl_->base_clock.now_ms();
    std::lock_guard<std::mutex> lk(impl_->m);
    impl_->prune_grants(now);
    std::vector<RoomGrant> out;
    out.swap(impl_->grants);
    return out;
}

void Service::wake() {
    Impl& s = *impl_;
    {
        std::lock_guard<std::mutex> lk(s.m);
        s.wake_flag = true;
    }
    s.cv.notify_all();
    s.gate.wake();
}

bool Service::settle(bool worker_blocked_ok, bool events_parked, std::chrono::milliseconds limit) {
    Impl& s = *impl_;
    const std::uint64_t began = s.pass_begin.load(), c0 = s.gate.checks(0), c1 = s.gate.checks(1);
    wake();
    return s.gate.settle_wait(
        [&] {
            const int p0 = s.gate.phase(0), p1 = s.gate.phase(1);
            // the worker: not running, blocked in a request the caller expects, idle after a pass that began after the wake, or
            // parked in the gate after looking at it again
            const bool worker = p0 == 0 || (p0 == 2 && worker_blocked_ok) || (p0 == 4 && s.pass_end.load() >= began + 1) ||
                                (p0 == 3 && s.gate.checks(0) > c0);
            // the events thread: not running, inside its long poll, or parked in the gate after looking at it again
            bool quiet;
            {
                std::lock_guard<std::mutex> lk(s.m);  // nothing is waiting for the worker (an event just handed over, a command)
                quiet = s.queue.empty() && s.inbox.empty() && !s.status_dirty && !s.opts_changed;
            }
            const bool events = p1 == 0 || (p1 == 2 && !events_parked) || (p1 == 3 && s.gate.checks(1) > c1);
            return worker && events && quiet;
        },
        limit);
}

}  // namespace skyonline
