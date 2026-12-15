#include "skyonline/service.hpp"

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
constexpr std::uint64_t kPresenceRefillMs = 5000;
constexpr std::uint64_t kMaxHoldMs = 301000;        // the longest legal wait (Retry-After 300 s) plus a second: a due time further away is a clock jump
constexpr std::size_t kMaxQueued = 64, kMaxDeferred = 32, kMaxJoinRequests = 8, kMaxInvites = 16, kMaxOutgoing = 8, kMaxGrants = 8;
constexpr std::size_t kMaxPinChanges = 64;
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

class Gate {
public:
    explicit Gate(Clock& clock) : clock_(clock) {}

    // Blocks until no failure delay is pending. False when `cancel` is set or the gate was halted (426).
    bool wait_open(const std::atomic<bool>& cancel) {
        std::unique_lock<std::mutex> lk(m_);
        for (;;) {
            checks_++;
            if (cancel.load() || halted_) return false;
            const std::uint64_t now = clock_.now_ms();
            if (until_ > now + kMaxHoldMs) until_ = now;  // the clock went back
            if (now >= until_) return true;
            cv_.wait_for(lk, std::min<Ms>(Ms(until_ - now), kSlice));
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
    // A failure: returns the attempt number (0 for the first of a streak); the caller computes the delay and calls hold_for.
    int begin_failure() {
        std::lock_guard<std::mutex> lk(m_);
        return failures_++;
    }
    void hold_for(std::uint64_t ms) { hold_until(clock_.now_ms() + ms); }
    void hold_until(std::uint64_t t) {
        std::lock_guard<std::mutex> lk(m_);
        until_ = std::max(until_, std::min(t, clock_.now_ms() + kMaxHoldMs));
        cv_.notify_all();
    }
    void success() {
        std::lock_guard<std::mutex> lk(m_);
        failures_ = 0;
    }
    void halt() {
        std::lock_guard<std::mutex> lk(m_);
        halted_ = true;
        cv_.notify_all();
    }
    void reset() {
        std::lock_guard<std::mutex> lk(m_);
        halted_ = false;
        failures_ = 0;
        until_ = 0;
    }
    void wake() {
        std::lock_guard<std::mutex> lk(m_);
        cv_.notify_all();
    }
    std::uint64_t checks() const { return checks_.load(); }

private:
    Clock& clock_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::uint64_t until_ = 0;
    int failures_ = 0;
    bool halted_ = false;
    std::atomic<std::uint64_t> checks_{0};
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
    Presence status;
    bool status_dirty = true;
    ServiceOptions opts;
    bool opts_changed = false, wake_flag = false;
    std::mutex pins_m;

    std::atomic<bool> stop_flag{false}, worker_cancel{false}, events_cancel{false}, abort_register{false}, halted{false}, warmup_seen{false};
    std::atomic<std::uint64_t> passes{0};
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
    ListingSpec own_spec;
    Presence cur_status;
    ServiceOptions cur_opts;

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

    // What every Api result goes through: the gate (failure delay or reset), 426, the connection state.
    template <class T>
    void note(Api& a, const Result<T>& r) {
        if (r.error_code == "cancelled") return;
        if (r.error_code == "upgrade_required") {
            halt(r.message);
            return;
        }
        if (is_failure(r.error_code, r.status)) {
            const int attempt = gate.begin_failure();
            gate.hold_for(a.next_delay_ms(attempt, is_throttle(r.error_code, r.status), r.retry_after_s));
            set_offline(describe(r), gate.until());
            return;
        }
        gate.success();
        if (r.ok) set_online();
    }

    // The ONE way to make a request: waits for the gate, makes the call, notes the result.
    template <class F>
    auto call(Api& a, const std::atomic<bool>& cancel, F f) -> decltype(f(a)) {
        using R = decltype(f(a));
        if (halted.load()) return cancelled_result<R>();
        if (!gate.wait_open(cancel)) return cancelled_result<R>();
        R r = f(a);
        note(a, r);
        return r;
    }
    template <class F>
    auto wcall(F f) -> decltype(f(*api)) {  // the worker's
        return call(*api, worker_cancel, std::move(f));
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
        while (!stop_flag.load()) {
            pass();
            passes++;
            if (stop_flag.load()) break;
            wait_for_work();
        }
        stop_events();
        api.reset();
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
        while (n-- > 0 && !stop_flag.load()) {
            Command c = std::move(deferred.front());
            deferred.pop_front();
            if (!run_command(c)) deferred.push_back(std::move(c));
        }
    }

    static bool needs_network(Command::Type t) { return t != Command::Type::AcceptPinChange && t != Command::Type::CancelRegister; }

    // false: not now (the gate is closed): keep it for later.
    bool run_command(Command& c) {
        if (!needs_network(c.type)) {
            if (c.type == Command::Type::AcceptPinChange) exec_accept_pin(c);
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
            case T::PublishListing: exec_publish(c); break;
            case T::RemoveListing: exec_remove_listing(); break;
            case T::RefreshListings: {
                auto r = wcall([&](Api& a) { return a.listings(c.text2, c.number); });
                if (report(r)) edit([&](Snapshot& s) { s.listings = r.value, s.listings_loaded = true; });
                break;
            }
            case T::JoinListing: {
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
                auto r = wcall([&](Api& a) { return a.accept_invite(c.text); });
                if (report(r)) {
                    push_grant({RoomGrant::Kind::Invite, r.value.room, r.value.ticket, r.value.slot});
                    edit([&](Snapshot& s) {
                        s.invites.erase(std::remove_if(s.invites.begin(), s.invites.end(), [&](const InviteEntry& i) { return i.room == c.text; }), s.invites.end());
                    });
                } else if (r.error_code != "network" && r.error_code != "cancelled") {
                    edit([&](Snapshot& s) {  // it is gone (expired, full, ...): do not keep offering it
                        s.invites.erase(std::remove_if(s.invites.begin(), s.invites.end(), [&](const InviteEntry& i) { return i.room == c.text; }), s.invites.end());
                    });
                }
                break;
            }
            case T::Invite: {
                auto room = wcall([&](Api& a) { return a.create_room_for_invite(c.text); });
                if (!report(room)) break;
                push_grant({RoomGrant::Kind::Host, room.value.room, room.value.ticket, room.value.slot});
                report(wcall([&](Api& a) { return a.invite(room.value.room, c.text); }));
                break;
            }
            case T::ReportTag: report(wcall([&](Api& a) { return a.report_tag(c.text, c.number); })); break;
            case T::ReportListing: report(wcall([&](Api& a) { return a.report_listing(c.text, c.number); })); break;
            case T::DeleteAccount: exec_delete(); break;
            case T::Register:
            case T::CancelRegister:
            case T::AcceptPinChange: break;  // (handled before)
        }
    }

    template <class T>
    void friend_op(const Result<T>& r) {
        if (report(r) || (r.error_code != "network" && r.error_code != "cancelled")) friends_dirty = true;
    }

    void push_grant(RoomGrant g) {
        std::lock_guard<std::mutex> lk(m);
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
        stop_events();
        api.reset();  // (it refers to the identity)
        std::string err;
        const bool forgot = identity->forget(&err);
        identity.reset();
        registered = connected = has_listing = republish_pending = false;
        own_id.clear();
        room_for.clear();
        deferred.clear();
        presence_dirty = true;
        friends_dirty = false;
        {
            std::lock_guard<std::mutex> lk(m);
            Snapshot fresh;
            fresh.state = ServiceState::NeedsAccount;
            fresh.pin_changed = snap.pin_changed;
            fresh.pins_reset = snap.pins_reset;
            fresh.pins_error = snap.pins_error;
            fresh.revision = snap.revision + 1;
            if (!forgot) fresh.last_error = "The account is deleted, but its key file could not be removed from this computer.";
            snap = std::move(fresh);
            grants.clear();
        }
        warmup_seen = false;
        gate.reset();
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
            s.muted_until_ms = r.value.muted_until_ms;
        });
    }

