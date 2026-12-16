// The carrier of online play (docs/superpowers/specs/online-wire.md sections 3 to 6): a UDP socket, the relay session
// (relay_client.hpp) and the end-to-end layer (e2e.hpp) joined into a `netplay::Session::Carrier`. A host sees its guests as
// peers 1-3 (their relay slots), a guest sees the host as peer 0; every datagram a Session hands to the carrier leaves as one
// sealed APP body inside one relay DATA datagram.
//
//     auto link = RelayLink::host(deps, ticket);            // or join(deps, ticket, "Host#1234"), resume_host/resume_join
//     auto session = netplay::Session::host(link->carrier(), game, start, seconds, error, idle, guests);
//     per frame: link->pump(); for (auto& e : link->take_events()) ...   // PinChanged, Reconnecting, NeedRejoin, ...
//
// THREADS. The link has NO thread of its own and is NOT thread safe: the game thread owns it, and the carrier (which holds a
// raw pointer to the link) must not outlive it nor be used from two threads. `pump` never blocks: it reads at most
// kMaxReadPerPump (32) datagrams from a non-blocking socket, handles the events they produce, sends what is due (at most
// RelayClient::kMaxOutbox = 512 datagrams per flush, each a non-blocking sendto that is dropped when the socket is full: the
// netplay link above resends) and writes at most one small file per rekey or per 1024 packets (the file writes DO fsync: they
// are the one thing here that can take a few milliseconds on a slow disk; Task 11 may move them to the service thread).
// `pump` runs once per frame and from `receive` whenever its inbox is empty.
//
// TIME. One scale for everything: SERVER milliseconds (the corrected clock of the API client: a credential's expiry is in it).
// `deps.server_ms()` returns the current server-scale time; `pump()` without an argument asks it, `pump(now_ms)` takes the
// value from the caller (tests, a frame loop that has it already). The link never reads the wall clock itself.
//
// NETWORK. IPv4 only for now. The relay's `host:port` is resolved ONCE, when the link is made (a failure is a clean Failed state,
// never a hang); resolving on the calling thread can block for seconds, so the caller (Task 11) resolves off-thread and passes
// `relay_endpoint`. Datagrams are accepted from the relay's address and port only; nothing is ever sent anywhere else.
// Windows (Winsock) code is written but was NOT compiled or run here (no Windows toolchain on this box).
//
// WHAT THE LINK DECIDES (each has a test in tests/test_online_link.cpp):
//   * a guest sends KEYX once the host's PEER is known (and again every 1.5 s until a SESS is taken, and whenever the host's PEER
//     joins again), and is Ready only after a SESS that is strictly newer than any it held (also after a restart from a blob);
//   * a host answers KEYX with SESS for ALL registered guests (the asking guest's and take_other_sess()), persists its blob before
//     the SESS leave, and rekeys WITHOUT a guest that left, was kicked, idle or replaced, and after its own (re)connect;
//   * KEYX is rate limited per slot (3 in a burst, one more per second): a replayed KEYX cannot burn epochs;
//   * the counter mark is written (atomic file, checksum) BEFORE sealing the packet that needs it;
//   * a member is pinned (Pins::check) only when its KEYX/SESS was accepted; a pin that does not match, a full pin file or a tag
//     that is not storable gives a PinChanged/PinRefused event and NO SESS for that member; tags shown to the player come from
//     `deps.tag_of` (the key hash -> tag table you give), never from the network;
//   * PEER messages are checked for consistency (a slot used twice, our own slot or key announced for another one, a slot
//     outside 0..3): the offender gets no SESS and an Inconsistent event;
//   * liveness: a member that sends but hears nothing sealed for 15 s asks RelayClient::reconnect (the resume schedule runs).
//
// FILES in `deps.dir`: online_e2e_<room>.bin (the E2E blob of e2e.hpp, written with write_atomic, user only) and
// online_relay_<room>.bin (the newest resume credential, its roster and the kicked list: what a restarted game needs for
// resume_host/resume_join). Both are deleted when the visit ends for good (leave(), kicked, room closed, NeedRejoin,
// ResumeFailed; kept on a GONE idle or replaced, which a resume could still take up) and are left alone by
// the destructor (a crash looks the same). A file that fails its checksum starts a new visit.
#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netplay_session.hpp"
#include "skyonline/crypto.hpp"
#include "skyonline/e2e.hpp"
#include "skyonline/env.hpp"
#include "skyonline/identity.hpp"
#include "skyonline/relay_client.hpp"
#include "skyonline/wire.hpp"

