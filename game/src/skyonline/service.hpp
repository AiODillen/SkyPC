// The online service (docs/superpowers/specs/online-wire.md sections 2.5-2.7 and 7): the background threads that keep the
// player present on the server, long-poll the events, heartbeat the player's own listing, run every command the Online
// window posts, and hand the UI a snapshot of what is going on. The game thread (and the Online window) only calls
// snapshot() (a cheap copy under a short lock) and post()/set_status()/set_options(); ALL network work, proof of work and
// disk writes run on the service's own threads. Nothing here may block a frame.
//
// Threads. Two, started by start():
//   worker  runs everything but the long poll: presence, friends refresh, listing heartbeat/republish, commands, the events
//           the poll thread hands over, registration (its proof of work can take up to about a minute: the worker is busy,
//           snapshot() and post() are not; the state shows Registering and Command::cancel_register() aborts it at once).
//   events  `GET /v1/events?wait=25` over and over on an Api of its own (an Api is single threaded), re-issued at once after
//           every answer, events or `[]` (wire doc section 7). Started with the first successful presence call.
// The events thread never changes the snapshot itself: it queues the events, the worker applies them.
//
// ONE backoff gate for every request of any kind (the binding acceptance criterion of the Task 5 review). Both threads run
// every Api call through the same BackoffGate: after a failure (no answer, 429, 503, a 5xx, `401 unauthorized`, `401 clock`
// that was not fixed, a bad answer) nothing at all is sent, by either thread, until the gate's delay has passed. The delay is
// Api::next_delay_ms: 1 s doubling to 30 s (60 s for 429/503), +-25 % jitter, a Retry-After replaces it (clamped to 300 s);
// a success resets the count. The gate also holds for the warm-up wait after a server start (`401 clock` with Retry-After:
// the Api waits it out inside the call, through a Clock the service wraps, so that the other thread waits too). A refused
// user command (gate closed) is kept and run when the gate opens; a failed one reports through Snapshot::last_error and is
// NOT retried by itself (the player presses the button again). Each Api learns its own clock offset (`401 clock` without
// Retry-After): the worker's and the events thread's can differ for one request, which is harmless: each corrects itself.
//
// 426 `upgrade_required` from anything: state UpgradeRequired with the server's readable message, the events thread stops,
// and from then on the service sends NOTHING (commands answer with a last_error); this is final until the Service is made again.
//
// Time. `Clock::now_ms()` (wall milliseconds) decides everything that is due; the service never sleeps through Clock::sleep_ms
// itself (only an Api does, while it waits out a warm-up). The threads wait on condition variables in slices of at most 1 s,
// so a clock that is driven by hand (tests) is noticed by wake() or within a slice. A clock that jumps back is detected (a due
// time further away than its interval is pulled in). Randomness (jitter, nonces) comes from the Rng, through a locking wrapper
// (the two threads share it).
//
// Stopping. stop() sets three cancel flags (every Api has one: the service ALWAYS calls Api::set_cancel), wakes both threads
// and joins them: a request in flight, a retry wait, a warm-up wait or a proof of work ends within the transport's polling
// interval (http::send looks at the flag every few tens of ms), so stop() returns well inside 2 s. It does NOT send
// `presence offline` (that would be a request that cannot be cancelled): the entry lives 45 s on the server.
//
// What is never logged (nothing here logs at all): keys, signatures, tickets, request bodies, recovery text. Snapshot carries
// tags, ids, statuses, readable messages and a join request's key hash (not for display); tickets leave only through
// take_grants() (to the relay layer, never to the UI).
//
// Settings: the `net.*` keys of settings.ini (settings.hpp) map onto ServiceOptions and the ApiConfig the factory builds; this
// header does not include settings.hpp (the caller maps them, Task 10: net_audience_of(), valid_net_server()).
//
// Pins. Keys arrive through the relay/E2E layer, not through the HTTP API: that layer calls note_peer_key() when a friend or
// room member's identity key arrives (callers pin only for an actual join or accepted friend). New and Same are fine; Changed
// puts the tag into Snapshot::pin_changed and pin_blocked(tag) is true until the player accepts (Command::accept_pin_change),
// the room layer refuses that tag's joins meanwhile. Pins::was_reset()/last_error() are in the snapshot. Pins stay when the
// account is deleted (they are other people's public keys).
//
// Join policy (net.join_policy): friends = the listing is published friends-only (the service forces ListingSpec::friends_only)
// and auto-accept answers only requests from the friends list; anyone = public listing, auto-accept answers every request;
// ask = public listing and every request is shown, auto-accept is ignored. Accepting needs the host's room: the service makes
// it (POST /v1/rooms) before the first accept for a listing and queues the host's own ticket as a RoomGrant.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "skyonline/api.hpp"
#include "skyonline/env.hpp"
#include "skyonline/identity.hpp"

