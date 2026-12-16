#include "skyonline/api.hpp"

#include <algorithm>
#include <climits>
#include <cstring>

namespace skyonline {

namespace {

constexpr int kMaxWarmupWaits = 3;            // a server start answers `401 clock` + Retry-After for about one skew (60 s)
constexpr std::int64_t kMaxWarmupWaitMs = 120000;
constexpr int kMaxCallAttempts = 16;          // a hard bound on the loop of one logical call
constexpr std::size_t kRecentNonces = 256;
constexpr std::size_t kMaxMessage = 512;
constexpr const char* kUpgradeFallback = "This version of SkyPC is too old for online play. Please update.";

bool is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int hexval(char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }

bool all_hex(const std::string& s, std::size_t n) {
    return s.size() == n && std::all_of(s.begin(), s.end(), is_hex);
}

bool lower_hex(const std::string& s, std::size_t n) {
    return s.size() == n && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// "<number>" or "<number>-<hex>", the build of the finder (wire doc 2.7).
bool valid_build(const std::string& b) {
    if (b.empty() || b.size() > 64) return false;
    std::size_t i = 0;
    while (i < b.size() && b[i] >= '0' && b[i] <= '9') i++;
    if (i == 0) return false;
    if (i == b.size()) return true;
    if (b[i] != '-' || i + 1 == b.size()) return false;
    return std::all_of(b.begin() + std::ptrdiff_t(i) + 1, b.end(), is_hex);
}

// "<eu|us|jp>-<SHA-1 hex>" (a lenient reading for what the server returns: printable ASCII, at most 64 bytes).
bool printable_ascii(const std::string& s, std::size_t max) {
    return !s.empty() && s.size() <= max && std::all_of(s.begin(), s.end(), [](char c) { return c >= 0x21 && c <= 0x7e; });
}

bool valid_rom(const std::string& r) {
    if (r.size() != 3 + 40 || r[2] != '-') return false;
    const std::string region = r.substr(0, 2);
    if (region != "eu" && region != "us" && region != "jp") return false;
    return std::all_of(r.begin() + 3, r.end(), is_hex);
}

bool valid_region(const std::string& r) { return r == "eu" || r == "us" || r == "jp"; }

std::string clean_message(const std::string& s) {
    std::string out = s;
    for (char& c : out)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    if (out.size() > kMaxMessage) {
        std::size_t cut = kMaxMessage;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) cut--;  // never in the middle of a character
        out.resize(cut);
    }
    return out;
}

bool plain_code(const std::string& s) {
    return !s.empty() && s.size() <= 40 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || c == '_' || (c >= '0' && c <= '9'); });
}

// The `error` code of an error body ("" when there is none).
std::string error_code_of(const json::Value* doc) {
    if (!doc) return "";
    auto e = json::get_string(*doc, "error");
    return e && plain_code(*e) ? *e : "";
}

std::optional<json::Value> read_doc(const std::string& body) {
    if (body.empty() || body.size() > kMaxApiBody) return std::nullopt;
    return json::parse(body);
}

std::nullopt_t fail(std::string* why, const char* what) {
    if (why) *why = what;
    return std::nullopt;
}

template <class T, class U>
Result<T> carry(const Result<U>& m) {
    Result<T> r;
    r.ok = m.ok;
    r.status = m.status;
    r.error_code = m.error_code;
    r.message = m.message;
    r.retry_after_s = m.retry_after_s;
    r.server_ms = m.server_ms;
    r.min_build = m.min_build;
    return r;
}

// A typed call whose answer is parsed by `parser` (document -> optional<T>).
template <class T, class P>
Result<T> typed(const Result<None>& m, const json::Value& doc, P parser) {
    Result<T> r = carry<T>(m);
    if (!m.ok) return r;
    std::string why;
    auto v = parser(doc, &why);
    if (!v) {
        r.ok = false;
        r.error_code = "bad_response";
        r.message = why;
        return r;
    }
    r.value = std::move(*v);
    return r;
}

Result<None> ok_true_answer(const Result<None>& m, const json::Value& doc) {
    Result<None> r = m;
    if (!r.ok) return r;
    std::string why;
    if (!parse::ok_true(doc, &why)) {
        r.ok = false;
        r.error_code = "bad_response";
        r.message = why;
    }
    return r;
}

Result<None> refused_result(const std::string& what) {
    Result<None> r;
    r.error_code = "invalid_args";
    r.message = what;
    return r;
}

std::string path_with_id(const char* before, const std::string& id, const char* after = "") { return std::string(before) + id + after; }

// Tags and names: what Identity stores (1..64 bytes, valid UTF-8, no control characters).
bool good_text(const std::string& s) { return valid_tag(s); }

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------
// small public helpers

std::string to_hex(const std::uint8_t* p, std::size_t n) {
    static const char* const kDigits = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (std::size_t i = 0; i < n; i++) {
        out += kDigits[p[i] >> 4];
        out += kDigits[p[i] & 15];
    }
    return out;
}

bool valid_hex_id(const std::string& s) { return all_hex(s, 32); }

bool pow_ok(const Key32& mac, const Key32& pub, std::uint64_t pow, int difficulty) {
    Sha256Stream h;
    h.update(mac.data(), mac.size());
    h.update(pub.data(), pub.size());
    std::uint8_t be[8];
    for (int i = 0; i < 8; i++) be[i] = std::uint8_t(pow >> (56 - 8 * i));
    h.update(be, 8);
    const auto d = h.final();
    int bits = std::clamp(difficulty, 0, 256);
    for (std::size_t i = 0; bits > 0 && i < d.size(); i++, bits -= 8) {
        const std::uint8_t mask = bits >= 8 ? 0xFF : std::uint8_t(0xFF << (8 - bits));
        if (d[i] & mask) return false;
    }
    return bits <= 0;
}

