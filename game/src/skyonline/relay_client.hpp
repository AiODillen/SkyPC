// The relay session of the online client (docs/superpowers/specs/online-wire.md sections 3, 4 and 5): handshake (HELLO, JOIN or
// RESUME, WELCOME), the member counters, the sealed checks on everything the relay sends, KEEP and the unanswered-KEEP
// reconnect, the resume schedule after a relay restart, REBIND. Pure logic: NO sockets, NO clock reads, NO threads. The caller
// (the carrier of Task 8) feeds it datagrams and the time and sends what `poll` returns:
//
//     RelayClient c(identity, &rng);
//     c.connect(ticket, now);                  // or c.resume(credential, kicked, now)
//     loop: for each datagram from the relay's address: c.receive(p, n, now);
//           for (auto& d : c.poll(now)) sendto(relay, d);     // every ~20 ms and after every receive/send
//           while (auto e = c.next_event()) ...;
//
// The carrier filters the source address (only the relay's) before `receive`: this class sees bytes only. Single threaded: the
// owner serialises every call.
//
// TIME. `now_ms` is wall-clock milliseconds in the SERVER's scale (the corrected clock of the API client): it is compared with a
// credential's expiry (bytes 8..16 are in that scale) and nothing else. Every timer (HELLO retries, the 2 s WELCOME wait, KEEP,
// the resume waits) runs on an internal elapsed-time counter that advances by `now - previous now` only when that is positive:
// a clock that steps BACKWARDS counts as no time passed for that call and the timers go on from the new reading (no crash, no
// stall, no timer firing early); a huge forward step makes the due timers fire, but each `poll` advances a state by at most
// one step (one datagram batch), so no burst and no loop.
//
// EVENTS (`next_event`, a bounded queue; the oldest are kept when it is full: see kMaxEvents):
//   Welcome{slot, resumed}   the handshake finished (the PEERs that came early follow); `resumed` after a RESUME: the host
//                            rekeys the end-to-end session then (wire doc section 6)
//   Peer{slot, event, key_hash}   a member joined/left/was kicked/idle/replaced (1..5)
//   Deliver{from_slot, body} an opaque DATA body (the E2E layer of Task 8 reads it)
//   Gone{reason}             the relay ended the session (2 left, 3 kicked, 4 idle, 5 replaced, 6 closed) or, reason 7
//                            (restart), PAUSED it: the resume schedule runs; Welcome{resumed} or ResumeFailed follows
//   Drain{seconds}           the relay will stop in `seconds`; keep playing
//   NeedNewTicket            the JOIN's ticket is spent or refused (WELCOME lost, REFUSED): ask the finder for a new ticket
//                            and call `connect` again (the same JOIN is never sent twice)
//   Unreachable              no COOKIE after the 5 HELLO tries of a first connect
//   CredentialUpdated        a newer or changed resume credential is held (`newest_credential`); the same bytes and roster again are no event
//   Reconnecting             the path was lost (3 unanswered KEEPs, or the counter limit): the resume schedule runs
//   ResumeFailed             the resume schedule ended (8 retries used, credential expired, or no usable credential): the host
//                            makes a new room through the finder, a guest asks to be invited again
//   Rebound / RebindFailed   the outcome of `rebind`
//
// SCHEDULING (`poll`). Each call first applies the time, counts member messages queued by `send` as sent now (the KEEP rule counts
// from the poll that lets a datagram leave), then advances the current state by at most one step: HELLO try k is sent when the
// wait after try k-1 is over (tries at 0, 250, 750, 1750 and 3750 ms, `Unreachable` at 7750 ms: waits 250 ms << k); JOIN or
// RESUME is built when the COOKIE arrives (at `receive`, queued for the next poll), once; a WELCOME not accepted within 2 s ends
// the attempt; a KEEP goes out with the first poll after WELCOME (the relay answers the first member message with the CREDENTIAL, so it is held early), after 10 s without a member message sent, after 10 s without any sealed message heard (a member that only sends otherwise never probes), and an unanswered KEEP is repeated every 10 s whatever
// else is sent; a KEEP counts as unanswered when no sealed message from the relay was accepted for 2 s after it, and the third
// unanswered one starts a reconnect (22 s after WELCOME when the relay never answers: KEEPs at 0, 10, 20 s; the link's `reconnect` is the earlier decision, 15 s without a sealed message while it sends). Any accepted
// sealed message (not only KEEP_ACK) shows the path is alive and resets the count. A reconnect and GONE(7) both run the resume
// schedule: attempt 0 at once, then retries after 0.5, 1, 2, 4, 8, 15, 15, 15 s, each wait measured from the end of the failed
// attempt (REFUSED, no WELCOME in 2 s, or the 5 HELLO tries) and multiplied by 0.75 + 0.5 * u, u in [0, 1) from ONE 2-byte
// draw of the injected Rng (a fresh 32-byte draw per attempt is the ephemeral X25519 secret). The schedule stops when the
// credential's expiry (compared with `now_ms`) has passed, checked while waiting and before each RESUME, and after the 8th
// retry; both give ResumeFailed. A reconnect needs a credential: without one (the relay sends the first with its answer to the
// first member message, so within about 10 s of WELCOME) the loss ends with ResumeFailed at once, without Reconnecting.
// WELCOME arriving first: PEER datagrams (exact length 60, version 1) that arrive between JOIN and WELCOME cannot be checked
// (no keys yet): at most kMaxEarlyPeers = 8 are kept (the first ones), checked with the keys as soon as WELCOME is accepted
// (length, MAC, replay window) and passed on after the Welcome event; nothing else is kept. COOKIE and REFUSED are hints: they
// end nothing of an established session; a REFUSED while a JOIN waits for its WELCOME ends that ATTEMPT (NeedNewTicket, or the
// next resume retry). A first connect never re-sends a JOIN and a COOKIE seen after the JOIN is ignored.
//
// SECRETS. The ticket (wiped as soon as the JOIN is built), the ephemeral X25519 secret (wiped when its handshake ends), the
// session keys, the identity secret copy and a replaced credential are wiped with sodium_memzero; nothing here logs anything.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <variant>
#include <vector>

