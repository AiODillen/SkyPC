// The signed HTTP API client of the online client (docs/superpowers/specs/online-wire.md section 2 and 7): signed requests,
// clock correction, backoff, registration with proof of work, and one typed call per route. It does network work through an
// injectable Transport (default: http::send, system curl / WinHTTP) and takes its time and randomness from Clock and Rng, so
// tests drive it without a network or a real sleep.
//
// Threading: one Api is used by ONE thread at a time (the service thread; nothing here is thread safe) and every call BLOCKS
// that thread (up to the request's timeout, the proof of work, and any wait). Never call it from the game thread. `cancel`
// (set_cancel) is read, never written: when it becomes true a request in flight is abandoned, a wait ends, a proof of work stops,
// and the call returns error "cancelled". The service MUST always call set_cancel (with its stop flag) before the first call:
// without it nothing can interrupt a 36 s poll, a retry wait or a proof of work, and stop() would hang for that long.
//
// Result codes (Result::error_code) beyond the server's own `error` values of section 2.3 ("invalid", "unauthorized", "clock",
// "pow", "not_found", "rate_limited", "too_soon", "unavailable", "upgrade_required", ...):
//   "network"        no answer at all (unreachable, too slow, too long, not an allowed address)
//   "cancelled"      the cancel flag was set
//   "bad_response"   an answer that is not what the route returns (wrong status, wrong or missing fields, oversize); `message`
//                    says which field, never the document
//   "http_<status>"  an error status without a JSON `error` (404/405 have an empty body)
//   "invalid_args"   an argument was refused locally (nothing was sent): a tag, id, region, reason or build
//   "bad_config"     the base URL / audience are unusable
//   "pow_too_hard"   the challenge asks for more than 28 bits (kMaxPowDifficulty): not attempted
//   "pow_exhausted"  no proof within the attempt bound
//   "rng"            the random source repeated a nonce (a signed request is never sent twice with one nonce)
// Never logs; never puts keys or signatures in a Result.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "http.hpp"
#include "skyonline/crypto.hpp"
#include "skyonline/env.hpp"
#include "skyonline/identity.hpp"
#include "skyonline/json.hpp"
#include "skyonline/wire.hpp"