namespace skyonline {

// ---- sockets (injectable) ----

// An IPv4 address and port, host byte order.
struct Endpoint {
    std::uint32_t ip = 0;
    std::uint16_t port = 0;
    bool operator==(const Endpoint& o) const { return ip == o.ip && port == o.port; }
    bool operator!=(const Endpoint& o) const { return !(*this == o); }
};

// A non-blocking UDP socket bound to an ephemeral port. Tests inject an in-memory pair.
class UdpSocket {
public:
    virtual ~UdpSocket() = default;
    // False: not sent (full buffer, error). UDP is lossy: the caller does not retry.
    virtual bool send_to(const Endpoint& to, const std::uint8_t* data, std::size_t n) = 0;
    // > 0: a datagram of that many bytes (at most `cap`); 0: an EMPTY datagram (ignored, the caller keeps reading); < 0
    // (kRecvNothing: none waiting, kRecvError: a hard error): the caller stops reading for now.
    static constexpr int kRecvNothing = -1;
    static constexpr int kRecvError = -2;
    virtual int recv_from(std::uint8_t* buf, std::size_t cap, Endpoint& from) = 0;
    // The local address (ip 0: any) and port the socket is bound to; {0, 0} when unknown. For tests and diagnostics.
    virtual Endpoint local() const { return {}; }
};
using SocketFactory = std::function<std::unique_ptr<UdpSocket>()>;
// "host:port" to an IPv4 endpoint. The system one BLOCKS (getaddrinfo) unless the host is an IPv4 literal.
using Resolver = std::function<bool(const std::string& host_port, Endpoint& out)>;

SocketFactory system_socket_factory();
Resolver system_resolver();
// "a.b.c.d:port" only (no name lookup, no blocking); false for anything else. The system resolver tries this first.
bool parse_endpoint_literal(const std::string& host_port, Endpoint& out);

// ---- the link ----

struct LinkDeps {
    Ed25519Keys identity;                  // the player's key (the link keeps a copy and wipes it)
    Pins* pins = nullptr;                  // required; used from the game thread only; must outlive the link
    // Key hash -> tag, from what the service knows (a host: Service::tag_of; a guest's host is named by join's host_tag). ""
    // or a tag that is not storable (valid_tag) means unknown: that member gets no SESS (it is asked again when the member next
    // needs one). The only source of tags the link ever shows.
    std::function<std::string(const Key32&)> tag_of;
    std::string relay;                     // "host:port" (resolved once, unless relay_endpoint is set)
    std::optional<Endpoint> relay_endpoint;
    Resolver resolve;                      // default: system_resolver()
    SocketFactory open_socket;             // default: system_socket_factory()
    std::filesystem::path dir;             // the data folder (must exist)
    std::string room;                      // the room's id: [A-Za-z0-9_-]{1,64}, names the files
    std::function<std::int64_t()> server_ms;  // required: the current time in the SERVER's scale (see TIME above)
    Rng* rng = nullptr;                    // default: system_rng()
    // Host: what the carrier's user holds for guest slot `slot` (its netplay seat) belongs to somebody else now and must be
    // dropped: the guest left or was kicked, or another visit (a new X25519 pair) was accepted in the slot. Called from inside
    // pump(), before anything of the new visit can be received. NOT called when a guest merely idled out or was replaced by
    // its own resumed connection: a player who comes back keeps their place.
    std::function<void(std::uint8_t slot)> seat_reset;
};

enum class LinkState {
    Connecting,    // handshake with the relay (HELLO/JOIN/RESUME)
    Keying,        // guest: welcomed, no usable SESS yet
    Ready,         // host: connected; guest: a SESS was taken
    Reconnecting,  // the relay was lost or restarted: the resume schedule runs
    Closed,        // over (left, GONE, kicked, room closed, NeedRejoin ...); see the last Closed/NeedRejoin event
    Failed,        // could not start (bad deps, resolver, socket); error() says why
};

struct LinkEvent {
    enum class Kind {
        Ready,          // guest: the first SESS of this connection was taken. host: connected
        MemberJoined,   // slot, tag
        MemberLeft,     // slot, tag; reason = the PEER event code (2 left, 3 kicked, 4 idle, 5 replaced)
        PinChanged,     // slot, tag: the key of this member is not the one pinned for its tag; no SESS; the player decides
        PinRefused,     // slot, tag: unknown tag, tag not storable, or no room in the pin file; no SESS (text says which)
        PinsReset,      // the pins file was damaged when loaded (every friend is pinned anew): tell the player once
        PinsError,      // a pins file write failed (text = Pins::last_error())
        Inconsistent,   // slot, text: a PEER that contradicts what we know (slot used twice, ...); it gets no SESS
        Reconnecting,   // the relay path was lost or the relay restarts
        Resumed,        // back on the relay after Reconnecting
        Drain,          // the relay stops in `value` seconds; keep playing, it resumes by itself afterwards
        NeedNewTicket,  // the single-use ticket was spent: ask the finder again and make a new link
        NeedRejoin,     // guest: ~10 s without a usable SESS; leave and join again (new ticket, new link)
        ResumeFailed,   // the resume schedule ended: the host makes a new room, a guest asks to be invited again
        Closed,         // reason = GONE reason (2 left, 3 kicked, 4 idle, 5 replaced, 6 closed)
        Unreachable,    // no answer from the relay at all
        PersistFailed,  // the E2E file could not be written; sending and (host) every SESS wait, retried each second (text)
        CannotRekey,    // host: epochs are used up: close the room and make a new one
        Report,         // slot, tag: report(slot) found the member; post Command::report_tag(tag, reason)
    };
    Kind kind = Kind::Ready;
    std::uint8_t slot = 0;
    std::uint8_t reason = 0;
    std::uint32_t value = 0;
    std::string tag;
    std::string text;
    Key32 key_hash{};  // PinChanged, PinRefused: the key the relay announced for this member (never logged)
};

struct MemberInfo {
    std::uint8_t slot = 0;
    Key32 key_hash{};
    std::string tag;     // from deps.tag_of, "" when unknown
    bool keyed = false;  // host: this guest holds the current session; guest: we hold a fresh session (slot 0)
    bool blocked = false;  // no SESS for this member (pin, unknown tag, inconsistent PEER, kicked)
};

struct LinkStats {
    std::uint64_t datagrams_in = 0;       // taken from the relay's address
    std::uint64_t foreign_dropped = 0;    // from any other address
    std::uint64_t oversize_rejected = 0;  // send() calls over kMaxAppPlain
    std::uint64_t app_in = 0, app_out = 0;
    std::uint64_t app_bad = 0;            // APP bodies that did not open
    std::uint64_t keyx_limited = 0;       // KEYX dropped by the rate limit
    std::uint64_t inbox_dropped = 0;
    std::uint64_t sess_resent = 0;
    std::uint64_t e2e_writes = 0;
    std::uint64_t e2e_failures = 0;       // E2E file writes that failed (retried at most once per kPersistRetryMs)
};

class RelayLink {
public:
    static constexpr std::size_t kMaxReadPerPump = 32;   // datagrams read per pump() call
    static constexpr std::size_t kMaxInbox = 1024;       // received messages waiting for the Session
    static constexpr std::size_t kMaxEvents = 256;
    static constexpr std::uint64_t kLivenessMs = 15000;  // sending, but no sealed message heard for this long: reconnect
    static constexpr std::uint64_t kKeyxRetryMs = 1500;
    static constexpr std::uint64_t kHostRecoveryMs = 1500;  // a host without restored state waits for the guests' epochs
    static constexpr std::uint64_t kPersistRetryMs = 1000;
    static constexpr int kLeaveCopies = 3;  // how often a LEAVE's datagram is sent
    static constexpr std::uint64_t kRosterWaitMs = 1500;  // a rekey after resume waits this long for the roster PEERs
    static constexpr std::uint8_t kMaxGuestSlot = 3;
    // The biggest message `send` takes (the biggest DATA body minus the E2E overhead of 29 bytes). netplay::kMaxDatagram is lower.
    static constexpr std::size_t kMaxPayload = kMaxAppPlain;