#include "skyonline/crypto.hpp"
#include "skyonline/env.hpp"
#include "skyonline/wire.hpp"

namespace skyonline {

namespace relay_event {
struct Welcome {
    std::uint8_t slot = 0;
    bool resumed = false;
};
struct Peer {
    std::uint8_t slot = 0;
    std::uint8_t event = 0;
    Key32 key_hash{};
};
struct Deliver {
    std::uint8_t from_slot = 0;
    Bytes body;
};
struct Gone {
    std::uint8_t reason = 0;
};
struct Drain {
    std::uint16_t seconds = 0;
};
struct NeedNewTicket {};
struct Unreachable {};
struct CredentialUpdated {};
struct Reconnecting {};
struct ResumeFailed {};
struct Rebound {};
struct RebindFailed {};
}  // namespace relay_event

using RelayEvent = std::variant<relay_event::Welcome, relay_event::Peer, relay_event::Deliver, relay_event::Gone,
                                relay_event::Drain, relay_event::NeedNewTicket, relay_event::Unreachable,
                                relay_event::CredentialUpdated, relay_event::Reconnecting, relay_event::ResumeFailed,
                                relay_event::Rebound, relay_event::RebindFailed>;

struct RelayClientOptions {
    // The highest member counter that may be used; the next send past it makes the client reconnect (new connection, counters
    // from 1). The default keeps 1024 below 2^40 (section 3.5: "a session that gets near reconnects"). Tests lower it.
    std::uint64_t counter_limit = kMaxCounter - 1024;
};

class RelayClient {
public:
    using Options = RelayClientOptions;