namespace skyonline {

constexpr int kMaxPowDifficulty = 28;
constexpr std::uint64_t kDefaultPowAttempts = std::uint64_t(1) << 33;  // about 32x the expected work at 28 bits
// Caps of the answers (a longer array is a bad_response).
constexpr std::size_t kMaxFriends = 256, kMaxRequestTags = 512, kMaxListings = 64, kMaxEvents = 100, kMaxListingTags = 3;
constexpr std::size_t kMaxApiBody = 256 * 1024;  // http::Request::max_body of every call
constexpr int kMaxRetryAfterS = 300;  // Result::retry_after_s and every wait derived from a Retry-After are at most this
constexpr std::int64_t kMaxClockOffsetMs = std::int64_t(365) * 86400 * 1000;  // |clock offset| <= one year

struct ApiConfig {
    std::string base_url;      // "https://host[:port]" (http only to this machine); no path, query or trailing slash
    std::string audience;      // the server's public host name, as the server signs it (wire doc 2.2)
    std::string build_header;  // X-Skypc-Build for the finder routes: "<number>" or "<number>-<hex>"; "" sends none
    std::string agent = "SkyPC";
    std::filesystem::path scratch;  // a private folder (http::Request::scratch): needed to hand curl a request body
    std::uint64_t pow_max_attempts = kDefaultPowAttempts;
    // How often a call itself retries after 429/503 (section 7 backoff). 0: it returns the answer (with retry_after_s) and the
    // caller's loop waits next_delay_ms() itself, which is what the service loop does.
    int throttle_retries = 0;
};

using Transport = std::function<std::optional<http::Response>(const http::Request&)>;

struct None {};

template <class T>
struct Result {
    bool ok = false;
    int status = 0;                // the HTTP status (0: no answer)
    std::string error_code;        // "" when ok
    std::string message;           // the readable text of a 426 (and the detail of a bad_response)
    int retry_after_s = 0;         // Retry-After of the last answer, seconds (0: none)
    std::int64_t server_ms = 0;    // the server's clock from the last answer (X-Server-Time, else the body), 0: unknown
    int min_build = 0;             // 426 only
    T value{};
};

// ---- answers ----

struct Challenge {
    std::int64_t server_ms = 0;
    int difficulty = 0;  // leading zero bits asked for
    std::string mac;     // 64 lowercase hex characters
};
struct Registered {
    std::string tag, name;
    int number = 0;
};
struct Renamed {
    std::string tag;
};
enum class FriendRequestStatus { Pending, Friends };
struct Friend {
    std::string tag;
    std::string status;                       // "offline", "online", "in_town", "in_dungeon" or "joinable"
    std::optional<std::int64_t> last_seen_s;  // null for a friend never seen
    std::optional<int> dungeon;               // with "in_dungeon"
};
struct FriendRequests {
    std::vector<std::string> incoming, outgoing;
};
struct PresenceState {
    enum class Kind { Offline, Online, Town, Dungeon, Joinable };
    Kind kind = Kind::Online;
    int dungeon = 0;  // 0..255, Dungeon only
};
struct Event {
    enum class Type { FriendRequest, FriendAccepted, FriendOnline, JoinRequest, JoinAccepted, JoinDeclined, Invite };
    Type type = Type::FriendRequest;
    std::string tag;     // FriendRequest, FriendAccepted, FriendOnline, JoinRequest, JoinAccepted (the host's), Invite
    std::string id;      // JoinRequest, JoinAccepted, JoinDeclined: the pending join id (32 hex; JoinAccepted: "" if absent)
    std::string room;    // Invite: 32 hex
    Id16 ticket{};       // JoinAccepted
    Key32 host_key_hash{};  // JoinAccepted: SHA-256 of the host's key as the server verified it (wire doc 2.7); never logged
    Key32 key_hash{};       // JoinRequest: the same hash of the asker's key (names the PEER that may follow); never logged
};
struct Listing {
    std::string id;  // 32 hex
    int preset = 0, place = 0, slots = 0, free = 0;
    std::vector<int> tags;
    std::string build, rom;
    bool friends_only = false, friend_ = false;
    std::int64_t age_s = 0;
    std::optional<std::string> tag;  // only with show_tag
};
struct ListingSpec {
    int preset = 0;
    std::vector<int> tags;  // up to 3 distinct indices into the server's tag table
    int place = 0, slots = 1;
    std::string build;      // "<number>" or "<number>-<hex>"
    std::string rom;        // "<eu|us|jp>-<SHA-1 hex of the .nds>"
    bool show_tag = false, friends_only = false;
};
struct Published {
    std::string id;
    std::int64_t expires_s = 0;
    std::optional<std::int64_t> muted_until_ms;  // the player's own key is muted from public listings (server clock)
};
struct Heartbeat {
    int free = 0;
};
struct PendingJoin {
    std::string pending_id;  // 32 hex
};
struct RoomTicket {
    std::string room;  // 32 hex
    Id16 ticket{};
    int slot = 0;
};
// Who an invitation went to (wire doc 2.7): the tag AS THE SERVER HAS IT (tags resolve by look-alike spelling and pins are
// kept per exact string, so this and never the typed one names the invitee) and the key hash. The hash is never logged.
struct Invited {
    std::string tag;
    Key32 key_hash{};
};
// The answer of a new invitation room: the host's own ticket plus the invitee.
struct InviteRoomTicket {
    std::string room;  // 32 hex
    Id16 ticket{};
    int slot = 0;
    Invited invitee;
};
// The answer of an accepted invitation: a guest's ticket plus the host's key hash (wire doc 2.7), which the guest compares with
// the key the relay announces for slot 0 (RelayLink::join's expected_host_hash). Never logged.
struct GuestRoomTicket {
    std::string room;  // 32 hex
    Id16 ticket{};
    int slot = 0;
    Key32 host_key_hash{};
};

// Pure parsers of the answers (strict: a missing field, a field of another type, an out-of-range value or an array beyond its cap
// is nullopt, `why` says which). Exposed for the tests.
namespace parse {
std::optional<Challenge> challenge(const json::Value& v, std::string* why = nullptr);
std::optional<Registered> registered(const json::Value& v, std::string* why = nullptr);
std::optional<Renamed> renamed(const json::Value& v, std::string* why = nullptr);
std::optional<FriendRequestStatus> friend_request(const json::Value& v, std::string* why = nullptr);
std::optional<std::int64_t> cleared(const json::Value& v, std::string* why = nullptr);
bool ok_true(const json::Value& v, std::string* why = nullptr);
std::optional<std::vector<Friend>> friends(const json::Value& v, std::string* why = nullptr);
std::optional<FriendRequests> friend_requests(const json::Value& v, std::string* why = nullptr);
// Unknown event types are skipped (the protocol adds new ones); a known type with a missing or malformed field is a failure.
std::optional<std::vector<Event>> events(const json::Value& v, std::string* why = nullptr);
std::optional<std::vector<Listing>> listings(const json::Value& v, std::string* why = nullptr);
std::optional<Published> published(const json::Value& v, std::string* why = nullptr);
std::optional<Heartbeat> heartbeat(const json::Value& v, std::string* why = nullptr);
std::optional<PendingJoin> pending_join(const json::Value& v, std::string* why = nullptr);
std::optional<RoomTicket> room_ticket(const json::Value& v, std::string* why = nullptr);
// invite: {"ok":true} plus a valid `tag` and a strict `key_hash`. Every key hash here is exactly 64 lowercase hex digits and
// not all zero.
std::optional<Invited> invited(const json::Value& v, std::string* why = nullptr);
// rooms {invite_tag}: room_ticket plus the same `tag` and `key_hash` (missing is a failure)
std::optional<InviteRoomTicket> invite_room_ticket(const json::Value& v, std::string* why = nullptr);
// invite/accept: room_ticket plus a strict `host_key_hash` (missing is a failure)
std::optional<GuestRoomTicket> guest_room_ticket(const json::Value& v, std::string* why = nullptr);
}  // namespace parse

// 32 lowercase-or-uppercase hex characters (an id the server issued); false for anything else, so that an id never carries a
// path separator or a query into a request line.
bool valid_hex_id(const std::string& s);
// Hex of bytes, lowercase.
std::string to_hex(const std::uint8_t* p, std::size_t n);

// The proof of work of section 2.4: the first `pow` in [0, max_attempts) with SHA-256(mac || pub || u64be(pow)) starting with
// `difficulty` zero bits (the first is also the one the server's own solver finds). Runs on the calling thread, re-uses one hash
// state (no allocation per attempt), looks at `cancel` every few thousand attempts. nullopt: cancelled or out of attempts
// (`cancelled` says which).
std::optional<std::uint64_t> solve_pow(const Key32& mac, const Key32& pub, int difficulty, const std::atomic<bool>* cancel,
                                       std::uint64_t max_attempts, bool* cancelled = nullptr);
bool pow_ok(const Key32& mac, const Key32& pub, std::uint64_t pow, int difficulty);

class Api {
public:
    // `identity` must outlive the Api. An empty `transport` means http::send (with the cancel flag). `clock` and `rng` default to
    // the real ones and must outlive the Api.
    Api(ApiConfig config, const Identity& identity, Transport transport = {}, Clock* clock = nullptr, Rng* rng = nullptr);
    Api(const Api&) = delete;  // (the default transport refers to this object)
    Api& operator=(const Api&) = delete;