    // A first connection with a finder ticket. Never null: a link that could not start is in state Failed (error()).
    // The host restores a valid online_e2e_<room>.bin of this room (a second host() call for a live room after NeedNewTicket);
    // a guest always starts a new visit (a fresh X25519 pair for every JOIN).
    static std::unique_ptr<RelayLink> host(LinkDeps deps, const Id16& ticket);
    // THE HOST'S KEY MUST COME FROM SOMEONE OTHER THAN THE RELAY. The relay cannot be authenticated (wire doc section 1) and announces
    // the key hash of slot 0 itself, so a guest that trusted that announcement would give its KEYX (and its pin) to whatever key a
    // hostile relay named. The guest therefore holds the hash it EXPECTS for the host and refuses (PinRefused, no KEYX, no SESS taken)
    // every other key in slot 0. The expectation is, in this order:
    //   1. `expected_host_hash`, which the caller must take from an authenticated answer of the service (HTTPS, signed account), or
    //   2. the hash of the key pinned for `host_tag` (a host this player has met before).
    // If both exist they must agree (else the link is Failed: the key of that tag changed; the player decides through Pins first).
    // If neither exists the link is Failed ("the host's key is not known"): there is no safe first contact. The service gives the
    // hash with every ticket a guest gets (RoomGrant::host_key_hash, from join_accepted and invite/accept, wire doc 2.7). The
    // expectation is fixed for the life of the link: after Pins::accept_change make a new link. (resume_join takes the same
    // parameters; its pin exists once a SESS was accepted.)
    static std::unique_ptr<RelayLink> join(LinkDeps deps, const Id16& ticket, const std::string& host_tag,
                                           const std::optional<Key32>& expected_host_hash = std::nullopt);
    // After a restart of the game: RESUME with the credential of online_relay_<room>.bin and continue the E2E blob. Failed (error():
    // nothing to resume) when the credential file is missing or damaged; a damaged or missing E2E blob starts a new visit (a new
    // X25519 pair, a new KEYX) on the resumed relay slot.
    static std::unique_ptr<RelayLink> resume_host(LinkDeps deps);
    static std::unique_ptr<RelayLink> resume_join(LinkDeps deps, const std::string& host_tag,
                                                  const std::optional<Key32>& expected_host_hash = std::nullopt);
    ~RelayLink();
    RelayLink(const RelayLink&) = delete;
    RelayLink& operator=(const RelayLink&) = delete;

