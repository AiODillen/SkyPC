// Byte layouts of the online client (docs/superpowers/specs/online-wire.md sections 2.2, 3, 4); see wire.hpp. The Rust
// reference is server-rs/src/relay/{wire,session,credential,replay}.rs.
#include "skyonline/wire.hpp"

#include <algorithm>
#include <cstring>

namespace skyonline {

namespace {

// Message types (kVersion, kTypeWelcome, kTypePeer and kPeerLen are exported by wire.hpp).
constexpr std::uint8_t kHello = 0x01, kCookie = 0x02, kJoin = 0x03, kWelcome = kTypeWelcome, kRefused = 0x05, kData = 0x06,
                       kDeliver = 0x07, kKeep = 0x08, kKeepAck = 0x09, kLeave = 0x0A, kKick = 0x0B, kPeer = kTypePeer, kGone = 0x0E,
                       kRebind = 0x0F, kTransfer = 0x10, kRebound = 0x11, kResume = 0x12, kCredential = 0x13, kDrain = 0x14;

// Lengths of the relay's answers (3.2).
constexpr std::size_t kCookieLen = 18, kRefusedLen = 2, kWelcomeLen = 67, kWelcomeMacAt = 51, kDeliverMin = 35, kKeepAckLen = 26,
                      kGoneLen = 27, kReboundLen = 42, kCredentialMsgLen = 174, kDrainLen = 28;
constexpr std::size_t kMemberPrefix = 2 + 16 + 8;  // version, type, conn, counter
constexpr std::size_t kSealedPrefix = 2 + 8;       // version, type, relay counter

constexpr std::uint8_t kCredVersion = 1;
constexpr std::size_t kCredMacAt = 32;

void put(Bytes& out, const std::uint8_t* p, std::size_t n) { out.insert(out.end(), p, p + n); }
template <std::size_t N>
void put(Bytes& out, const std::array<std::uint8_t, N>& a) { put(out, a.data(), N); }
void put(Bytes& out, const Bytes& b) { out.insert(out.end(), b.begin(), b.end()); }
void put_str(Bytes& out, const char* s, std::size_t n) { put(out, reinterpret_cast<const std::uint8_t*>(s), n); }

void put_u64(Bytes& out, std::uint64_t v) {
    for (int i = 7; i >= 0; i--) out.push_back(std::uint8_t(v >> (8 * i)));
}

std::uint64_t get_u64(const std::uint8_t* p) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
    return v;
}

template <std::size_t N>
std::array<std::uint8_t, N> take(const std::uint8_t* p) {
    std::array<std::uint8_t, N> a;
    std::memcpy(a.data(), p, N);
    return a;
}

// The first 16 bytes of HMAC-SHA256(key, p[0..n)).
std::array<std::uint8_t, 16> mac16(const Key32& key, const std::uint8_t* p, std::size_t n) {
    const auto full = hmac_sha256(Bytes(key.begin(), key.end()), Bytes(p, p + n));
    return take<16>(full.data());
}

// Appends the member MAC; `m` is the message so far.
Bytes seal_member(Bytes m, const Key32& up_key) {
    const auto tag = mac16(up_key, m.data(), m.size());
    put(m, tag);
    return m;
}

// A member message head: version, type, conn, counter. Empty if the counter is 2^40 or more.
bool member_head(Bytes& m, std::uint8_t type, const Id16& conn, std::uint64_t counter) {
    if (counter >= kMaxCounter) return false;
    m.reserve(kMemberPrefix + 16 + 16);
    m.push_back(kVersion);
    m.push_back(type);
    put(m, conn);
    put_u64(m, counter);
    return true;
}

bool all_zero(const Key32& k) {
    std::uint8_t acc = 0;
    for (auto b : k) acc |= b;
    return acc == 0;
}

}  // namespace

// ---- section 2.2 ----