std::optional<std::uint64_t> solve_pow(const Key32& mac, const Key32& pub, int difficulty, const std::atomic<bool>* cancel,
                                       std::uint64_t max_attempts, bool* cancelled) {
    if (cancelled) *cancelled = false;
    difficulty = std::clamp(difficulty, 0, 256);
    // The first 64 bytes (mac, public key) are one SHA-256 block: hash them once, then each attempt copies the state, adds the 8
    // bytes of the counter and finishes (one compression, no allocation).
    Sha256Stream base;
    base.update(mac.data(), mac.size());
    base.update(pub.data(), pub.size());
    const int whole = difficulty / 8;
    const std::uint8_t mask = (difficulty % 8) ? std::uint8_t(0xFF << (8 - difficulty % 8)) : 0;
    std::uint8_t be[8];
    for (std::uint64_t n = 0; n < max_attempts; n++) {
        if ((n & 0xFFF) == 0 && cancel && cancel->load(std::memory_order_relaxed)) {
            if (cancelled) *cancelled = true;
            return std::nullopt;
        }
        for (int i = 0; i < 8; i++) be[i] = std::uint8_t(n >> (56 - 8 * i));
        Sha256Stream h = base;
        h.update(be, 8);
        const auto d = h.final();
        bool good = true;
        for (int i = 0; i < whole && good; i++) good = d[std::size_t(i)] == 0;
        if (good && mask && whole < 32) good = (d[std::size_t(whole)] & mask) == 0;
        if (good) return n;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------------------------------------------------------
// answers

namespace parse {

namespace {

std::optional<std::string> tag_of(const json::Value& v, const char* key, std::string* why) {
    auto t = json::get_string(v, key);
    if (!t || !valid_tag(*t)) return fail(why, "a tag is missing or not valid");
    return t;
}

std::optional<std::int64_t> int_in(const json::Value& v, const char* key, std::int64_t lo, std::int64_t hi, std::string* why) {
    auto i = json::get_int(v, key);
    if (!i || *i < lo || *i > hi) return fail(why, "a number is missing, not an integer, or out of range");
    return i;
}

std::optional<std::string> id_of(const json::Value& v, const char* key, std::string* why) {
    auto s = json::get_string(v, key);
    if (!s || !valid_hex_id(*s)) return fail(why, "an id is missing or not 32 hex digits");
    return s;
}

std::optional<Id16> id16_of(const json::Value& v, const char* key, std::string* why) {
    auto s = id_of(v, key, why);
    if (!s) return std::nullopt;
    Id16 out{};
    for (std::size_t i = 0; i < 16; i++) out[i] = std::uint8_t(hexval((*s)[2 * i]) * 16 + hexval((*s)[2 * i + 1]));
    return out;
}

// A key hash: exactly 64 lowercase hex digits (uppercase is refused: the server only ever sends lowercase), not all zero (no
// key hashes to that: it would only be a placeholder).
std::optional<Key32> hash32_of(const json::Value& v, const char* key, std::string* why) {
    auto s = json::get_string(v, key);
    if (!s || s->size() != 64) return fail(why, "a key hash is missing or not 64 hex digits");
    Key32 out{};
    for (std::size_t i = 0; i < 64; i++) {
        const char c = (*s)[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return fail(why, "a key hash is not lowercase hex");
    }
    for (std::size_t i = 0; i < 32; i++) out[i] = std::uint8_t(hexval((*s)[2 * i]) * 16 + hexval((*s)[2 * i + 1]));
    if (out == Key32{}) return fail(why, "a key hash is all zero");
    return out;
}

const json::Value* need_object(const json::Value& v, std::string* why) {
    if (!v.is_object()) {
        fail(why, "an object was expected");
        return nullptr;
    }
    return &v;
}

const std::vector<json::Value>* need_array(const json::Value& v, std::size_t max, std::string* why) {
    if (!v.is_array()) {
        fail(why, "an array was expected");
        return nullptr;
    }
    if (v.arr.size() > max) {
        fail(why, "an array is longer than the protocol allows");
        return nullptr;
    }
    return &v.arr;
}

}  // namespace

std::optional<Challenge> challenge(const json::Value& v, std::string* why) {
    if (!need_object(v, why)) return std::nullopt;
    auto ms = int_in(v, "server_ms", 0, INT64_MAX, why);
    auto d = int_in(v, "difficulty", 0, 255, why);
    auto mac = json::get_string(v, "mac");
    if (!ms || !d) return std::nullopt;
    if (!mac || !lower_hex(*mac, 64)) return fail(why, "mac is not 64 lowercase hex digits");
    return Challenge{*ms, int(*d), *mac};
}

std::optional<Registered> registered(const json::Value& v, std::string* why) {
    if (!need_object(v, why)) return std::nullopt;
    auto tag = tag_of(v, "tag", why);
    auto name = tag_of(v, "name", why);
    auto number = int_in(v, "number", 0, 9999, why);
    if (!tag || !name || !number) return std::nullopt;
    return Registered{*tag, *name, int(*number)};
}

std::optional<Renamed> renamed(const json::Value& v, std::string* why) {
    if (!need_object(v, why)) return std::nullopt;
    auto tag = tag_of(v, "tag", why);
    if (!tag) return std::nullopt;
    return Renamed{*tag};
}

std::optional<FriendRequestStatus> friend_request(const json::Value& v, std::string* why) {
    if (!need_object(v, why)) return std::nullopt;
    auto s = json::get_string(v, "status");
    if (s && *s == "pending") return FriendRequestStatus::Pending;
    if (s && *s == "friends") return FriendRequestStatus::Friends;
    return fail(why, "status is not pending or friends");
}

std::optional<std::int64_t> cleared(const json::Value& v, std::string* why) {
    if (!need_object(v, why)) return std::nullopt;
    return int_in(v, "cleared", 0, INT64_MAX, why);
}

bool ok_true(const json::Value& v, std::string* why) {
    auto ok = v.is_object() ? json::get_bool(v, "ok") : std::nullopt;
    if (ok && *ok) return true;
    fail(why, "the answer is not {\"ok\":true}");
    return false;
}

std::optional<std::vector<Friend>> friends(const json::Value& v, std::string* why) {
    const auto* arr = need_array(v, kMaxFriends, why);
    if (!arr) return std::nullopt;
    std::vector<Friend> out;
    out.reserve(arr->size());
    for (const json::Value& e : *arr) {
        if (!need_object(e, why)) return std::nullopt;
        Friend f;
        auto tag = tag_of(e, "tag", why);
        auto status = json::get_string(e, "status");
        if (!tag) return std::nullopt;
        if (!status || (*status != "offline" && *status != "online" && *status != "in_town" && *status != "in_dungeon" && *status != "joinable"))
            return fail(why, "a friend's status is not known");
        f.tag = *tag;
        f.status = *status;
        if (const json::Value* seen = e.find("last_seen_s"); seen && seen->type != json::Value::Type::Null) {
            auto s = int_in(e, "last_seen_s", 0, INT64_MAX, why);
            if (!s) return std::nullopt;
            f.last_seen_s = *s;
        }
        if (const json::Value* d = e.find("dungeon")) {
            (void)d;
            auto dn = int_in(e, "dungeon", 0, 255, why);
            if (!dn) return std::nullopt;
            f.dungeon = int(*dn);
        }
        out.push_back(std::move(f));
    }
    return out;
}

std::optional<FriendRequests> friend_requests(const json::Value& v, std::string* why) {
    if (!need_object(v, why)) return std::nullopt;
    FriendRequests out;
    for (int which = 0; which < 2; which++) {
        const json::Value* a = v.find(which == 0 ? "incoming" : "outgoing");
        if (!a) return fail(why, "incoming or outgoing is missing");
        const auto* arr = need_array(*a, kMaxRequestTags, why);
        if (!arr) return std::nullopt;
        for (const json::Value& t : *arr) {
            if (t.type != json::Value::Type::String || !valid_tag(t.s)) return fail(why, "a tag is not valid");
            (which == 0 ? out.incoming : out.outgoing).push_back(t.s);
        }
    }
    return out;
}

std::optional<std::vector<Event>> events(const json::Value& v, std::string* why) {
    const auto* arr = need_array(v, kMaxEvents, why);
    if (!arr) return std::nullopt;
    std::vector<Event> out;
    for (const json::Value& e : *arr) {
        if (!need_object(e, why)) return std::nullopt;
        auto type = json::get_string(e, "type");
        if (!type) return fail(why, "an event has no type");
        Event ev;
        if (*type == "friend_request" || *type == "friend_accepted" || *type == "friend_online") {
            ev.type = *type == "friend_request" ? Event::Type::FriendRequest
                      : *type == "friend_accepted" ? Event::Type::FriendAccepted
                                                   : Event::Type::FriendOnline;
            auto tag = tag_of(e, "tag", why);
            if (!tag) return std::nullopt;
            ev.tag = *tag;
        } else if (*type == "join_request") {
            ev.type = Event::Type::JoinRequest;
            auto id = id_of(e, "id", why);
            auto tag = tag_of(e, "tag", why);
            auto h = hash32_of(e, "key_hash", why);
            if (!id || !tag || !h) return std::nullopt;
            ev.id = *id;
            ev.tag = *tag;
            ev.key_hash = *h;
        } else if (*type == "join_accepted") {
            ev.type = Event::Type::JoinAccepted;
            auto t = id16_of(e, "ticket", why);
            auto h = hash32_of(e, "host_key_hash", why);
            if (!t || !h) return std::nullopt;
            ev.ticket = *t;
            ev.host_key_hash = *h;
            if (e.find("id")) {  // the pending join (absent: it matches no request, and the ticket is not taken)
                auto id = id_of(e, "id", why);
                if (!id) return std::nullopt;
                ev.id = *id;
            }
            if (e.find("tag")) {  // the host's (absent: the join cannot pin and fails)
                auto tag = tag_of(e, "tag", why);
                if (!tag) return std::nullopt;
                ev.tag = *tag;
            }
        } else if (*type == "join_declined") {
            ev.type = Event::Type::JoinDeclined;
            auto id = id_of(e, "id", why);
            if (!id) return std::nullopt;
            ev.id = *id;
        } else if (*type == "invite") {
            ev.type = Event::Type::Invite;
            auto room = id_of(e, "room", why);
            auto tag = tag_of(e, "tag", why);
            if (!room || !tag) return std::nullopt;
            ev.room = *room;
            ev.tag = *tag;
        } else {
            continue;  // a type this client does not know: ignored
        }
        out.push_back(std::move(ev));
    }
    return out;
}

std::optional<std::vector<Listing>> listings(const json::Value& v, std::string* why) {
    const auto* arr = need_array(v, kMaxListings, why);
    if (!arr) return std::nullopt;
    std::vector<Listing> out;
    out.reserve(arr->size());
    for (const json::Value& e : *arr) {
        if (!need_object(e, why)) return std::nullopt;
        Listing l;
        auto id = id_of(e, "id", why);
        auto preset = int_in(e, "preset", 0, 255, why);
        auto place = int_in(e, "place", 0, 255, why);
        auto slots = int_in(e, "slots", 0, 255, why);
        auto free = int_in(e, "free", 0, 255, why);
        auto age = int_in(e, "age_s", 0, INT64_MAX, why);
        auto build = json::get_string(e, "build");
        auto rom = json::get_string(e, "rom");
        auto fo = json::get_bool(e, "friends_only");
        auto fr = json::get_bool(e, "friend");
        const auto* tags = json::get_array(e, "tags");
        if (!id || !preset || !place || !slots || !free || !age) return std::nullopt;
        if (!build || !valid_build(*build)) return fail(why, "build is not a build number");
        if (!rom || !printable_ascii(*rom, 64)) return fail(why, "rom is not valid");
        if (!fo || !fr) return fail(why, "friends_only or friend is missing");
        if (!tags || tags->size() > kMaxListingTags) return fail(why, "tags is missing or too long");
        for (const json::Value& t : *tags) {
            if (t.type != json::Value::Type::Int || t.i < 0 || t.i > 255) return fail(why, "a tag index is out of range");
            l.tags.push_back(int(t.i));
        }
        if (const json::Value* t = e.find("tag")) {
            if (t->type != json::Value::Type::String || !valid_tag(t->s)) return fail(why, "a host tag is not valid");
            l.tag = t->s;
        }
        l.id = *id;
        l.preset = int(*preset);
        l.place = int(*place);
        l.slots = int(*slots);
        l.free = int(*free);
        l.age_s = *age;
        l.build = *build;
        l.rom = *rom;
        l.friends_only = *fo;
        l.friend_ = *fr;
        out.push_back(std::move(l));
    }
    return out;
}

std::optional<Published> published(const json::Value& v, std::string* why) {
    if (!need_object(v, why)) return std::nullopt;
    auto id = id_of(v, "id", why);
    auto exp = int_in(v, "expires_s", 0, INT64_MAX, why);
    if (!id || !exp) return std::nullopt;
    Published p{*id, *exp, std::nullopt};
    if (const json::Value* m = v.find("muted_until_ms"); m && m->type != json::Value::Type::Null) {
        auto ms = int_in(v, "muted_until_ms", 0, INT64_MAX, why);
        if (!ms) return std::nullopt;
        p.muted_until_ms = *ms;
    }
    return p;
}

std::optional<Heartbeat> heartbeat(const json::Value& v, std::string* why) {
    if (!need_object(v, why) || !ok_true(v, why)) return std::nullopt;
    auto free = int_in(v, "free", 0, 255, why);
    if (!free) return std::nullopt;
    return Heartbeat{int(*free)};
}

std::optional<PendingJoin> pending_join(const json::Value& v, std::string* why) {
    if (!need_object(v, why)) return std::nullopt;
    auto id = id_of(v, "pending_id", why);
    if (!id) return std::nullopt;
    return PendingJoin{*id};
}

std::optional<RoomTicket> room_ticket(const json::Value& v, std::string* why) {
    if (!need_object(v, why)) return std::nullopt;
    auto room = id_of(v, "room", why);
    auto ticket = id16_of(v, "ticket", why);
    auto slot = int_in(v, "slot", 0, 3, why);
    if (!room || !ticket || !slot) return std::nullopt;
    return RoomTicket{*room, *ticket, int(*slot)};
}

namespace {
std::optional<Invited> invitee_of(const json::Value& v, std::string* why) {
    auto tag = tag_of(v, "tag", why);
    auto h = hash32_of(v, "key_hash", why);
    if (!tag || !h) return std::nullopt;
    return Invited{*tag, *h};
}
}  // namespace

std::optional<Invited> invited(const json::Value& v, std::string* why) {
    if (!need_object(v, why) || !ok_true(v, why)) return std::nullopt;
    return invitee_of(v, why);
}

std::optional<InviteRoomTicket> invite_room_ticket(const json::Value& v, std::string* why) {
    auto base = room_ticket(v, why);
    if (!base) return std::nullopt;
    auto who = invitee_of(v, why);
    if (!who) return std::nullopt;
    return InviteRoomTicket{base->room, base->ticket, base->slot, *who};
}

std::optional<GuestRoomTicket> guest_room_ticket(const json::Value& v, std::string* why) {
    auto base = room_ticket(v, why);
    if (!base) return std::nullopt;
    auto h = hash32_of(v, "host_key_hash", why);
    if (!h) return std::nullopt;
    return GuestRoomTicket{base->room, base->ticket, base->slot, *h};
}

}  // namespace parse

// ---------------------------------------------------------------------------------------------------------------------------
// the client

struct Api::Raw {
    enum class Fail { None, Network, Cancelled, BadConfig, Rng } fail = Fail::None;
    http::Response resp;
};

Api::Api(ApiConfig config, const Identity& identity, Transport transport, Clock* clock, Rng* rng)
    : cfg_(std::move(config)), id_(identity), transport_(std::move(transport)), clock_(clock ? clock : &system_clock()),
      rng_(rng ? rng : &system_rng()) {
    default_transport_ = !transport_;
    if (!transport_) transport_ = [this](const http::Request& r) { return http::send(r, cancel_); };
    recent_nonces_.reserve(kRecentNonces);
}

bool Api::config_ok() const {
    if (default_transport_ && cfg_.scratch.empty()) return false;  // curl is handed a request body through a file in a private folder
    const std::string& b = cfg_.base_url;
    const std::size_t scheme = b.rfind("https://", 0) == 0 ? 8 : b.rfind("http://", 0) == 0 ? 7 : 0;
    if (!scheme || !http::allowed(b) || b.find_first_of("/?#", scheme) != std::string::npos) return false;
    if (cfg_.audience.empty() || cfg_.audience.size() > 255 ||
        std::any_of(cfg_.audience.begin(), cfg_.audience.end(), [](char c) { return static_cast<unsigned char>(c) <= 0x20 || c >= 0x7f; }))
        return false;
    if (!cfg_.build_header.empty() &&
        (cfg_.build_header.size() > 64 || !std::all_of(cfg_.build_header.begin(), cfg_.build_header.end(), [](char c) {
             return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
         })))
        return false;
    return cfg_.agent.find_first_of("\r\n") == std::string::npos;
}

bool Api::sleep(std::uint64_t ms) {
    if (on_wait_ && ms) on_wait_(ms);
    if (!cancel_) {
        clock_->sleep_ms(ms);
        return true;
    }
    // In slices, so that a cancel does not wait out a minute.
    while (ms > 0) {
        if (cancelled()) return false;
        const std::uint64_t part = std::min<std::uint64_t>(ms, 200);
        clock_->sleep_ms(part);
        ms -= part;
    }
    return !cancelled();
}

bool Api::fresh_nonce(Id16& out) {
    for (int tries = 0; tries < 8; tries++) {
        rng_->bytes(out.data(), out.size());
        if (std::find(recent_nonces_.begin(), recent_nonces_.end(), out) != recent_nonces_.end()) continue;
        if (recent_nonces_.size() < kRecentNonces) recent_nonces_.push_back(out);
        else recent_nonces_[nonce_at_++ % kRecentNonces] = out;
        return true;
    }
    return false;
}

std::uint64_t Api::next_delay_ms(int attempt, bool throttled, int retry_after_s) {
    if (retry_after_s > 0) return std::uint64_t(std::min(retry_after_s, kMaxRetryAfterS)) * 1000;
    const std::uint64_t cap = throttled ? 60000 : 30000;
    const int shift = std::clamp(attempt, 0, 20);
    const std::uint64_t base = std::min<std::uint64_t>(std::uint64_t(1000) << shift, cap);
    std::uint8_t r = 128;
    rng_->bytes(&r, 1);
    std::uint64_t ms = base * (192 + std::uint64_t(r) / 2) / 256;  // 75 % .. 124.6 %
    if (throttled && ms < 1000) ms = 1000;                         // "wait at least 1 s" (section 7)
    return ms;
}

http::Request Api::build(const Call& call, const Id16& nonce) const {
    http::Request req;
    req.method = call.method;
    req.url = cfg_.base_url + call.path_and_query;
    req.agent = cfg_.agent;
    req.scratch = cfg_.scratch;
    req.body = call.body;
    req.max_body = kMaxApiBody;
    req.timeout_s = call.timeout_s;
    req.follow_redirects = false;
    if (call.signed_) {
        std::int64_t ts = std::int64_t(clock_->now_ms()) + offset_ms_;
        if (ts < 0) ts = 0;
        const KeyId8 kid = key_id_of(id_.keys().pub);
        const Bytes body(call.body.begin(), call.body.end());
        const Bytes canon = canonical_request(cfg_.audience, call.method, call.path_and_query, body, std::uint64_t(ts), nonce, kid);
        const auto sig = ed25519_sign(id_.keys(), canon);
        req.headers.push_back("X-Skypc-Key-Id: " + to_hex(kid.data(), kid.size()));
        req.headers.push_back("X-Skypc-Ts: " + std::to_string(ts));
        req.headers.push_back("X-Skypc-Nonce: " + to_hex(nonce.data(), nonce.size()));
        req.headers.push_back("X-Skypc-Sig: " + to_hex(sig.data(), sig.size()));
    }
    if (call.finder && !cfg_.build_header.empty()) req.headers.push_back("X-Skypc-Build: " + cfg_.build_header);
    return req;
}

Api::Raw Api::exchange(const Call& call) {
    Raw raw;
    if (!config_ok()) {
        raw.fail = Raw::Fail::BadConfig;
        return raw;
    }
    int warmups = 0, throttles = 0;
    bool offset_used = false;
    for (int round = 0; round < kMaxCallAttempts; round++) {
        if (cancelled()) {
            raw.fail = Raw::Fail::Cancelled;
            return raw;
        }
        Id16 nonce{};
        if (call.signed_ && !fresh_nonce(nonce)) {
            raw.fail = Raw::Fail::Rng;
            return raw;
        }
        const http::Request req = build(call, nonce);
        std::optional<http::Response> got = transport_(req);
        if (!got) {
            raw.fail = cancelled() ? Raw::Fail::Cancelled : Raw::Fail::Network;
            return raw;
        }
        raw.resp = std::move(*got);
        const http::Response& r = raw.resp;
        const auto doc = r.status >= 400 ? read_doc(r.body) : std::nullopt;
        const std::string code = error_code_of(doc ? &*doc : nullptr);

        if (call.signed_ && r.status == 401 && code == "clock") {
            if (r.retry_after_s) {
                // The warm-up after a server start: wait as told, send again, and leave the clock offset alone.
                if (warmups++ >= kMaxWarmupWaits) return raw;
                const std::int64_t ms = std::clamp<std::int64_t>(std::min<std::int64_t>(*r.retry_after_s, 1000000) * 1000, 1000, kMaxWarmupWaitMs);
                if (!sleep(std::uint64_t(ms))) {
                    raw.fail = Raw::Fail::Cancelled;
                    return raw;
                }
                continue;
            }
            std::optional<std::int64_t> server = r.server_time_ms;
            if (!server && doc) {
                if (auto ms = json::get_int(*doc, "server_ms"); ms && *ms >= 0) server = *ms;
            }
            if (server && !offset_used) {
                // A server clock a year or more away is not believed (a hostile or broken answer must not push now + offset
                // out of range); the call then fails with the 401.
                const std::int64_t off = *server - std::int64_t(clock_->now_ms());
                if (off < -kMaxClockOffsetMs || off > kMaxClockOffsetMs) return raw;
                offset_ms_ = off;
                offset_used = true;
                continue;
            }
            return raw;
        }
        const bool throttle = r.status == 503 || (r.status == 429 && code != "too_soon");
        if (throttle && throttles < cfg_.throttle_retries) {
            std::uint64_t ms;
            if (r.retry_after_s && *r.retry_after_s <= 0) ms = 1000;
            else ms = next_delay_ms(throttles, true, r.retry_after_s ? int(std::min<std::int64_t>(*r.retry_after_s, 1000000)) : 0);
            throttles++;
            if (!sleep(ms)) {
                raw.fail = Raw::Fail::Cancelled;
                return raw;
            }
            continue;
        }
        return raw;
    }
    return raw;
}

Result<None> Api::perform(const Call& call, json::Value& doc, bool want_doc) {
    Result<None> res;
    if (!call.refused.empty()) return refused_result(call.refused);
    Raw raw = exchange(call);
    switch (raw.fail) {
        case Raw::Fail::None:
            break;
        case Raw::Fail::Network:
            res.error_code = "network";
            return res;
        case Raw::Fail::Cancelled:
            res.error_code = "cancelled";
            return res;
        case Raw::Fail::BadConfig:
            res.error_code = "bad_config";
            res.message = "the server address or audience is not usable";
            return res;
        case Raw::Fail::Rng:
            res.error_code = "rng";
            res.message = "the random source repeated a nonce";
            return res;
    }
    const http::Response& r = raw.resp;
    res.status = r.status;
    if (r.retry_after_s) res.retry_after_s = int(std::clamp<std::int64_t>(*r.retry_after_s, 0, kMaxRetryAfterS));
    if (r.server_time_ms) res.server_ms = *r.server_time_ms;

    const bool success = std::find(call.ok_status.begin(), call.ok_status.end(), r.status) != call.ok_status.end();
    if (success) {
        res.ok = true;
        if (want_doc) {
            auto d = read_doc(r.body);
            if (!d) {
                res.ok = false;
                res.error_code = "bad_response";
                res.message = r.body.size() > kMaxApiBody ? "the answer is too long" : "the answer is not valid JSON";
                return res;
            }
            doc = std::move(*d);
        }
        return res;
    }
    if (r.status >= 200 && r.status < 300) {
        res.error_code = "bad_response";
        res.message = "unexpected success status";
        return res;
    }
    // An error: the JSON `error` code if there is one, else http_<status>.
    const auto d = read_doc(r.body);
    std::string code = error_code_of(d ? &*d : nullptr);
    if (code.empty()) code = "http_" + std::to_string(r.status);
    if (d && !r.server_time_ms) {
        if (auto ms = json::get_int(*d, "server_ms"); ms && *ms >= 0) res.server_ms = *ms;
    }
    if (r.status == 426) {
        code = "upgrade_required";
        std::string msg;
        if (d) {
            if (auto m = json::get_string(*d, "message")) msg = clean_message(*m);
            if (auto mb = json::get_int(*d, "min_build"); mb && *mb >= 0 && *mb <= INT_MAX) res.min_build = int(*mb);
        }
        res.message = msg.empty() ? kUpgradeFallback : msg;
    }
    res.error_code = code;
    return res;
}

// ---------------------------------------------------------------------------------------------------------------------------
// routes

namespace {

json::Value tag_body(const std::string& tag) {
    json::Value b = json::Value::object();
    b.set("tag", json::Value::string(tag));
    return b;
}

}  // namespace

Result<Challenge> Api::challenge() {
    Call c;
    c.method = "GET", c.path_and_query = "/v1/register/challenge", c.signed_ = false, c.ok_status = {200};
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<Challenge>(m, doc, parse::challenge);
}

Result<Registered> Api::register_account(const std::string& name, const std::string& region) {
    if (!valid_region(region)) return carry<Registered>(refused_result("region must be eu, us or jp"));
    if (!good_text(name)) return carry<Registered>(refused_result("the name is empty, too long or has control characters"));
    Result<Challenge> ch = challenge();
    if (!ch.ok) return carry<Registered>(ch);
    auto fail_with = [&](const char* code, const char* message) {
        Result<Registered> r = carry<Registered>(ch);
        r.ok = false;
        r.error_code = code;
        r.message = message;
        r.retry_after_s = 0;
        return r;
    };
    if (ch.value.difficulty > kMaxPowDifficulty) return fail_with("pow_too_hard", "the server asks for more proof of work than this client does");
    Key32 mac{};
    for (std::size_t i = 0; i < 32; i++) mac[i] = std::uint8_t(hexval(ch.value.mac[2 * i]) * 16 + hexval(ch.value.mac[2 * i + 1]));
    bool was_cancelled = false;
    const auto pow = solve_pow(mac, id_.keys().pub, ch.value.difficulty, cancel_, cfg_.pow_max_attempts, &was_cancelled);
    if (!pow) {
        return was_cancelled ? fail_with("cancelled", "cancelled") : fail_with("pow_exhausted", "no proof of work was found within the attempt limit");
    }
    json::Value challenge = json::Value::object();
    challenge.set("server_ms", json::Value::integer(ch.value.server_ms));
    challenge.set("difficulty", json::Value::integer(ch.value.difficulty));
    challenge.set("mac", json::Value::string(ch.value.mac));
    json::Value body = json::Value::object();
    body.set("public_key", json::Value::string(to_hex(id_.keys().pub.data(), 32)));
    body.set("name", json::Value::string(name));
    body.set("region", json::Value::string(region));
    body.set("challenge", std::move(challenge));
    body.set("pow", json::Value::integer(std::int64_t(*pow)));
    Call c;
    c.method = "POST", c.path_and_query = "/v1/register", c.body = json::write(body), c.ok_status = {200};
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<Registered>(m, doc, parse::registered);
}

Result<Renamed> Api::rename(const std::string& name, const std::string& region) {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/me/rename", c.ok_status = {200};
    if (!valid_region(region)) c.refused = "region must be eu, us or jp";
    else if (!good_text(name)) c.refused = "the name is empty, too long or has control characters";
    json::Value body = json::Value::object();
    body.set("display_name", json::Value::string(name));
    body.set("region", json::Value::string(region));
    c.body = json::write(body);
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<Renamed>(m, doc, parse::renamed);
}

Result<None> Api::delete_me() {
    Call c;
    c.method = "DELETE", c.path_and_query = "/v1/me", c.ok_status = {204};
    json::Value doc;
    return perform(c, doc, false);
}

Result<None> Api::tag_ok_true(const char* path, const std::string& tag) {
    Call c;
    c.method = "POST", c.path_and_query = path, c.ok_status = {200};
    if (!good_text(tag)) c.refused = "the tag is empty, too long or has control characters";
    c.body = json::write(tag_body(tag));
    json::Value doc;
    const auto m = perform(c, doc, true);
    return ok_true_answer(m, doc);
}

Result<None> Api::friend_accept(const std::string& tag) { return tag_ok_true("/v1/friends/accept", tag); }
Result<None> Api::friend_remove(const std::string& tag) { return tag_ok_true("/v1/friends/remove", tag); }
Result<None> Api::friend_block(const std::string& tag) { return tag_ok_true("/v1/friends/block", tag); }
Result<None> Api::friend_unblock(const std::string& tag) { return tag_ok_true("/v1/friends/unblock", tag); }

Result<FriendRequestStatus> Api::friend_request(const std::string& tag) {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/friends/request", c.ok_status = {200};
    if (!good_text(tag)) c.refused = "the tag is empty, too long or has control characters";
    c.body = json::write(tag_body(tag));
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<FriendRequestStatus>(m, doc, parse::friend_request);
}

Result<std::int64_t> Api::friend_clear_requests() {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/friends/requests/clear", c.ok_status = {200};
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<std::int64_t>(m, doc, parse::cleared);
}

Result<None> Api::friend_hide(const std::string& tag, bool hidden) {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/friends/hide", c.ok_status = {200};
    if (!good_text(tag)) c.refused = "the tag is empty, too long or has control characters";
    json::Value body = tag_body(tag);
    body.set("hidden", json::Value::boolean(hidden));
    c.body = json::write(body);
    json::Value doc;
    const auto m = perform(c, doc, true);
    return ok_true_answer(m, doc);
}

Result<std::vector<Friend>> Api::friends() {
    Call c;
    c.method = "GET", c.path_and_query = "/v1/friends", c.ok_status = {200};
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<std::vector<Friend>>(m, doc, parse::friends);
}

Result<FriendRequests> Api::friend_requests() {
    Call c;
    c.method = "GET", c.path_and_query = "/v1/friends/requests", c.ok_status = {200};
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<FriendRequests>(m, doc, parse::friend_requests);
}

Result<None> Api::presence(const PresenceState& status, bool hidden) {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/presence", c.ok_status = {200};
    json::Value s;
    switch (status.kind) {
        case PresenceState::Kind::Offline: s = json::Value::string("offline"); break;
        case PresenceState::Kind::Online: s = json::Value::string("online"); break;
        case PresenceState::Kind::Town: s = json::Value::string("town"); break;
        case PresenceState::Kind::Joinable: s = json::Value::string("joinable"); break;
        case PresenceState::Kind::Dungeon:
            if (status.dungeon < 0 || status.dungeon > 255) c.refused = "the dungeon number must be 0..255";
            s = json::Value::object();
            s.set("dungeon", json::Value::integer(status.dungeon));
            break;
    }
    json::Value body = json::Value::object();
    body.set("status", std::move(s));
    body.set("hidden", json::Value::boolean(hidden));
    c.body = json::write(body);
    json::Value doc;
    const auto m = perform(c, doc, true);
    return ok_true_answer(m, doc);
}

Result<std::vector<Event>> Api::events(int wait_s) {
    wait_s = std::clamp(wait_s, 1, 25);
    Call c;
    c.method = "GET", c.path_and_query = "/v1/events?wait=" + std::to_string(wait_s), c.ok_status = {200};
    c.timeout_s = std::max(36, wait_s + 15);  // the server holds the poll up to wait + 10 s (wire doc 2.1)
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<std::vector<Event>>(m, doc, parse::events);
}

Result<std::vector<Listing>> Api::listings(const std::string& build, int place) {
    Call c;
    c.method = "GET", c.finder = true, c.ok_status = {200};
    c.path_and_query = "/v1/listings";
    std::string query;
    if (!build.empty()) {
        if (!valid_build(build)) c.refused = "the build is not a build number";
        query += "build=" + build;
    }
    if (place >= 0) {
        if (place > 255) c.refused = "the place must be 0..255";
        query += std::string(query.empty() ? "" : "&") + "place=" + std::to_string(place);
    }
    if (!query.empty()) c.path_and_query += "?" + query;
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<std::vector<Listing>>(m, doc, parse::listings);
}

Result<Published> Api::publish_listing(const ListingSpec& spec) {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/listings", c.finder = true, c.ok_status = {201};
    auto byte = [](int v) { return v >= 0 && v <= 255; };
    if (!byte(spec.preset) || !byte(spec.place)) c.refused = "preset and place must be 0..255";
    else if (spec.slots < 1 || spec.slots > 3) c.refused = "slots must be 1..3";
    else if (spec.tags.size() > kMaxListingTags) c.refused = "at most 3 tags";
    else if (!valid_build(spec.build)) c.refused = "the build is not a build number";
    else if (!valid_rom(spec.rom)) c.refused = "the rom is not <eu|us|jp>-<sha1>";
    json::Value tags = json::Value::array();
    for (std::size_t i = 0; i < spec.tags.size(); i++) {
        if (!byte(spec.tags[i])) c.refused = "a tag index must be 0..255";
        for (std::size_t j = 0; j < i; j++)
            if (spec.tags[j] == spec.tags[i]) c.refused = "tag indices must be distinct";
        tags.push(json::Value::integer(spec.tags[i]));
    }
    json::Value body = json::Value::object();
    body.set("preset", json::Value::integer(spec.preset));
    body.set("tags", std::move(tags));
    body.set("place", json::Value::integer(spec.place));
    body.set("slots", json::Value::integer(spec.slots));
    body.set("build", json::Value::string(spec.build));
    body.set("rom", json::Value::string(spec.rom));
    body.set("show_tag", json::Value::boolean(spec.show_tag));
    body.set("friends_only", json::Value::boolean(spec.friends_only));
    c.body = json::write(body);
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<Published>(m, doc, parse::published);
}

Result<None> Api::delete_listing(const std::string& id) {
    Call c;
    c.method = "DELETE", c.finder = true, c.ok_status = {204};
    if (!valid_hex_id(id)) c.refused = "the listing id is not 32 hex digits";
    c.path_and_query = path_with_id("/v1/listings/", id);
    json::Value doc;
    return perform(c, doc, false);
}

Result<Heartbeat> Api::heartbeat_listing(const std::string& id) {
    Call c;
    c.method = "POST", c.finder = true, c.ok_status = {200};
    if (!valid_hex_id(id)) c.refused = "the listing id is not 32 hex digits";
    c.path_and_query = path_with_id("/v1/listings/", id, "/heartbeat");
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<Heartbeat>(m, doc, parse::heartbeat);
}

Result<PendingJoin> Api::join_listing(const std::string& id) {
    Call c;
    c.method = "POST", c.finder = true, c.ok_status = {202};
    if (!valid_hex_id(id)) c.refused = "the listing id is not 32 hex digits";
    c.path_and_query = path_with_id("/v1/listings/", id, "/join");
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<PendingJoin>(m, doc, parse::pending_join);
}

Result<None> Api::answer_join(const std::string& pending_id, bool accept) {
    Call c;
    c.method = "POST", c.finder = true, c.ok_status = {200};
    if (!valid_hex_id(pending_id)) c.refused = "the join id is not 32 hex digits";
    c.path_and_query = path_with_id("/v1/joins/", pending_id, "/answer");
    json::Value body = json::Value::object();
    body.set("accept", json::Value::boolean(accept));
    c.body = json::write(body);
    json::Value doc;
    const auto m = perform(c, doc, true);
    return ok_true_answer(m, doc);
}

Result<RoomTicket> Api::create_room_for_listing(const std::string& listing_id) {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/rooms", c.finder = true, c.ok_status = {201};
    if (!valid_hex_id(listing_id)) c.refused = "the listing id is not 32 hex digits";
    json::Value body = json::Value::object();
    body.set("listing_id", json::Value::string(listing_id));
    c.body = json::write(body);
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<RoomTicket>(m, doc, parse::room_ticket);
}

Result<InviteRoomTicket> Api::create_room_for_invite(const std::string& tag) {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/rooms", c.finder = true, c.ok_status = {201};
    if (!good_text(tag)) c.refused = "the tag is empty, too long or has control characters";
    json::Value body = json::Value::object();
    body.set("invite_tag", json::Value::string(tag));
    c.body = json::write(body);
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<InviteRoomTicket>(m, doc, parse::invite_room_ticket);
}

Result<Invited> Api::invite(const std::string& room, const std::string& tag) {
    Call c;
    c.method = "POST", c.finder = true, c.ok_status = {200};
    if (!valid_hex_id(room)) c.refused = "the room id is not 32 hex digits";
    else if (!good_text(tag)) c.refused = "the tag is empty, too long or has control characters";
    c.path_and_query = path_with_id("/v1/rooms/", room, "/invite");
    c.body = json::write(tag_body(tag));
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<Invited>(m, doc, parse::invited);
}

Result<GuestRoomTicket> Api::accept_invite(const std::string& room) {
    Call c;
    c.method = "POST", c.finder = true, c.ok_status = {200};
    if (!valid_hex_id(room)) c.refused = "the room id is not 32 hex digits";
    c.path_and_query = path_with_id("/v1/rooms/", room, "/invite/accept");
    json::Value doc;
    const auto m = perform(c, doc, true);
    return typed<GuestRoomTicket>(m, doc, parse::guest_room_ticket);
}

Result<None> Api::report_tag(const std::string& tag, int reason) {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/reports", c.ok_status = {200};
    if (reason < 1 || reason > 5) c.refused = "the reason must be 1..5";
    else if (!good_text(tag)) c.refused = "the tag is empty, too long or has control characters";
    json::Value body = tag_body(tag);
    body.set("reason", json::Value::integer(reason));
    c.body = json::write(body);
    json::Value doc;
    const auto m = perform(c, doc, true);
    return ok_true_answer(m, doc);
}

Result<None> Api::report_listing(const std::string& listing_id, int reason) {
    Call c;
    c.method = "POST", c.path_and_query = "/v1/reports", c.ok_status = {200};
    if (reason < 1 || reason > 5) c.refused = "the reason must be 1..5";
    else if (!valid_hex_id(listing_id)) c.refused = "the listing id is not 32 hex digits";
    json::Value body = json::Value::object();
    body.set("listing_id", json::Value::string(listing_id));
    body.set("reason", json::Value::integer(reason));
    c.body = json::write(body);
    json::Value doc;
    const auto m = perform(c, doc, true);
    return ok_true_answer(m, doc);
}

}  // namespace skyonline
