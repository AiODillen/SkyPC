// The relay session state machine; see relay_client.hpp. The Rust references are server-rs/src/relay/ (the relay) and
// server-rs/tests/testclient/mod.rs (a working client).
#include "skyonline/relay_client.hpp"

#include <algorithm>
#include <cstring>

#include <sodium.h>

namespace skyonline {

namespace {

constexpr std::uint8_t kReasonRestart = 7, kReasonLeft = 2;
constexpr std::uint8_t kPeerJoined = 1, kPeerLeft = 2, kPeerKicked = 3, kPeerReplaced = 5;
constexpr std::uint64_t kHelloFirstWaitMs = 250;  // 250 ms << try
constexpr std::uint64_t kResumeWaitsMs[RelayClient::kResumeRetries] = {500, 1000, 2000, 4000, 8000, 15000, 15000, 15000};
constexpr std::uint64_t kMaxStep = std::uint64_t(1) << 40;   // one call never moves the internal time more than this
constexpr std::uint64_t kMaxTime = std::uint64_t(1) << 62;

template <class A>
void wipe(A& a) {
    sodium_memzero(a.data(), a.size());
}

void wipe_credential(Credential& c) {
    if (!c.bytes48.empty()) sodium_memzero(c.bytes48.data(), c.bytes48.size());
    if (!c.roster100.empty()) sodium_memzero(c.roster100.data(), c.roster100.size());
    c = Credential{};
}

bool credential_shape_ok(const Credential& c) { return c.bytes48.size() == kCredentialLen && c.roster100.size() == kRosterLen; }

}  // namespace

RelayClient::RelayClient(Ed25519Keys id, Rng* rng, Options options) : id_(id), rng_(rng ? rng : &system_rng()), opt_(options) {}

RelayClient::~RelayClient() {
    wipe(id_.secret);
    wipe_attempt();
    wipe(join_ticket_);
    reset_session();
    wipe_credential(cred_);
}

void RelayClient::wipe_attempt() {
    wipe(att_.cookie);
    wipe(att_.ticket);
    wipe(att_.eph_secret);
    wipe(att_.eph_pub);
}

void RelayClient::reset_session() {
    wipe(keys_.up);
    wipe(keys_.down);
    wipe(conn_);
    slot_ = 0;
    replay_ = ReplayWindow();
    counter_ = 0;
    last_sent_ = t_;
    keeps_out_ = 0;
    last_keep_ = 0;
    alive_t_ = t_;
    keep_now_ = false;
    reconnect_pending_ = false;
    leaving_ = false;
    leave_timer_ = false;
    member_pending_ = false;
    rebind_ = Rebind::None;
    peers_.clear();
    early_peers_.clear();
}

void RelayClient::tick(std::uint64_t now_ms) {
    if (have_wall_ && now_ms > wall_) t_ = std::min(kMaxTime, t_ + std::min(now_ms - wall_, kMaxStep));
    wall_ = now_ms;
    have_wall_ = true;
}

bool RelayClient::credential_expired() const { return wall_ >= cred_.expiry_ms; }

std::uint64_t RelayClient::jitter(std::uint64_t base) {
    std::uint8_t b[2] = {0, 0};
    rng_->bytes(b, 2);
    const std::uint64_t v = (std::uint64_t(b[0]) << 8) | b[1];
    const std::uint64_t permille = 750 + ((v * 500) >> 16);  // 750 .. 1249: -25 % .. +24.9 %
    return base * permille / 1000;
}

void RelayClient::push_event(RelayEvent e) {
    // A hostile relay cannot grow the queue: DELIVERs stop at kMaxEvents, every other event at twice that (so a flood of
    // DELIVERs can never push out a Welcome). The events that END a session (Gone, ResumeFailed, NeedNewTicket, Unreachable) are
    // never dropped: a session ends once per connect/resume call, so they cannot be made to pile up, and losing one would leave the
    // caller waiting on a session that is over.
    const bool terminal = std::holds_alternative<relay_event::Gone>(e) || std::holds_alternative<relay_event::ResumeFailed>(e) ||
                          std::holds_alternative<relay_event::NeedNewTicket>(e) || std::holds_alternative<relay_event::Unreachable>(e);
    const std::size_t cap = std::holds_alternative<relay_event::Deliver>(e) ? kMaxEvents : 2 * kMaxEvents;
    if (!terminal && events_.size() >= cap) return;
    events_.push_back(std::move(e));
}

std::optional<RelayEvent> RelayClient::next_event() {
    if (events_.empty()) return std::nullopt;
    RelayEvent e = std::move(events_.front());
    events_.pop_front();
    return e;
}

void RelayClient::finish(RelayEvent e) {
    reset_session();
    wipe_attempt();
    wipe(join_ticket_);
    have_join_ticket_ = false;
    out_.clear();
    state_ = State::Idle;
    push_event(std::move(e));
}

// ---- starting ----

void RelayClient::start_attempt() {
    wipe_attempt();
    early_peers_.clear();
    state_ = State::AwaitCookie;
    hello_tries_ = 0;
    hello_due_ = t_;
}

void RelayClient::connect(const Id16& ticket, std::uint64_t now_ms) {
    tick(now_ms);
    reset_session();
    wipe_attempt();
    out_.clear();
    wipe_credential(cred_);
    kicked_.clear();
    join_ticket_ = ticket;
    have_join_ticket_ = true;
    mode_ = Mode::Join;
    resume_idx_ = 0;
    start_attempt();
}

void RelayClient::resume(const Credential& credential, const std::vector<Key32>& kicked, std::uint64_t now_ms) {
    tick(now_ms);
    reset_session();
    wipe_attempt();
    wipe(join_ticket_);
    have_join_ticket_ = false;
    out_.clear();
    wipe_credential(cred_);
    state_ = State::Idle;
    kicked_.assign(kicked.end() - std::min(kicked.size(), kMaxKicked), kicked.end());
    // The fields next to the bytes are not trusted: the credential is parsed again and the slot and the expiry it claims must be
    // the ones inside the 48 bytes (the expiry decides how long the schedule runs, the slot which connection the relay hands out).
    Credential parsed;
    if (!credential_shape_ok(credential) || !parse_credential(credential.bytes48, credential.roster100, parsed) ||
        parsed.slot != credential.slot || parsed.expiry_ms != credential.expiry_ms) {
        push_event(relay_event::ResumeFailed{});
        return;
    }
    cred_ = parsed;
    if (credential_expired()) {
        push_event(relay_event::ResumeFailed{});
        return;
    }
    mode_ = Mode::Resume;
    resume_idx_ = 0;
    start_attempt();
}

// The session is lost (or paused): resume with the newest credential, first attempt at once.
void RelayClient::begin_resume(bool announce) {
    if (!credential_shape_ok(cred_) || credential_expired()) {
        finish(relay_event::ResumeFailed{});
        return;
    }
    if (announce) push_event(relay_event::Reconnecting{});
    reset_session();  // (datagrams still queued for the old connection leave with the next poll: the relay ignores them)
    mode_ = Mode::Resume;
    resume_idx_ = 0;
    start_attempt();
}

void RelayClient::schedule_next_resume() {
    wipe_attempt();
    early_peers_.clear();
    if (credential_expired() || resume_idx_ >= kResumeRetries) {
        finish(relay_event::ResumeFailed{});
        return;
    }
    resume_at_ = t_ + jitter(kResumeWaitsMs[resume_idx_]);
    resume_idx_++;
    state_ = State::ResumeWait;
}

// One handshake attempt did not work out.
void RelayClient::attempt_failed(bool no_cookie) {
    wipe_attempt();
    early_peers_.clear();
    if (mode_ == Mode::Join) {
        // The ticket is spent (or was never used): a new one is needed, from the finder.
        finish(no_cookie ? RelayEvent(relay_event::Unreachable{}) : RelayEvent(relay_event::NeedNewTicket{}));
        return;
    }
    schedule_next_resume();
}

// ---- the handshake ----

void RelayClient::on_cookie(const Id16& cookie) {
    att_.cookie = cookie;
    rng_->bytes(att_.eph_secret.data(), att_.eph_secret.size());
    att_.eph_pub = x25519_public(att_.eph_secret);
    Bytes d;
    if (mode_ == Mode::Join) {
        if (!have_join_ticket_) {
            attempt_failed(false);
            return;
        }
        att_.ticket = join_ticket_;
        d = join(cookie, att_.ticket, id_, att_.eph_pub);
        // The JOIN is built once; its ticket is spent with it and is not kept (the WELCOME check keeps att_.ticket until the
        // attempt ends): a second JOIN needs a new ticket from the caller.
        wipe(join_ticket_);
        have_join_ticket_ = false;
    } else {
        if (credential_expired()) {
            finish(relay_event::ResumeFailed{});
            return;
        }
        att_.ticket = resume_ticket(cred_.bytes48);
        d = skyonline::resume(cookie, cred_.bytes48, id_, att_.eph_pub, cred_.roster100, kicked_list(kicked_));
    }
    if (d.empty()) {
        attempt_failed(false);
        return;
    }
    out_.push_back(std::move(d));
    state_ = State::AwaitWelcome;
    welcome_due_ = t_ + kWelcomeWaitMs;
}

void RelayClient::accept_welcome(const Incoming& w) {
    const bool was_resume = mode_ == Mode::Resume;
    // The PEERs that came before the WELCOME (their MACs could not be checked: there were no keys) are checked now.
    std::vector<Bytes> early;
    early.swap(early_peers_);
    reset_session();
    conn_ = w.conn;
    slot_ = w.slot;
    keys_ = w.keys;
    wipe_attempt();
    wipe(join_ticket_);
    have_join_ticket_ = false;
    state_ = State::Connected;
    last_sent_ = t_;
    alive_t_ = t_;
    keep_now_ = true;  // a KEEP with the first poll: the relay answers it with the CREDENTIAL
    resume_idx_ = 0;
    push_event(relay_event::Welcome{slot_, was_resume});
    for (const Bytes& d : early) {
        const Incoming in = parse_sealed(d.data(), d.size(), keys_);
        if (in.type == Rx::Peer) on_sealed(in);
    }
}

// ---- receiving ----

void RelayClient::receive(const std::uint8_t* data, std::size_t n, std::uint64_t now_ms) {
    tick(now_ms);
    if (data == nullptr || n < 2 || n > kMaxDatagram || data[0] != kVersion) return;
    switch (state_) {
        case State::AwaitCookie: {
            const Incoming u = parse_unsealed(data, n);
            if (u.type == Rx::Cookie) on_cookie(u.cookie);
            break;
        }
        case State::AwaitWelcome: {
            const std::uint8_t type = data[1];
            if (type == kTypeWelcome) {
                const Incoming w = parse_welcome(data, n, att_.cookie, att_.ticket, att_.eph_secret, att_.eph_pub);
                if (w.type == Rx::Welcome) accept_welcome(w);
            } else if (type == kTypePeer) {
                // The MAC cannot be checked before there are keys. Only a PEER-shaped datagram is kept, and only a few.
                if (n == kPeerLen && early_peers_.size() < kMaxEarlyPeers) early_peers_.emplace_back(data, data + n);
            } else if (parse_unsealed(data, n).type == Rx::Refused) {
                // A hint, but it ends this attempt: the ticket may be spent either way.
                attempt_failed(false);
            }
            break;
        }
        case State::Connected: {
            const Incoming u = parse_unsealed(data, n);
            if (u.type == Rx::Cookie) {
                if (rebind_ == Rebind::AwaitCookie) send_rebind(u.cookie);
            } else if (u.type == Rx::Refused) {
                if (rebind_ == Rebind::AwaitRebound) rebind_failed();
            } else {
                const Incoming in = parse_sealed(data, n, keys_);
                if (in.type != Rx::Bad) on_sealed(in);
            }
            break;
        }
        default: break;  // Idle, ResumeWait: nothing in flight to answer
    }
}

void RelayClient::push_kicked(const Key32& h) {
    for (const Key32& k : kicked_)
        if (ct_equal(k.data(), h.data(), h.size())) return;
    if (kicked_.size() >= kMaxKicked) kicked_.erase(kicked_.begin());
    kicked_.push_back(h);
}

// A sealed message that passed length and MAC: the counter decides, then it is acted on.
void RelayClient::on_sealed(const Incoming& in) {
    if (!replay_.accept(in.relay_counter)) return;
    keeps_out_ = 0;  // the relay answered something: the path is alive
    alive_t_ = t_;
    switch (in.type) {
        case Rx::Deliver: push_event(relay_event::Deliver{in.from, in.body}); break;
        case Rx::KeepAck: break;
        case Rx::Peer:
            if (in.event == kPeerJoined) {
                peers_[in.slot] = in.key_hash;
            } else if (in.event >= kPeerLeft && in.event <= kPeerReplaced) {  // left, kicked, idle, replaced
                if (in.event == kPeerKicked && slot_ == 0) push_kicked(in.key_hash);
                peers_.erase(in.slot);
            }  // an event code of a later protocol revision: passed on below, the member list is not touched
            push_event(relay_event::Peer{in.slot, in.event, in.key_hash});
            break;
        case Rx::Gone:
            if (in.reason == kReasonRestart && !leaving_) {
                push_event(relay_event::Gone{kReasonRestart});
                begin_resume(false);
            } else {
                finish(relay_event::Gone{leaving_ ? kReasonLeft : in.reason});
            }
            break;
        case Rx::Rebound:
            if (rebind_ == Rebind::AwaitRebound && ct_equal(in.conn.data(), conn_.data(), conn_.size())) {
                rebind_ = Rebind::None;
                push_event(relay_event::Rebound{});
            }
            break;
        case Rx::Credential:
            if (in.credential.slot == slot_ && (cred_.bytes48.empty() || in.credential.newer_than(cred_))) {
                // The same bytes and roster again (the relay repeats it every 5 minutes and at a drain): nothing changed.
                if (in.credential.bytes48 == cred_.bytes48 && in.credential.roster100 == cred_.roster100) break;
                wipe_credential(cred_);
                cred_ = in.credential;
                push_event(relay_event::CredentialUpdated{});
            }
            break;
        case Rx::Drain: push_event(relay_event::Drain{in.seconds}); break;
        default: break;
    }
}

// ---- timers ----

std::vector<Bytes> RelayClient::poll(std::uint64_t now_ms) {
    tick(now_ms);
    // Member messages queued since the last poll leave now: that is when "sent" counts for the KEEP rule.
    if (member_pending_) {
        last_sent_ = t_;
        member_pending_ = false;
    }
    if (leaving_ && !leave_timer_) {
        leave_timer_ = true;
        leave_due_ = t_ + kLeaveWaitMs;
    }
    switch (state_) {
        case State::Idle: break;
        case State::AwaitWelcome:
            if (t_ >= welcome_due_) attempt_failed(false);
            break;
        case State::ResumeWait:
            if (credential_expired()) {
                finish(relay_event::ResumeFailed{});
            } else if (t_ >= resume_at_) {
                start_attempt();
            }
            break;
        case State::Connected: connected_step(); break;
        case State::AwaitCookie: break;
    }
    if (state_ == State::AwaitCookie && t_ >= hello_due_) {
        if (hello_tries_ >= kHelloTries) {
            attempt_failed(true);
        } else {
            out_.push_back(hello());
            hello_due_ = t_ + (kHelloFirstWaitMs << hello_tries_);
            hello_tries_++;
        }
    }
    std::vector<Bytes> o;
    o.swap(out_);
    return o;
}

void RelayClient::connected_step() {
    if (leaving_) {
        if (t_ >= leave_due_) finish(relay_event::Gone{kReasonLeft});
        return;
    }
    if (reconnect_pending_) {
        begin_resume(true);
        return;
    }
    if (rebind_ == Rebind::AwaitCookie && t_ >= rebind_due_) {
        if (rebind_tries_ >= kHelloTries) {
            rebind_failed();
        } else {
            out_.push_back(hello());
            rebind_due_ = t_ + (kHelloFirstWaitMs << rebind_tries_);
            rebind_tries_++;
        }
    } else if (rebind_ == Rebind::AwaitRebound && t_ >= rebind_due_) {
        rebind_failed();
    }
    if (keeps_out_ >= kKeepsUnanswered && t_ >= last_keep_ + kKeepAckWaitMs) {
        begin_resume(true);
        return;
    }
    const bool silent = t_ >= last_sent_ + kKeepIdleMs;
    const bool probing = keeps_out_ > 0 && t_ >= last_keep_ + kKeepIdleMs;  // an unanswered KEEP is repeated even under traffic
    // A member that sends but hears nothing never gets to the two rules above: after 10 s without any sealed message it asks for a
    // KEEP_ACK (at most once per 10 s), so a healthy but quiet relay is not mistaken for a dead one by the caller's liveness rule.
    const bool deaf = t_ >= alive_t_ + kKeepIdleMs && t_ >= last_keep_ + kKeepIdleMs;
    if ((keep_now_ || silent || probing || deaf) && keeps_out_ < kKeepsUnanswered) {
        keep_now_ = false;
        const std::uint64_t c = next_counter();
        if (c == 0) return;
        Bytes d = keep(conn_, c, keys_.up);
        if (d.empty()) return;
        out_.push_back(std::move(d));
        last_sent_ = t_;
        last_keep_ = t_;
        keeps_out_++;
    }
}

// ---- member messages ----

std::uint64_t RelayClient::next_counter() {
    if (counter_ + 1 > opt_.counter_limit || counter_ + 1 >= kMaxCounter) {
        reconnect_pending_ = true;  // a new connection restarts the counters at 1
        return 0;
    }
    return ++counter_;
}

bool RelayClient::queue_member(Bytes d, bool respect_cap) {
    if (d.empty()) return false;
    if (respect_cap && out_.size() >= kMaxOutbox) return false;
    out_.push_back(std::move(d));
    member_pending_ = true;
    return true;
}

bool RelayClient::send(std::uint8_t to, const Bytes& body) {
    if (state_ != State::Connected || leaving_ || reconnect_pending_) return false;
    if (body.size() > kMaxBody) return false;
    if (slot_ == 0 ? to == 0 : to != 0) return false;  // a guest sends to the host only; the host to a guest or to all
    if (out_.size() >= kMaxOutbox) return false;
    const std::uint64_t c = next_counter();
    if (c == 0) return false;
    return queue_member(data(conn_, c, to, body, keys_.up), true);
}

bool RelayClient::kick(std::uint8_t slot) {
    if (state_ != State::Connected || leaving_ || reconnect_pending_ || slot_ != 0 || slot == 0) return false;
    if (out_.size() >= kMaxOutbox) return false;
    const std::uint64_t c = next_counter();
    if (c == 0) return false;
    if (!queue_member(skyonline::kick(conn_, c, slot, keys_.up), true)) return false;
    // A host that crashes right after a KICK must still keep that guest out: the hash goes on the list now.
    const auto it = peers_.find(slot);
    if (it != peers_.end()) push_kicked(it->second);
    return true;
}

bool RelayClient::transfer() {
    if (state_ != State::Connected || leaving_ || reconnect_pending_ || slot_ != 0) return false;
    if (out_.size() >= kMaxOutbox) return false;
    const std::uint64_t c = next_counter();
    if (c == 0) return false;
    return queue_member(skyonline::transfer(conn_, c, keys_.up), true);
}

bool RelayClient::leave() {
    if (state_ == State::Idle || (state_ == State::Connected && leaving_)) return false;
    if (state_ != State::Connected || reconnect_pending_) {
        // Not connected (handshake, resume schedule): nothing to say to the relay, the session just ends.
        finish(relay_event::Gone{kReasonLeft});
        return true;
    }
    const std::uint64_t c = next_counter();
    if (c == 0) {
        finish(relay_event::Gone{kReasonLeft});
        return true;
    }
    queue_member(skyonline::leave(conn_, c, keys_.up), false);
    leaving_ = true;
    leave_timer_ = false;
    rebind_ = Rebind::None;
    return true;
}

// ---- reconnect ----

bool RelayClient::reconnect(std::uint64_t now_ms) {
    tick(now_ms);
    if (state_ != State::Connected || leaving_) return false;
    begin_resume(true);  // ResumeFailed at once when there is no usable credential
    return true;
}

// ---- rebind ----

bool RelayClient::rebind(std::uint64_t now_ms) {
    tick(now_ms);
    if (state_ != State::Connected || leaving_ || reconnect_pending_) return false;
    rebind_ = Rebind::AwaitCookie;
    rebind_tries_ = 0;
    rebind_due_ = t_;
    return true;
}

void RelayClient::send_rebind(const Id16& cookie) {
    const std::uint64_t c = next_counter();
    Bytes d = c ? skyonline::rebind(conn_, c, cookie, keys_.up) : Bytes();
    if (d.empty() || !queue_member(std::move(d), false)) {
        rebind_failed();
        return;
    }
    rebind_ = Rebind::AwaitRebound;
    rebind_due_ = t_ + kRebindWaitMs;
}

void RelayClient::rebind_failed() {
    rebind_ = Rebind::None;
    push_event(relay_event::RebindFailed{});
}

}  // namespace skyonline