Bytes canonical_request(const std::string& audience, const std::string& method, const std::string& path_and_query, const Bytes& body,
                        std::uint64_t ts_ms, const Id16& nonce, const KeyId8& key_id) {
    Bytes m;
    m.reserve(10 + 1 + 3 * 8 + audience.size() + method.size() + path_and_query.size() + 32 + 8 + 16 + 8);
    put_str(m, "SKYPC-REQ\0", 10);
    m.push_back(0x01);
    put_u64(m, audience.size());
    put_str(m, audience.data(), audience.size());
    put_u64(m, method.size());
    put_str(m, method.data(), method.size());
    put_u64(m, path_and_query.size());
    put_str(m, path_and_query.data(), path_and_query.size());
    put(m, sha256_32(body.data(), body.size()));
    put_u64(m, ts_ms);
    put(m, nonce);
    put(m, key_id);
    return m;
}

KeyId8 key_id_of(const Key32& pub) {
    const Key32 h = key_hash_of(pub);
    return take<8>(h.data());
}

Key32 key_hash_of(const Key32& pub) { return sha256_32(pub.data(), pub.size()); }

// ---- section 3.3 ----

bool derive_keys(const Key32& client_eph_secret, const Key32& relay_eph_pub, const Id16& cookie, const Id16& ticket,
                 const Key32& client_eph_pub, const Id16& conn, std::uint8_t slot, Keys& out) {
    out = Keys{};
    Key32 shared;
    if (!x25519_shared(client_eph_secret, relay_eph_pub, shared) || all_zero(shared)) return false;
    // HKDF-SHA256 with one output block: extract with the salt, expand with the transcript and the label.
    const char salt[] = "SKYPC-RELAY-KDF";  // 15 characters and the terminating zero: 16 bytes
    const Key32 prk = hmac_sha256(Bytes(salt, salt + 16), Bytes(shared.begin(), shared.end()));
    auto expand = [&](std::uint8_t label) {
        Bytes info;
        info.reserve(1 + 16 + 16 + 32 + 32 + 16 + 1 + 1);
        info.push_back(kVersion);
        put(info, cookie);
        put(info, ticket);
        put(info, client_eph_pub);
        put(info, relay_eph_pub);
        put(info, conn);
        info.push_back(slot);
        info.push_back(label);
        return hmac_sha256(Bytes(prk.begin(), prk.end()), info);
    };
    out.up = expand(0x01);
    out.down = expand(0x02);
    return true;
}

Bytes join_signed_bytes(const Id16& cookie, const Id16& ticket, const Key32& client_eph_pub) {
    Bytes m;
    put_str(m, "SKYPC-RELAY\0", 12);
    m.push_back(kVersion);
    m.push_back(kJoin);
    put(m, cookie);
    put(m, ticket);
    put(m, client_eph_pub);
    return m;
}

Bytes resume_signed_bytes(const Id16& cookie, const Bytes& credential48, const Key32& client_eph_pub, const Bytes& roster100,
                          const Bytes& kicked257) {
    if (credential48.size() != kCredentialLen || roster100.size() != kRosterLen || kicked257.size() != kKickedLen) return {};
    Bytes m;
    put_str(m, "SKYPC-RELAY\0", 12);
    m.push_back(kVersion);
    m.push_back(kResume);
    put(m, cookie);
    put(m, credential48);
    put(m, client_eph_pub);
    put(m, roster100);
    put(m, kicked257);
    return m;
}

// ---- section 4 ----

bool parse_credential(const Bytes& bytes48, const Bytes& roster100, Credential& out) {
    if (bytes48.size() != kCredentialLen || roster100.size() != kRosterLen || bytes48[0] != kCredVersion) return false;
    out.bytes48 = bytes48;
    out.roster100 = roster100;
    out.slot = bytes48[1];
    out.listing = (bytes48[3] & 0x01) != 0;
    out.expiry_ms = get_u64(bytes48.data() + 8);
    return true;
}

Id16 resume_ticket(const Bytes& credential48) {
    Id16 t{};
    if (credential48.size() == kCredentialLen) std::memcpy(t.data(), credential48.data() + kCredMacAt, 16);
    return t;
}

Bytes kicked_list(const std::vector<Key32>& hashes) {
    Bytes out(kKickedLen, 0);
    const std::size_t n = std::min(hashes.size(), kKickedMax);
    const std::size_t first = hashes.size() - n;
    for (std::size_t i = 0; i < n; i++) std::memcpy(out.data() + 1 + i * 32, hashes[first + i].data(), 32);
    out[0] = std::uint8_t(n);
    return out;
}