namespace skyonline {

using Presence = PresenceState;  // Online, Town, Dungeon(n), Joinable, Offline

enum class JoinPolicy { Friends, Anyone, Ask };

// Live options (set_options may change them any time; a change of appear_offline sends a presence at once).
struct ServiceOptions {
    bool auto_accept = false;
    bool appear_offline = false;  // presence is sent hidden: everybody sees the player as offline
    JoinPolicy join_policy = JoinPolicy::Friends;
    std::string region = "eu";  // from the ROM: "eu", "us" or "jp" (registration)
};

enum class ServiceState {
    Off,            // not started
    Connecting,     // started, no answer yet
    NeedsAccount,   // no account: post Command::registration(name)
    Registering,    // the proof of work / the registration call is running
    Warmup,         // the server is just starting: waiting out its warm-up
    Online,
    Offline,        // an error: Snapshot::message says which, retry_at_ms when the next try is
    UpgradeRequired // 426: Snapshot::message is the server's text; final
};

struct JoinRequestEntry {
    std::string id;   // pending join id (32 hex)
    std::string tag;  // who asks
    Key32 key_hash{};  // SHA-256 of the asker's key as the server verified it (wire doc 2.7); not for display, never logged
};
struct InviteEntry {
    std::string room;  // 32 hex
    std::string tag;   // who invites
};
struct OutgoingJoin {
    enum class State { Waiting, Declined };
    std::string pending_id;
    State state = State::Waiting;
};
struct PinChange {
    std::string tag;
    std::string old_fingerprint, new_fingerprint;  // Pins::fingerprint, for the warning
    std::array<std::uint8_t, 32> new_key{};
    // False: only the hash of the new key is known (the server named it for a join): accepting keeps that hash with the
    // pins (Pins::accept_hash), and only the key that has it is pinned afterwards.
    bool key_known = true;
    std::array<std::uint8_t, 32> new_hash{};  // key_known false
};

// What the UI reads. Copyable; a plain value.
struct Snapshot {
    ServiceState state = ServiceState::Off;
    std::string message;           // the reason of Offline, the text of UpgradeRequired, a hint of NeedsAccount ("")
    std::uint64_t retry_at_ms = 0; // Clock time of the next try after an error (0: none pending)
    std::string own_tag;           // "" without an account
    std::vector<Friend> friends;
    std::vector<std::string> incoming_requests, outgoing_requests;  // friend request tags
    std::vector<Listing> listings;  // the last result of refresh_listings
    bool listings_loaded = false;
    std::vector<JoinRequestEntry> join_requests;  // asks to join the player's listing, waiting for an answer
    std::vector<InviteEntry> invites;
    std::vector<OutgoingJoin> outgoing_joins;      // the player's own asks to join, at most 8
    std::string own_listing_id;                    // "" without a listing of the player's own
    int own_listing_free = -1;                     // free slots from the last heartbeat (-1: unknown)
    int own_listing_slots = -1;                    // the places it was opened with (-1: none open)
    std::optional<std::int64_t> muted_until_ms;    // the player's public listings are muted until then (server clock)
    std::string last_error;                        // readable, "" if the last command worked
    std::vector<PinChange> pin_changed;            // tags whose identity key changed and wait for the player
    bool account_rejected = false;                 // the server answered `unauthorized` (it forgot the key, or banned it) and nothing worked since:
                                                   // the player can only forget_account (delete_account needs the server)
    bool pins_reset = false;                       // the pins file was bad and has been started again
    std::string pins_error;                        // Pins::last_error()
    std::uint64_t revision = 0;                    // grows with every change: the UI redraws when it differs
};

// A ticket for the relay (Task 7/9): the host's own (after the room was made), a guest's (join_accepted) or an invite's.
// Never put in a Snapshot, never logged. Grants older than 30 s are dropped (when another is queued and in take_grants()), and
// they are all dropped by stop(), start() and account deletion.
struct RoomGrant {
    enum class Kind { Host, Guest, Invite };
    Kind kind = Kind::Host;
    std::string room;  // 32 hex; empty for Guest (join_accepted carries only the ticket)
    Id16 ticket{};
    int slot = -1;     // -1: unknown (Guest)
    // Guest and Invite: the host's tag, what RelayLink::join pins its key to.
    std::string host_tag{};
    // Guest and Invite: the host's key hash as the server told it (wire doc 2.7), passed on as RelayLink::join's
    // expected_host_hash (the relay is not trusted for the host's identity). Empty for Host (the host knows its own key). Never
    // logged.
    std::optional<Key32> host_key_hash{};
    std::uint64_t issued_ms = 0;  // Clock time the service got it; a ticket is valid 30 s (wire doc 2.7)
};

struct Command {
    enum class Type {
        Register, CancelRegister, DeleteAccount, ForgetAccount,
        FriendRequest, FriendAccept, FriendRemove, FriendBlock, FriendUnblock, FriendHide, ClearRequests, RefreshFriends,
        PublishListing, RemoveListing, RefreshListings, JoinListing, AnswerJoin, AcceptInvite, Invite,
        ReportTag, ReportListing,
        AcceptPinChange, HostRoomClosed, RenewHostTicket,
    };
    Type type = Type::RefreshFriends;
    std::string text, text2;  // name / tag / id / room (text), build filter (RefreshListings) / asker's tag (AnswerJoin) (text2)
    bool flag = false;        // accept (AnswerJoin), hidden (FriendHide)
    Key32 key_hash{};         // AnswerJoin: the asker's key hash (text2 and this are filled in by the service)
    int number = 0;           // report reason, place filter of RefreshListings (-1 none)
    ListingSpec spec;         // PublishListing