    netplay::Session::Carrier carrier();
    // The carrier's two calls. send: false (nothing sent) when not ready, the peer is unknown, the message is over kMaxPayload
    // or the counter mark cannot be written. receive: the next decrypted message, pumping first when none is waiting.
    bool send(std::uint64_t peer, const Bytes& message);
    bool receive(std::uint64_t& peer, Bytes& message);

    void pump();                       // now = deps.server_ms()
    void pump(std::uint64_t now_ms);   // never blocks (see THREADS)

    LinkState state() const { return state_; }
    const std::string& error() const { return error_; }
    std::uint8_t slot() const { return slot_; }
    bool hosting() const { return host_; }
    std::uint32_t epoch() const;  // the E2E epoch in use (0: none)
    std::vector<MemberInfo> members() const;  // the other members the relay announced
    std::vector<LinkEvent> take_events();
    const LinkStats& stats() const { return stats_; }

    // Host: kick (relay KICK, rekey without the guest, kicked list persisted). False when not the host or unknown slot.
    bool kick(std::uint8_t slot);
    // Queues a Report event for the member's tag (the HTTP call is the service's). False for an unknown slot or no tag.
    bool report(std::uint8_t slot);
    // Host: asks the relay for the room's one-time reserve (512 KiB, once per 30 s) before a big send. False when not the
    // host or not connected.
    bool transfer();
    // Ends the visit: LEAVE, files deleted, state Closed (reason 2) once the relay answers or after 2 s of pumping.
    bool leave();

private:
    struct Member {
        Key32 hash{};
        std::string tag;
        bool keyed = false;
        bool pin_blocked = false;  // pin changed / unknown tag / pin file full
        bool conflict = false;     // an inconsistent PEER (slot used twice, same key twice)
        bool kicked = false;
        bool pin_event = false;    // the pin event was already reported for this member
        std::uint64_t tokens = 3000, tokens_at = 0;  // KEYX bucket, milli-tokens
        std::uint64_t resent_at = 0;
        bool blocked() const { return pin_blocked || conflict || kicked; }
    };
    struct LinkClock;
    class Visitor;

    RelayLink(LinkDeps deps, bool host);
    static std::unique_ptr<RelayLink> make(LinkDeps deps, bool host);
    void init_net();
    void fail(const std::string& why);
    void close(std::uint8_t reason, LinkEvent::Kind kind, bool delete_files);
    void emit(LinkEvent e);
    bool set_host_hash(const std::string& host_tag, const std::optional<Key32>& expected);
    void flush_out();               // sends what the relay client has queued (poll + send_to)
    void leave_now();               // LEAVE queued by the relay client AND sent, before the caller closes
    void send_leave();              // sends what is queued, each datagram kLeaveCopies times

    // the pump
    void step();
    std::size_t handle_events();
    void reconcile();
    void timers();
    bool rsend(std::uint8_t to, const Bytes& body);
    bool rekey_ready() const;