    // Timers (milliseconds), section 3.4, 4 and 7.
    static constexpr std::size_t kHelloTries = 5;          // waits 250 ms << try after each try: 250, 500, 1000, 2000, 4000
    static constexpr std::uint64_t kWelcomeWaitMs = 2000;
    static constexpr std::uint64_t kKeepIdleMs = 10000;    // KEEP after this long without sending a member message
    static constexpr std::uint64_t kKeepAckWaitMs = 2000;  // an unanswered KEEP counts after this long
    static constexpr int kKeepsUnanswered = 3;
    static constexpr std::uint64_t kRebindWaitMs = 2000;
    static constexpr std::uint64_t kLeaveWaitMs = 2000;    // after LEAVE, wait this long for GONE(left), then report it ourselves
    static constexpr std::size_t kResumeRetries = 8;       // waits 0.5, 1, 2, 4, 8, 15, 15, 15 s, each +-25 %
    // Bounds against a hostile relay (memory never grows past these).
    static constexpr std::size_t kMaxEarlyPeers = 8;       // PEER datagrams kept while WELCOME is pending (each 60 bytes)
    static constexpr std::size_t kMaxEvents = 1024;        // queued events; a DELIVER is dropped past it, other events past 2x
    static constexpr std::size_t kMaxOutbox = 512;         // datagrams not yet taken by poll(); send() refuses past it
    static constexpr std::size_t kMaxKicked = 64;          // key hashes kept for the host's RESUME (the newest 8 are sent)

    // `rng` draws the ephemeral keys and the resume jitter; null means the system generator. The identity key signs JOIN and RESUME.
    explicit RelayClient(Ed25519Keys id, Rng* rng = nullptr, Options options = Options());
    ~RelayClient();
    RelayClient(const RelayClient&) = delete;
    RelayClient& operator=(const RelayClient&) = delete;

    // Start a first connection with a single-use finder ticket (HELLO goes out with the next poll). Drops any session in progress
    // (and its events stay readable). A JOIN is built once per call: the ticket is wiped when it is built.
    void connect(const Id16& ticket, std::uint64_t now_ms);
    // Start (or restart) the resume schedule with a credential kept from an earlier session: `kicked` is the host's list of
    // guests it kicked from the room (newest last; a guest passes none). The first attempt is due at once. A credential that is
    // not 48+100 bytes or is already expired gives ResumeFailed at once.
    void resume(const Credential& credential, const std::vector<Key32>& kicked, std::uint64_t now_ms);

    // One datagram from the relay's address (any length, also 0, any content: hostile input never crashes or loops).
    void receive(const std::uint8_t* data, std::size_t n, std::uint64_t now_ms);
    // Time passes; returns the datagrams to send now (handshake retries, KEEP, JOIN/RESUME, queued member messages).
    std::vector<Bytes> poll(std::uint64_t now_ms);

    // Member messages. Each returns false, and sends nothing, when the session is not connected, the arguments are not valid
    // (a guest may only send to slot 0; the host to a guest slot (1..254) or 0xFF; body at most 1157 bytes), the outbox is
    // full or the counter limit is reached (which also starts a reconnect). Counters are taken at the call, in order, and
    // never repeat inside a connection; the datagrams leave with the next poll.
    bool send(std::uint8_t to, const Bytes& body);
    bool kick(std::uint8_t slot);  // host only; slot 0 is refused. The kicked key hash joins the kicked list at once.
    bool transfer();               // host only
    bool leave();                  // ends the session: Gone{2} follows (the relay's GONE(left) or after kLeaveWaitMs)

    // Your address changed (NAT rebinding): the carrier has already switched to the new socket. HELLO goes out from it, and
    // with the COOKIE a REBIND (MAC'd under the old up key, same connection, same keys, next counter). Rebound on the sealed
    // REBOUND; RebindFailed on REFUSED, no COOKIE after the 5 HELLOs or no REBOUND within kRebindWaitMs: the session is
    // left as it was (the KEEP rules reconnect if the old path is dead). False when not connected.
    bool rebind(std::uint64_t now_ms);

    // The caller decides the relay is dead (the link: no sealed message for 15 s while it sends): same as a lost path. The resume
    // schedule starts at once (Reconnecting, then Welcome{resumed} or ResumeFailed), or ResumeFailed at once without a credential.
    // False (nothing done) when not connected or leaving.
    bool reconnect(std::uint64_t now_ms);
    // Milliseconds (internal timer, as of the last call) since a sealed message of the relay was last accepted (WELCOME counts).
    std::uint64_t heard_ago_ms() const { return t_ - alive_t_; }