    static Command registration(std::string name) { return make(Type::Register, std::move(name)); }
    // Aborts a running registration (its proof of work) at once; ignored when none runs.
    static Command cancel_register() { return make(Type::CancelRegister); }
    static Command delete_account() { return make(Type::DeleteAccount); }
    // Forgets the account on THIS computer only (key and tag files removed, state NeedsAccount; no request is sent): for a server
    // that no longer knows the key (Snapshot::account_rejected), where delete_account cannot succeed. Key pins of other players stay.
    static Command forget_account() { return make(Type::ForgetAccount); }
    static Command friend_request(std::string tag) { return make(Type::FriendRequest, std::move(tag)); }
    static Command friend_accept(std::string tag) { return make(Type::FriendAccept, std::move(tag)); }
    static Command friend_remove(std::string tag) { return make(Type::FriendRemove, std::move(tag)); }
    static Command friend_block(std::string tag) { return make(Type::FriendBlock, std::move(tag)); }
    static Command friend_unblock(std::string tag) { return make(Type::FriendUnblock, std::move(tag)); }
    static Command hide(std::string tag, bool hidden) {
        Command c = make(Type::FriendHide, std::move(tag));
        c.flag = hidden;
        return c;
    }
    static Command clear_requests() { return make(Type::ClearRequests); }
    static Command refresh_friends() { return make(Type::RefreshFriends); }
    static Command publish_listing(ListingSpec spec) {
        Command c = make(Type::PublishListing);
        c.spec = std::move(spec);
        return c;
    }
    static Command remove_listing() { return make(Type::RemoveListing); }
    static Command refresh_listings(std::string build = "", int place = -1) {
        Command c = make(Type::RefreshListings);
        c.text2 = std::move(build);
        c.number = place;
        return c;
    }
    static Command join_listing(std::string id) { return make(Type::JoinListing, std::move(id)); }
    static Command answer_join(std::string pending_id, bool accept) {
        Command c = make(Type::AnswerJoin, std::move(pending_id));
        c.flag = accept;
        return c;
    }
    static Command accept_invite(std::string room) { return make(Type::AcceptInvite, std::move(room)); }
    // Makes a room for `tag` and invites them (the host's own ticket arrives through take_grants()).
    static Command invite(std::string tag) { return make(Type::Invite, std::move(tag)); }
    static Command report_tag(std::string tag, int reason) {
        Command c = make(Type::ReportTag, std::move(tag));
        c.number = reason;
        return c;
    }
    static Command report_listing(std::string id, int reason) {
        Command c = make(Type::ReportListing, std::move(id));
        c.number = reason;
        return c;
    }
    static Command accept_pin_change(std::string tag) { return make(Type::AcceptPinChange, std::move(tag)); }
    // From the relay layer: the hosted room is gone (the next join or invitation makes a new one) ...
    static Command host_room_closed() { return make(Type::HostRoomClosed); }
    // ... or the room lives but the ticket was spent without a connection: a new one through take_grants().
    static Command renew_host_ticket() { return make(Type::RenewHostTicket); }

private:
    static Command make(Type t, std::string text = "") {
        Command c;
        c.type = t;
        c.text = std::move(text);
        return c;
    }
};

// Builds an Api for the service. Called on the worker thread only (also for the events thread's Api, which is then handed to
// it), never concurrently. `cancel` is the flag the service will also give to Api::set_cancel: a test transport that blocks
// must watch it. `clock` and `rng` are the service's wrappers (the Api must use these, not its own).
using ApiFactory = std::function<std::unique_ptr<Api>(const Identity& identity, const std::atomic<bool>* cancel, Clock& clock, Rng& rng)>;
// The factory of the real game: an Api with the default transport (http::send).
ApiFactory default_api_factory(ApiConfig config);

struct ServiceDeps {
    ApiFactory make_api;
    std::optional<Identity> identity;  // loaded by the caller (Identity::load_or_create); moved into the service. May hold no tag yet
    std::unique_ptr<Pins> pins;        // the caller's pins file (Pins(dir)); required
    Clock* clock = nullptr;            // default: the system clock
    Rng* rng = nullptr;                // default: the system rng
    ServiceOptions options;
    // Where a new identity is made after delete_account (when `identity` is empty at start, or after it was forgotten); empty:
    // identity->dir().
    std::filesystem::path data_dir;
};

class Service {
public:
    explicit Service(ServiceDeps deps);
    ~Service();  // stop()
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