// ---- section 3.1 ----

Bytes hello() {
    Bytes m(kHelloLen, 0);
    m[0] = kVersion;
    m[1] = kHello;
    return m;
}

Bytes join(const Id16& cookie, const Id16& ticket, const Ed25519Keys& ed_keys, const Key32& client_eph_pub) {
    const auto sig = ed25519_sign(ed_keys, join_signed_bytes(cookie, ticket, client_eph_pub));
    Bytes m;
    m.reserve(kJoinLen);
    m.push_back(kVersion);
    m.push_back(kJoin);
    put(m, cookie);
    put(m, ticket);
    put(m, ed_keys.pub);
    put(m, client_eph_pub);
    put(m, sig);
    m.resize(kJoinLen, 0);
    return m;
}

Bytes resume(const Id16& cookie, const Bytes& credential48, const Ed25519Keys& ed_keys, const Key32& client_eph_pub,
             const Bytes& roster100, const Bytes& kicked257) {
    const Bytes signed_bytes = resume_signed_bytes(cookie, credential48, client_eph_pub, roster100, kicked257);
    if (signed_bytes.empty()) return {};
    const auto sig = ed25519_sign(ed_keys, signed_bytes);
    Bytes m;
    m.reserve(kResumeLen);
    m.push_back(kVersion);
    m.push_back(kResume);
    put(m, cookie);
    put(m, credential48);
    put(m, ed_keys.pub);
    put(m, client_eph_pub);
    put(m, sig);
    put(m, roster100);
    put(m, kicked257);
    return m;
}

Bytes data(const Id16& conn, std::uint64_t counter, std::uint8_t to, const Bytes& body, const Key32& up_key) {
    Bytes m;
    if (body.size() > kMaxBody || !member_head(m, kData, conn, counter)) return {};
    m.push_back(to);
    put(m, body);
    return seal_member(std::move(m), up_key);
}

Bytes keep(const Id16& conn, std::uint64_t counter, const Key32& up_key) {
    Bytes m;
    if (!member_head(m, kKeep, conn, counter)) return {};
    return seal_member(std::move(m), up_key);
}

Bytes leave(const Id16& conn, std::uint64_t counter, const Key32& up_key) {
    Bytes m;
    if (!member_head(m, kLeave, conn, counter)) return {};
    return seal_member(std::move(m), up_key);
}

Bytes kick(const Id16& conn, std::uint64_t counter, std::uint8_t slot, const Key32& up_key) {
    Bytes m;
    if (!member_head(m, kKick, conn, counter)) return {};
    m.push_back(slot);
    return seal_member(std::move(m), up_key);
}

Bytes transfer(const Id16& conn, std::uint64_t counter, const Key32& up_key) {
    Bytes m;
    if (!member_head(m, kTransfer, conn, counter)) return {};
    return seal_member(std::move(m), up_key);
}

Bytes rebind(const Id16& conn, std::uint64_t counter, const Id16& cookie, const Key32& up_key) {
    Bytes m;
    if (!member_head(m, kRebind, conn, counter)) return {};
    put(m, cookie);
    return seal_member(std::move(m), up_key);
}

// ---- section 3.2 ----

Incoming parse_unsealed(const std::uint8_t* p, std::size_t n) {
    Incoming in;
    if (p == nullptr || n < 2 || p[0] != kVersion) return in;
    if (p[1] == kCookie && n == kCookieLen) {
        in.type = Rx::Cookie;
        in.cookie = take<16>(p + 2);
    } else if (p[1] == kRefused && n == kRefusedLen) {
        in.type = Rx::Refused;
    }
    return in;
}

