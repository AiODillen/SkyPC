// Typed wrappers over libsodium for the online client: the only place the game touches a crypto library. Everything is
// pure (no sockets, no files, no clock); the byte layouts and labels built on top of it are in wire.hpp and e2e.hpp,
// from docs/superpowers/specs/online-wire.md. Never log what goes through here: keys, secrets and session keys.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace skyonline {

using Bytes = std::vector<std::uint8_t>;

// Initialises libsodium (once, thread-safe; later calls return the first result). False: it could not (no random
// source): the client must refuse to go online. Every other function here aborts the process (message on stderr, no key
// material) if it is used after a failed init, and likewise if libsodium reports an error that the caller's input cannot
// cause (signing, key generation, encryption): a zeroed signature or ciphertext must never reach the wire. Failures that
// the input can cause are returned: ed25519_verify, x25519_shared, seal_box (empty), open_seal and aead_open.
bool crypto_init();

// SHA-256 and HMAC-SHA-256 (any key length; an empty key or message is allowed).
Bytes sha256(const Bytes& data);
std::array<std::uint8_t, 32> sha256_32(const std::uint8_t* data, std::size_t n);
std::array<std::uint8_t, 32> hmac_sha256(const Bytes& key, const Bytes& msg);

// SHA-256 over pieces, for hot loops (the registration proof of work): a copyable state, no allocation. Copy a state that has
// absorbed a common prefix, then update/final the copy.
class Sha256Stream {
public:
    Sha256Stream();
    void update(const std::uint8_t* data, std::size_t n);
    std::array<std::uint8_t, 32> final();  // the state is spent afterwards (copy it first to go on)

private:
    alignas(8) unsigned char state_[128];  // a crypto_hash_sha256_state (104 bytes); checked in crypto.cpp
};

// Ed25519 (RFC 8032). `secret` is libsodium's form: seed (32 bytes) followed by the public key (32 bytes).
struct Ed25519Keys {
    std::array<std::uint8_t, 32> pub{};
    std::array<std::uint8_t, 64> secret{};
};
Ed25519Keys ed25519_from_seed(const std::array<std::uint8_t, 32>& seed);
Ed25519Keys ed25519_generate();
std::array<std::uint8_t, 64> ed25519_sign(const Ed25519Keys& keys, const Bytes& msg);
// Strict verification, as the server does (`verify_strict`): libsodium refuses a small-order public key, a small-order
// R, a non-canonical S and a public key whose encoding is not canonical (y >= p). test_online_crypto asserts each (its
// non-canonical keys are y = p + 1 and y = p + 3).
bool ed25519_verify(const std::array<std::uint8_t, 32>& pub, const Bytes& msg, const std::array<std::uint8_t, 64>& sig);

// X25519 (RFC 7748; scalars are clamped by libsodium). x25519_shared is false, and `out` is zeroed, when the result is
// all zero (a small-order peer key).
std::array<std::uint8_t, 32> x25519_public(const std::array<std::uint8_t, 32>& secret);
bool x25519_shared(const std::array<std::uint8_t, 32>& secret, const std::array<std::uint8_t, 32>& other_pub,
                   std::array<std::uint8_t, 32>& out);

// libsodium sealed box (crypto_box_seal): the result is msg.size() + 48 bytes, or EMPTY when libsodium refuses the
// recipient key (a small-order X25519 key, e.g. all zero, which a guest can put in its KEYX): check `.empty()` before
// sending anything. open_seal is false, with `out` emptied, for a box that is short, damaged or sealed to another key.
Bytes seal_box(const Bytes& msg, const std::array<std::uint8_t, 32>& to_pub);
bool open_seal(const Bytes& sealed, const std::array<std::uint8_t, 32>& pub, const std::array<std::uint8_t, 32>& secret,
               Bytes& out);

// XChaCha20-Poly1305 (IETF construction): the ciphertext is plaintext.size() + 16 bytes (tag last). aead_open is false,
// with `out` emptied, when anything (key, nonce, AD, ciphertext) differs or the input is shorter than a tag.
Bytes aead_seal(const std::array<std::uint8_t, 32>& key, const std::array<std::uint8_t, 24>& nonce, const Bytes& ad,
                const Bytes& plaintext);
bool aead_open(const std::array<std::uint8_t, 32>& key, const std::array<std::uint8_t, 24>& nonce, const Bytes& ad,
               const Bytes& ciphertext, Bytes& out);

// libsodium's random generator, and a comparison whose time does not depend on where the bytes differ (every MAC, tag
// and key hash check uses this, never memcmp).
void random_bytes(std::uint8_t* out, std::size_t n);
bool ct_equal(const std::uint8_t* a, const std::uint8_t* b, std::size_t n);

}  // namespace skyonline