    // Starts both threads (idempotent). With an account (the identity holds a tag) the service connects at once; without one the
    // state is NeedsAccount until a Register command succeeds.
    void start();
    // Cancels everything in flight and joins the threads (idempotent; the destructor calls it). Returns within about 2 s.
    void stop();

    // ---- from the game / UI thread: all cheap, none blocks ----
    Snapshot snapshot() const;
    void post(Command command);
    // The player's status: sent at once when it changes, then every 30 s. Offline sends "offline" (the entry goes at once).
    void set_status(Presence status);
    void set_options(ServiceOptions options);

    // The identity key of `tag` arrived (relay PEER/KEYX, an accepted friend): checks it against the pin (trust on first use).
    // Callable from any thread; may write the pins file once per new tag (a short fsync). Changed adds the tag to
    // Snapshot::pin_changed. Full/Invalid: refuse that tag (nothing stored).
    Pins::PinResult note_peer_key(const std::string& tag, const std::array<std::uint8_t, 32>& ed_pub);
    // As note_peer_key for a tag whose new key is known by its hash only (the server's host_key_hash differs from the pin):
    // puts the tag into Snapshot::pin_changed. Nothing when no key is pinned or the pinned one has that hash.
    void note_peer_hash(const std::string& tag, const Key32& key_hash);
    // The player is a guest in someone's room (true) or not: meanwhile nobody is taken in (a join request waits, shown)
    // and the commands that would open or enter another room are refused. Any thread.
    void set_guest(bool guest);
    // The player's own story runs where nobody can enter it (story together after the start screen): join requests are
    // only shown, and accepting, inviting and opening a game are refused. Any thread.
    void set_closed(bool closed);
    // Players are in the game this player hosts. A room request that then names ANOTHER room (the server restarted) is not
    // taken: the relay link stays with them, and a new asker is declined. Any thread.
    void set_hosting_players(bool players);
    // The pins of this service, for the relay link (LinkDeps::pins; thread safe). Valid as long as the service.
    Pins* pins();
    // "Now" in the server's scale: the clock plus the offset the Api learned (LinkDeps::server_ms).
    std::int64_t server_now_ms() const;
    // True while `tag` has a changed key the player has not accepted: refuse its room joins.
    bool pin_blocked(const std::string& tag) const;

    // The tag of a guest's key hash, as the server told it: of the join requests this player accepted (by hand or
    // automatically) and of the friends this player invited. "" for any other hash. For LinkDeps::tag_of of a HOST's link (a
    // guest's link gets the host's tag from RelayLink::join). Callable from any thread. Kept in memory only, at most
    // kMaxPeerNames (the oldest goes first); gone with the account. A new process knows none: after a restart of the game the
    // host's link must name restored guests another way (their pins).
    static constexpr std::size_t kMaxPeerNames = 64;
    std::string tag_of(const Key32& key_hash) const;

    // Takes the tickets queued for the relay layer (host rooms, join_accepted, accepted invites). Each is returned once.
    std::vector<RoomGrant> take_grants();

    // ---- for tests ----
    // Wakes both threads so that a clock driven by hand is looked at now. (A real clock never needs it.)
    void wake();
    // Wakes both threads and returns when both are quiet again after looking at the clock: the worker finished a pass that began
    // after this call and is waiting for work (or sits in the gate after looking at it again, or, with `worker_blocked_ok`, is
    // inside a request the caller knows is held), and the events thread is parked in the gate after looking at it again or sits
    // inside its long poll (or does not run). Nothing that was due is left undone, nothing is in flight but a held request.
    // False after `limit` (a thread that does not settle). A condition variable, no sleeping.
    // `events_parked`: the events thread must be parked in the gate (not merely inside a request): for the checks that nothing
    // was sent although it is due.
    bool settle(bool worker_blocked_ok = false, bool events_parked = false, std::chrono::milliseconds limit = std::chrono::seconds(10));

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace skyonline