Incoming parse_sealed(const std::uint8_t* p, std::size_t n, const Keys& down) {
    Incoming bad;
    if (p == nullptr || n < 2 || n > kMaxDatagram || p[0] != kVersion) return bad;
    Rx type;
    switch (p[1]) {
        case kDeliver: type = Rx::Deliver; if (n < kDeliverMin) return bad; break;
        case kKeepAck: type = Rx::KeepAck; if (n != kKeepAckLen) return bad; break;
        case kPeer: type = Rx::Peer; if (n != kPeerLen) return bad; break;
        case kGone: type = Rx::Gone; if (n != kGoneLen) return bad; break;
        case kRebound: type = Rx::Rebound; if (n != kReboundLen) return bad; break;
        case kCredential: type = Rx::Credential; if (n != kCredentialMsgLen) return bad; break;
        case kDrain: type = Rx::Drain; if (n != kDrainLen) return bad; break;
        default: return bad;
    }
    // Exact length passed; now the MAC (constant time), then the counter range. The replay window is the caller's.
    const std::size_t mac_at = n - kMacLen;
    const auto expect = mac16(down.down, p, mac_at);
    if (!ct_equal(expect.data(), p + mac_at, kMacLen)) return bad;
    const std::uint64_t counter = get_u64(p + 2);
    if (counter >= kMaxCounter) return bad;

    Incoming in;
    in.type = type;
    in.relay_counter = counter;
    const std::uint8_t* f = p + kSealedPrefix;
    switch (type) {
        case Rx::Deliver:
            in.from = f[0];
            in.sender_counter = get_u64(f + 1);
            in.body.assign(f + 9, p + mac_at);
            break;
        case Rx::Peer:
            in.slot = f[0];
            in.event = f[1];
            in.key_hash = take<32>(f + 2);
            break;
        case Rx::Gone: in.reason = f[0]; break;
        case Rx::Rebound: in.conn = take<16>(f); break;
        case Rx::Credential: {
            const Bytes cred(f, f + kCredentialLen), roster(f + kCredentialLen, f + kCredentialLen + kRosterLen);
            if (!parse_credential(cred, roster, in.credential)) return bad;
            break;
        }
        case Rx::Drain: in.seconds = std::uint16_t((f[0] << 8) | f[1]); break;
        default: break;  // KeepAck carries nothing
    }
    return in;
}

Incoming parse_welcome(const std::uint8_t* p, std::size_t n, const Id16& cookie, const Id16& ticket, const Key32& client_eph_secret,
                       const Key32& client_eph_pub) {
    Incoming bad;
    if (p == nullptr || n != kWelcomeLen || p[0] != kVersion || p[1] != kWelcome) return bad;
    const Id16 conn = take<16>(p + 2);
    const std::uint8_t slot = p[18];
    const Key32 relay_eph = take<32>(p + 19);
    Keys keys;
    if (!derive_keys(client_eph_secret, relay_eph, cookie, ticket, client_eph_pub, conn, slot, keys)) return bad;
    const auto expect = mac16(keys.down, p, kWelcomeMacAt);
    if (!ct_equal(expect.data(), p + kWelcomeMacAt, kMacLen)) return bad;
    Incoming in;
    in.type = Rx::Welcome;
    in.conn = conn;
    in.slot = slot;
    in.keys = keys;
    return in;
}

// ---- section 3.5 ----

namespace {
constexpr std::uint64_t kWindow = 1024;
constexpr std::uint64_t kMaxJump = std::uint64_t(1) << 20;
}  // namespace

ReplayWindow::ReplayWindow() { bits_[0] |= 1; }  // counter 0 is taken: counters start at 1

bool ReplayWindow::accept(std::uint64_t counter) {
    if (counter >= kMaxCounter) return false;
    auto pos = [](std::uint64_t c) { return std::size_t(c % kWindow); };
    auto get = [&](std::uint64_t c) { return (bits_[pos(c) / 64] >> (pos(c) % 64)) & 1; };
    auto set = [&](std::uint64_t c, bool on) {
        const std::uint64_t m = std::uint64_t(1) << (pos(c) % 64);
        if (on) bits_[pos(c) / 64] |= m;
        else bits_[pos(c) / 64] &= ~m;
    };
    if (counter > top_) {
        const std::uint64_t d = counter - top_;
        if (d > kMaxJump) return false;
        if (d >= kWindow) bits_.fill(0);
        else
            for (std::uint64_t c = top_ + 1; c < counter; c++) set(c, false);
        set(counter, true);
        top_ = counter;
        return true;
    }
    if (top_ - counter >= kWindow || get(counter)) return false;
    set(counter, true);
    return true;
}

}  // namespace skyonline