    void exec_remove_listing() {
        if (!has_listing) return;
        const std::string id = own_id;
        has_listing = republish_pending = false;  // (without heartbeats it lapses within 60 s even if the delete is lost)
        own_id.clear();
        room_for.clear();
        edit([&](Snapshot& s) { s.own_listing_id.clear(), s.own_listing_free = -1; });
        report(wcall([&](Api& a) { return a.delete_listing(id); }));
    }

    bool ensure_room() {
        if (!has_listing) {
            set_error("There is no listing of yours to accept into.");
            return false;
        }
        if (room_for == own_id) return true;
        const std::string id = own_id;
        auto r = wcall([&](Api& a) { return a.create_room_for_listing(id); });
        if (!report(r)) return false;
        room_for = id;
        push_grant({RoomGrant::Kind::Host, r.value.room, r.value.ticket, r.value.slot});
        return true;
    }

    void remove_join_request(const std::string& id) {
        edit([&](Snapshot& s) {
            s.join_requests.erase(std::remove_if(s.join_requests.begin(), s.join_requests.end(), [&](const JoinRequestEntry& j) { return j.id == id; }),
                                  s.join_requests.end());
        });
    }
    void show_join_request(const std::string& id, const std::string& tag) {
        edit([&](Snapshot& s) {
            for (const auto& j : s.join_requests)
                if (j.id == id) return;
            s.join_requests.push_back({id, tag});
            if (s.join_requests.size() > kMaxJoinRequests) s.join_requests.erase(s.join_requests.begin());
        });
    }