    void set_cancel(const std::atomic<bool>* cancel) { cancel_ = cancel; }
    // Called once at the start of every wait the Api makes inside a call (the warm-up wait after a server start, section 2.2; a
    // 429/503 retry when throttle_retries > 0), with the whole wait in ms, on the calling thread. The service uses it to close
    // its backoff gate for the other thread too. Must not call back into this Api.
    void set_wait_observer(std::function<void(std::uint64_t ms)> observer) { on_wait_ = std::move(observer); }
    // Server time minus local time, ms, learned from the last `401 clock` (0 until then). The service may persist or reset it.
    // Never more than a year either way (kMaxClockOffsetMs): a bigger value (a hostile answer, a damaged file) is clamped.
    std::int64_t clock_offset_ms() const { return offset_ms_; }
    void set_clock_offset_ms(std::int64_t v) { offset_ms_ = std::clamp<std::int64_t>(v, -kMaxClockOffsetMs, kMaxClockOffsetMs); }

    // Section 7: the wait before attempt `attempt` (0, 1, 2, ...) after a failure: 1 s doubling to 30 s (60 s when `throttled`:
    // 429/503), +-25 % jitter from the Rng; a Retry-After (`retry_after_s` > 0) replaces it (at least 1 s, at most 300 s, no
    // jitter). 0 for `retry_after_s` means none.
    std::uint64_t next_delay_ms(int attempt, bool throttled, int retry_after_s = 0);

