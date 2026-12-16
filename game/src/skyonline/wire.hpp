// Byte layouts of the online client, from docs/superpowers/specs/online-wire.md sections 2.2, 3 and 4: the canonical string of a
// signed HTTP request, the datagrams of the UDP relay (builders and exact-length parsers), the relay key schedule, the replay
// window and the resume credential. Pure functions: no sockets, no clock, no globals. Every parser reads only what its length
// argument allows, never throws, and answers Rx::Bad (an Incoming with nothing in it) for anything malformed; a caller acts on
// nothing but a non-Bad result. Builders return an EMPTY buffer when an argument has the wrong size or a counter is not below
// 2^40: check `.empty()` before sending. Never log what goes through here: keys, tickets and credentials.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "skyonline/crypto.hpp"

namespace skyonline {

using Id16 = std::array<std::uint8_t, 16>;    // cookie, ticket, connection id, nonce of a signed request
using Key32 = std::array<std::uint8_t, 32>;   // X25519 keys, MAC keys, key hashes
using KeyId8 = std::array<std::uint8_t, 8>;

// Sizes and limits of section 3 (the exact lengths the parsers insist on).
constexpr std::size_t kMaxDatagram = 1200;
constexpr std::size_t kHelloLen = 64, kJoinLen = 248, kResumeLen = 551;
constexpr std::size_t kCredentialLen = 48, kRosterLen = 100, kKickedLen = 257, kKickedMax = 8;
constexpr std::size_t kMacLen = 16;
constexpr std::size_t kMaxBody = kMaxDatagram - 43;  // 1157: the biggest DATA body
constexpr std::uint64_t kMaxCounter = std::uint64_t(1) << 40;
constexpr std::uint8_t kToAll = 0xFF;  // DATA `to` of the host: every guest
constexpr std::uint8_t kVersion = 0x01;     // first byte of every relay datagram
constexpr std::uint8_t kTypeWelcome = 0x04, kTypePeer = 0x0C;  // the two types a client reads before it has keys
constexpr std::size_t kPeerLen = 60;        // a PEER datagram's exact length (3.2)

// ---- section 2.2: signed requests ----

// The bytes a request signs: "SKYPC-REQ\0" 0x01, length-prefixed audience, method and path_and_query (u64 big endian), SHA-256
// of the body (of nothing for no body), ts_ms, the nonce and the key id.
Bytes canonical_request(const std::string& audience, const std::string& method, const std::string& path_and_query, const Bytes& body,
                        std::uint64_t ts_ms, const Id16& nonce, const KeyId8& key_id);

// Section 1: the key id is the first 8 bytes of SHA-256(public key), the key hash is all 32.
KeyId8 key_id_of(const Key32& pub);
Key32 key_hash_of(const Key32& pub);

// ---- section 3.3: key schedule ----

struct Keys {
    Key32 up{};    // label 0x01: the client's MACs
    Key32 down{};  // label 0x02: WELCOME and every sealed message
};

// X25519 of the client's ephemeral secret and the relay's ephemeral public key, then the KDF of 3.3. `ticket` is the JOIN's
// ticket, or the credential's MAC (resume_ticket) for a RESUME. False, with `out` zeroed, for an all-zero shared secret.
bool derive_keys(const Key32& client_eph_secret, const Key32& relay_eph_pub, const Id16& cookie, const Id16& ticket,
                 const Key32& client_eph_pub, const Id16& conn, std::uint8_t slot, Keys& out);

// The bytes JOIN and RESUME sign (the signing key itself is not part of them).
Bytes join_signed_bytes(const Id16& cookie, const Id16& ticket, const Key32& client_eph_pub);
Bytes resume_signed_bytes(const Id16& cookie, const Bytes& credential48, const Key32& client_eph_pub, const Bytes& roster100,
                          const Bytes& kicked257);

// ---- section 4: credentials ----

struct Credential {
    Bytes bytes48;    // as the relay sent it (the MAC is the relay's: the client cannot check it, only keep and return it)
    Bytes roster100;
    std::uint64_t expiry_ms = 0;  // bytes 8..16
    std::uint8_t slot = 0;        // byte 1: 0 is the host
    bool listing = false;         // flags bit 0
    // Keep only the newest: the highest expiry. An equal expiry counts as newer (the later answer carries the later roster).
    bool newer_than(const Credential& other) const { return expiry_ms >= other.expiry_ms; }
};
// Reads the fields of a credential and its roster; false (and `out` untouched) unless the sizes are 48 and 100 and the version
// byte is 1.
bool parse_credential(const Bytes& bytes48, const Bytes& roster100, Credential& out);
// The KDF `ticket` of a RESUME: the credential's last 16 bytes (zero for a credential of the wrong size).
Id16 resume_ticket(const Bytes& credential48);
// The 257 bytes of a RESUME's kicked list: the newest 8 hashes (the last ones), count first, zero padded.
Bytes kicked_list(const std::vector<Key32>& hashes);

// ---- section 3.1: client to relay ----

Bytes hello();  // 64 bytes
// 248 bytes, signed by `ed_keys` over join_signed_bytes.
Bytes join(const Id16& cookie, const Id16& ticket, const Ed25519Keys& ed_keys, const Key32& client_eph_pub);
// 551 bytes, signed over resume_signed_bytes. A guest passes 100 and 257 zero bytes.
Bytes resume(const Id16& cookie, const Bytes& credential48, const Ed25519Keys& ed_keys, const Key32& client_eph_pub,
             const Bytes& roster100, const Bytes& kicked257);

// Member messages, each ending in HMAC-SHA256(up key, every byte before it) cut to 16 bytes. `counter` starts at 1, counts every
// member message of the connection, and stays below 2^40.
Bytes data(const Id16& conn, std::uint64_t counter, std::uint8_t to, const Bytes& body, const Key32& up_key);  // 43 + n, n <= 1157
Bytes keep(const Id16& conn, std::uint64_t counter, const Key32& up_key);                                   // 42
Bytes leave(const Id16& conn, std::uint64_t counter, const Key32& up_key);                                  // 42
Bytes kick(const Id16& conn, std::uint64_t counter, std::uint8_t slot, const Key32& up_key);               // 43
Bytes transfer(const Id16& conn, std::uint64_t counter, const Key32& up_key);                               // 42
Bytes rebind(const Id16& conn, std::uint64_t counter, const Id16& cookie, const Key32& up_key);            // 58

// ---- section 3.2: relay to client ----

enum class Rx { Cookie, Refused, Welcome, Deliver, KeepAck, Peer, Gone, Rebound, Credential, Drain, Bad };

// What was parsed; only the fields of `type` mean anything.
struct Incoming {
    Rx type = Rx::Bad;
    std::uint64_t relay_counter = 0;       // every sealed type: still to pass the ReplayWindow
    Id16 cookie{};                         // Cookie
    Id16 conn{};                           // Welcome, Rebound
    std::uint8_t slot = 0;                 // Welcome (own slot), Peer (the member's slot)
    Keys keys;                             // Welcome: the derived up and down keys
    std::uint8_t from = 0;                 // Deliver: the sender's slot
    std::uint64_t sender_counter = 0;      // Deliver: the DATA counter of the sender
    Bytes body;                            // Deliver
    std::uint8_t event = 0;                // Peer: 1 joined, 2 left, 3 kicked, 4 idle, 5 replaced
    Key32 key_hash{};                      // Peer
    std::uint8_t reason = 0;               // Gone: 2 left, 3 kicked, 4 idle, 5 replaced, 6 closed, 7 restart
    Credential credential;                 // Credential
    std::uint16_t seconds = 0;             // Drain
};

// COOKIE (18 bytes) and REFUSED (2): hints only, nothing authenticates them. Anything else, including a sealed type, is Bad.
Incoming parse_unsealed(const std::uint8_t* p, std::size_t n);
// DELIVER, KEEP_ACK, PEER, GONE, REBOUND, CREDENTIAL, DRAIN: Bad unless the length is exact for the type, the MAC under
// `down.down` verifies (constant time) and the relay counter is below 2^40. The counter is NOT checked for replay here: the
// caller runs `ReplayWindow::accept(relay_counter)` on a non-Bad result and drops the datagram when it says no.
Incoming parse_sealed(const std::uint8_t* p, std::size_t n, const Keys& down);
// A WELCOME for the JOIN or RESUME the client sent (its cookie, `ticket` as for derive_keys, its ephemeral pair): length 67,
// X25519 with the relay's key, key schedule and the MAC under the new down key all pass, else Bad (keep waiting: forged or
// blind). On success `conn`, `slot` and `keys` are set.
Incoming parse_welcome(const std::uint8_t* p, std::size_t n, const Id16& cookie, const Id16& ticket, const Key32& client_eph_secret,
                       const Key32& client_eph_pub);

// ---- section 3.5: counters ----

// The client's check of the relay's counters (and what the relay does with ours): once each, at most 1023 below the highest seen,
// at most 2^20 above it (the first packet too), strictly below 2^40. 0 is never accepted (counters start at 1).
class ReplayWindow {
public:
    ReplayWindow();
    bool accept(std::uint64_t counter);

private:
    std::uint64_t top_ = 0;
    std::array<std::uint64_t, 16> bits_{};  // 1024 counters, position = counter % 1024
};

}  // namespace skyonline