    std::optional<RelayEvent> next_event();
    // The newest credential (highest expiry, equal counts as newer), empty bytes48 before the first one. Secret: never log.
    Credential newest_credential() const { return cred_; }
    // The host's kicked list (newest last, at most kMaxKicked).
    const std::vector<Key32>& kicked_hashes() const { return kicked_; }

    bool connected() const { return state_ == State::Connected; }
    // Not connected and not trying any more (after Gone, Unreachable, NeedNewTicket, ResumeFailed, leave): connect/resume again.
    bool finished() const { return state_ == State::Idle; }
    std::uint8_t slot() const { return slot_; }
    std::uint64_t counter_used() const { return counter_; }  // the last member counter taken in this connection

private:
    enum class State { Idle, AwaitCookie, AwaitWelcome, Connected, ResumeWait };
    enum class Mode { Join, Resume };

    // The pieces of one handshake attempt.
    struct Attempt {
        Id16 cookie{};
        Id16 ticket{};  // JOIN: the finder's ticket; RESUME: the credential's MAC (not secret, kept for parse_welcome)
        Key32 eph_secret{};
        Key32 eph_pub{};
    };

    void tick(std::uint64_t now_ms);
    void reset_session();  // wipes the keys, drops the connection's state (not the events, not the credential, not the outbox)
    void start_attempt();  // AwaitCookie, the first HELLO due at once
    void on_cookie(const Id16& cookie);
    void attempt_failed(bool no_cookie);
    void schedule_next_resume();
    void begin_resume(bool announce);
    void finish(RelayEvent e);  // Idle, with an event
    void accept_welcome(const Incoming& w);
    void on_sealed(const Incoming& in);
    void connected_step();
    void push_event(RelayEvent e);
    void push_kicked(const Key32& hash);
    std::uint64_t jitter(std::uint64_t base);
    std::uint64_t next_counter();  // 0 when none may be used (a reconnect is then queued)
    bool queue_member(Bytes d, bool respect_cap);
    bool credential_expired() const;
    void send_rebind(const Id16& cookie);
    void rebind_failed();
    void wipe_attempt();

    Ed25519Keys id_;
    Rng* rng_;
    Options opt_;

    State state_ = State::Idle;
    Mode mode_ = Mode::Join;

    // time
    std::uint64_t t_ = 0;      // internal elapsed ms
    std::uint64_t wall_ = 0;   // latest now_ms as given (credential expiry only)
    bool have_wall_ = false;

    // handshake
    Attempt att_;
    std::size_t hello_tries_ = 0;
    std::uint64_t hello_due_ = 0;     // AwaitCookie: next HELLO (or the failure) at this time
    std::uint64_t welcome_due_ = 0;   // AwaitWelcome: give up at this time
    std::vector<Bytes> early_peers_;  // PEER datagrams that came before WELCOME (MAC unchecked: no keys yet)
    Id16 join_ticket_{};
    bool have_join_ticket_ = false;

    // resume schedule
    std::size_t resume_idx_ = 0;      // retries used
    std::uint64_t resume_at_ = 0;     // ResumeWait: next attempt

    // the session
    Id16 conn_{};
    std::uint8_t slot_ = 0;
    Keys keys_;
    ReplayWindow replay_;
    std::uint64_t counter_ = 0;
    std::uint64_t last_sent_ = 0;
    int keeps_out_ = 0;
    std::uint64_t alive_t_ = 0;  // when a sealed message was last accepted
    bool keep_now_ = false;      // a KEEP is due with the next poll (right after WELCOME)
    std::uint64_t last_keep_ = 0;
    bool reconnect_pending_ = false;
    bool leaving_ = false;
    bool leave_timer_ = false;
    std::uint64_t leave_due_ = 0;
    bool member_pending_ = false;  // member datagrams are queued: they count as sent at the next poll
    std::map<std::uint8_t, Key32> peers_;
    Credential cred_;
    std::vector<Key32> kicked_;

    // rebind
    enum class Rebind { None, AwaitCookie, AwaitRebound } rebind_ = Rebind::None;
    std::size_t rebind_tries_ = 0;
    std::uint64_t rebind_due_ = 0;

    std::vector<Bytes> out_;
    std::deque<RelayEvent> events_;
};

}  // namespace skyonline