    // ---- registration and the account ----
    Result<Challenge> challenge();  // GET /v1/register/challenge (unsigned)
    // Challenge, proof of work, POST /v1/register. `region` is "eu", "us" or "jp". The caller stores the tag (Identity::set_tag).
    Result<Registered> register_account(const std::string& name, const std::string& region);
    Result<Renamed> rename(const std::string& name, const std::string& region);
    Result<None> delete_me();

    // ---- friends ----
    Result<FriendRequestStatus> friend_request(const std::string& tag);
    Result<None> friend_accept(const std::string& tag);
    Result<None> friend_remove(const std::string& tag);
    Result<None> friend_block(const std::string& tag);
    Result<None> friend_unblock(const std::string& tag);
    Result<std::int64_t> friend_clear_requests();  // the number cleared
    Result<None> friend_hide(const std::string& tag, bool hidden);
    Result<std::vector<Friend>> friends();
    Result<FriendRequests> friend_requests();

    // ---- presence and events ----
    Result<None> presence(const PresenceState& status, bool hidden);
    // One long poll: `wait_s` is clamped to 1..25; the HTTP timeout is wait_s + 15 s (at least 36 s).
    Result<std::vector<Event>> events(int wait_s);

    // ---- party finder (every one of these also sends X-Skypc-Build) ----
    // `build` "" and `place` < 0 mean no filter.
    Result<std::vector<Listing>> listings(const std::string& build, int place);
    Result<Published> publish_listing(const ListingSpec& spec);
    Result<None> delete_listing(const std::string& id);
    Result<Heartbeat> heartbeat_listing(const std::string& id);
    Result<PendingJoin> join_listing(const std::string& id);
    Result<None> answer_join(const std::string& pending_id, bool accept);
    Result<RoomTicket> create_room_for_listing(const std::string& listing_id);
    Result<InviteRoomTicket> create_room_for_invite(const std::string& tag);
    Result<Invited> invite(const std::string& room, const std::string& tag);
    Result<GuestRoomTicket> accept_invite(const std::string& room);

    // ---- reports (reason: 1 harassment, 2 cheating, 3 inappropriate name, 4 spam, 5 other) ----
    Result<None> report_tag(const std::string& tag, int reason);
    Result<None> report_listing(const std::string& listing_id, int reason);

private:
    struct Call {
        std::string method, path_and_query, body;
        bool signed_ = true, finder = false;
        int timeout_s = 30;
        std::vector<int> ok_status;  // the statuses that are a success
        std::string refused;         // non-empty: an argument was refused locally (nothing is sent)
    };
    struct Raw;   // what the wire gave back for one logical call
    Raw exchange(const Call& call);
    // exchange + the status/error mapping; on success with `want_doc` the answer's JSON is in `doc` (a missing or unreadable
    // document is a bad_response). The Result's value is empty: the typed call fills it in.
    Result<None> perform(const Call& call, json::Value& doc, bool want_doc);
    Result<None> tag_ok_true(const char* path, const std::string& tag);  // POST path {tag} -> {"ok":true}
    bool cancelled() const { return cancel_ && cancel_->load(); }
    bool sleep(std::uint64_t ms);  // false if cancelled meanwhile
    bool fresh_nonce(Id16& out);
    bool config_ok() const;
    http::Request build(const Call& call, const Id16& nonce) const;

    ApiConfig cfg_;
    const Identity& id_;
    Transport transport_;
    Clock* clock_;
    Rng* rng_;
    const std::atomic<bool>* cancel_ = nullptr;
    std::int64_t offset_ms_ = 0;
    std::function<void(std::uint64_t)> on_wait_;
    bool default_transport_ = false;   // http::send (needs ApiConfig::scratch)
    std::vector<Id16> recent_nonces_;  // the last 256: a nonce is never used twice
    std::size_t nonce_at_ = 0;
};

}  // namespace skyonline