    void exec_answer_join(Command& c) {
        const bool autoanswer = c.number == 1;  // answered by the service itself: shown only if that fails
        const std::string id = c.text, tag = c.text2;
        const bool accept = c.flag;
        auto fall_back_to_asking = [&] {
            if (autoanswer) show_join_request(id, tag);
        };
        if (accept && !ensure_room()) {
            fall_back_to_asking();
            return;
        }
        auto r = wcall([&](Api& a) { return a.answer_join(id, accept); });
        const bool worked = report(r);
        if (worked || (r.error_code != "network" && r.error_code != "cancelled" && !is_failure(r.error_code, r.status))) remove_join_request(id);
        else fall_back_to_asking();
    }

    // ---- pins ----

    void exec_accept_pin(Command& c) {
        std::array<std::uint8_t, 32> key{};
        bool found = false;
        {
            std::lock_guard<std::mutex> lk(m);
            for (const auto& p : snap.pin_changed)
                if (p.tag == c.text) {
                    key = p.new_key;
                    found = true;
                }
        }
        if (!found) return;
        bool ok;
        std::string perr;
        bool reset;
        {
            std::lock_guard<std::mutex> lk(pins_m);
            ok = pins->accept_change(c.text, key);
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
                                       (cur_opts.join_policy == JoinPolicy::Anyone || is_friend(ev.tag));
                if (automatic) {
                    Command c = Command::answer_join(ev.id, true);
                    c.number = 1;
                    c.text2 = ev.tag;
                    deferred.push_back(std::move(c));
                } else {
                    show_join_request(ev.id, ev.tag);
                }
                break;
            }
            case T::JoinAccepted:
                push_grant({RoomGrant::Kind::Guest, std::string(), ev.ticket, -1});
                edit([&](Snapshot& s) {
                    auto it = std::find_if(s.outgoing_joins.begin(), s.outgoing_joins.end(), [](const OutgoingJoin& j) { return j.state == OutgoingJoin::State::Waiting; });
                    if (it != s.outgoing_joins.end()) s.outgoing_joins.erase(it);
                });
                break;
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
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, Ms(std::max<std::uint64_t>(dt, 5)), [&] {
            return stop_flag.load() || !queue.empty() || !inbox.empty() || status_dirty || opts_changed || wake_flag;
        });
    }

    // ---- the events thread ----

    void start_events() {
        if (events_thread.joinable()) return;
        events_cancel = false;
        if (stop_flag.load() || halted.load()) events_cancel = true;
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
        while (!events_cancel.load()) {
            auto r = call(a, events_cancel, [](Api& x) { return x.events(25); });
            if (r.error_code == "cancelled") break;
            if (!r.ok) {
                // A failure has closed the gate already; any other refusal of the poll (a 404, a 400) must not become a tight loop.
                if (!is_failure(r.error_code, r.status)) gate.hold_for(a.next_delay_ms(gate.begin_failure(), false, 0));
                continue;
            }
            if (r.value.empty()) continue;  // poll again at once
            {
                std::lock_guard<std::mutex> lk(m);
                for (Event& e : r.value) inbox.push_back(std::move(e));
                cv.notify_all();
            }
        }
    }

    // ---- for the outside ----

    void start() {
        if (worker.joinable()) return;
        stop_flag = false;
        worker_cancel = false;
        events_cancel = false;
        abort_register = false;
        halted = false;
        warmup_seen = false;
        gate.reset();
        set_state(registered ? ServiceState::Connecting : ServiceState::NeedsAccount);
        worker = std::thread([this] { run(); });
    }

    void stop() {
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
    Pins::PinResult result;
    std::optional<std::array<std::uint8_t, 32>> old;
    std::string perr;
    bool reset;
    {
        std::lock_guard<std::mutex> lk(s.pins_m);
        result = s.pins->check(tag, ed_pub);
        if (result == Pins::PinResult::Changed) old = s.pins->pinned(tag);
        perr = s.pins->last_error();
        reset = s.pins->was_reset();
    }
    s.edit([&](Snapshot& snap) {
        snap.pins_error = perr;
        snap.pins_reset = reset;
        if (result != Pins::PinResult::Changed) return;
        for (PinChange& p : snap.pin_changed)
            if (p.tag == tag) {
                p.new_key = ed_pub;
                p.new_fingerprint = Pins::fingerprint(ed_pub);
                return;
            }
        if (snap.pin_changed.size() >= kMaxPinChanges) return;
        PinChange p;
        p.tag = tag;
        p.old_fingerprint = old ? Pins::fingerprint(*old) : std::string();
        p.new_fingerprint = Pins::fingerprint(ed_pub);
        p.new_key = ed_pub;
        snap.pin_changed.push_back(std::move(p));
    });
    return result;
}

bool Service::pin_blocked(const std::string& tag) const {
    std::lock_guard<std::mutex> lk(impl_->m);
    return std::any_of(impl_->snap.pin_changed.begin(), impl_->snap.pin_changed.end(), [&](const PinChange& p) { return p.tag == tag; });
}

std::vector<RoomGrant> Service::take_grants() {
    std::lock_guard<std::mutex> lk(impl_->m);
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

std::uint64_t Service::activity() const { return impl_->passes.load() + impl_->gate.checks(); }

}  // namespace skyonline