    // relay events
    void on_welcome(std::uint8_t slot, bool resumed);
    void on_peer(std::uint8_t slot, std::uint8_t event, const Key32& hash);
    void on_deliver(std::uint8_t from, const Bytes& body);
    void on_keyx(std::uint8_t from, const Bytes& body);
    void on_sess(const Bytes& body);
    void on_app(std::uint8_t from, const Bytes& body);
    void on_gone(std::uint8_t reason);

    // host
    void rekey_all();
    void reset_seat(std::uint8_t slot);
    void send_sess(std::uint8_t slot, const Bytes& body);
    void hold_sess(std::map<std::uint8_t, Bytes> sess);  // the epoch is persisted first: then they leave (flush_sess)
    void flush_sess();
    void process_pending_keyx();
    bool take_token(Member& m);
    bool registered(std::uint8_t slot) const;

    // guest
    void send_keyx();

    // pins
    bool pin_ok(std::uint8_t slot, Member& m);
    void pin_event(std::uint8_t slot, Member& m, LinkEvent::Kind kind, const std::string& why);
    void note_pins();

    // persistence
    bool persist_e2e();
    void persist_relay();
    void remove_files();
    bool load_host_blob(bool& damaged);
    bool load_guest_blob();
    bool load_relay_file(Credential& cred, std::vector<Key32>& kicked);
    std::string tag_for(const Key32& hash) const;

    LinkDeps d_;
    bool host_;
    LinkState state_ = LinkState::Connecting;
    std::string error_;
    std::uint8_t slot_ = 0;
    std::uint64_t now_ = 0;
    std::unique_ptr<UdpSocket> sock_;
    Endpoint relay_ep_;
    Rng* rng_ = nullptr;
    std::unique_ptr<LinkClock> clock_;
    std::unique_ptr<RelayClient> relay_;
    std::optional<GuestE2E> guest_;
    std::optional<HostE2E> hoste_;
    std::filesystem::path e2e_path_, relay_path_;
    std::string host_tag_;
    Key32 host_hash_{};           // guest: the hash slot 0 must have (authenticated by the caller or by the pin)
    std::map<std::uint8_t, Bytes> held_sess_;  // host: SESS waiting for the E2E file to be written
    bool epoch_unsaved_ = false;  // host: a new epoch was made and the E2E file does not hold it yet (even with no SESS to send)
    bool roster_wait_ = false;    // host: a rekey after resume/restore waits for the roster PEERs of the remembered guests
    std::uint64_t roster_until_ = 0;
    Key32 own_hash_{};

    std::map<std::uint8_t, Member> members_;
    std::map<std::uint8_t, Key32> visits_;  // host: the X25519 key last accepted per slot (kept over PEER idle/replaced)
    std::map<std::uint8_t, Bytes> pending_keyx_;
    std::map<std::uint8_t, Bytes> last_sess_;
    std::deque<std::pair<std::uint64_t, Bytes>> inbox_;
    std::deque<LinkEvent> events_;
    LinkStats stats_;

    bool welcomed_ = false;
    bool ready_reported_ = false;
    bool fresh_sess_ = false;     // guest: a SESS newer than anything restored was taken
    bool rekey_pending_ = false;  // host: rekey_all() at the end of this round of events
    bool keyx_now_ = false;       // guest: send KEYX as soon as the host is known
    bool keyx_started_ = false;
    std::uint64_t keyx_first_ = 0, keyx_next_ = 0;
    bool e2e_restored_ = false;   // the E2E state came from a valid blob
    bool recover_ = false;        // host: no usable state although guests may hold epochs: wait for their epochs after WELCOME
    bool recovering_ = false;
    std::uint64_t recovery_until_ = 0;
    bool resumed_start_ = false;  // made by resume_host / resume_join
    bool persist_failed_ = false;
    std::uint64_t persist_retry_at_ = 0;
    bool have_sent_ = false;
    std::uint64_t last_send_ms_ = 0;
    bool left_ = false;
    bool dirty_ = false;          // something was queued with rsend since the last poll
    bool pins_reset_reported_ = false;
    std::string pins_error_seen_;
};

// Removes what old visits left in the data folder `dir`: the files of a room whose resume credential has expired (with
// `now_server_ms` in the server's scale), and E2E files without a credential and unfinished temporary files that have not
// been touched for ten minutes. Only the names this library writes. Call before any link of this folder is made.
void sweep_link_files(const std::filesystem::path& dir, std::uint64_t now_server_ms);

}  // namespace skyonline
