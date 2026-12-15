#include "skyonline/crypto.hpp"

#include <sodium.h>

#include <cstdio>
#include <cstdlib>

namespace skyonline {

namespace {

// libsodium wants a valid pointer even for a length of 0.
const std::uint8_t* ptr(const Bytes& b) {
    static const std::uint8_t none = 0;
    return b.empty() ? &none : b.data();
}

// A libsodium failure that cannot come from the caller's input (no random source, a signing or encryption call that
// reports an error) means the process cannot be trusted with keys: stop at once instead of carrying on with a
// zeroed key, signature or ciphertext. Never prints key material.
[[noreturn]] void fatal(const char* what) {
    std::fprintf(stderr, "skyonline: libsodium failure: %s\n", what);
    std::abort();
}

void require(int rc, const char* what) {
    if (rc != 0) fatal(what);
}

}  // namespace

bool crypto_init() {
    static const bool ok = sodium_init() >= 0;  // (a function-local static: thread-safe, run once)
    return ok;
}

namespace {

// Every function below starts here: using libsodium before a successful sodium_init (or after a failed one) is a bug.
void ready() {
    if (!crypto_init()) fatal("sodium_init failed");
}

}  // namespace

Bytes sha256(const Bytes& data) {
    ready();
    Bytes out(crypto_hash_sha256_BYTES);
    crypto_hash_sha256(out.data(), ptr(data), data.size());
    return out;
}

std::array<std::uint8_t, 32> sha256_32(const std::uint8_t* data, std::size_t n) {
    ready();
    static const std::uint8_t none = 0;
    std::array<std::uint8_t, 32> out{};
    crypto_hash_sha256(out.data(), data ? data : &none, n);
    return out;
}

Sha256Stream::Sha256Stream() {
    static_assert(sizeof(crypto_hash_sha256_state) <= sizeof(state_), "state_ is too small");
    static_assert(alignof(crypto_hash_sha256_state) <= 8, "state_ is not aligned enough");
    ready();
    crypto_hash_sha256_init(reinterpret_cast<crypto_hash_sha256_state*>(state_));
}

void Sha256Stream::update(const std::uint8_t* data, std::size_t n) {
    static const std::uint8_t none = 0;
    crypto_hash_sha256_update(reinterpret_cast<crypto_hash_sha256_state*>(state_), data ? data : &none, n);
}

std::array<std::uint8_t, 32> Sha256Stream::final() {
    std::array<std::uint8_t, 32> out{};
    crypto_hash_sha256_final(reinterpret_cast<crypto_hash_sha256_state*>(state_), out.data());
    return out;
}

std::array<std::uint8_t, 32> hmac_sha256(const Bytes& key, const Bytes& msg) {
    ready();
    std::array<std::uint8_t, 32> out{};
    crypto_auth_hmacsha256_state st;  // (the streaming form takes a key of any length; the one-shot wants exactly 32)
    crypto_auth_hmacsha256_init(&st, ptr(key), key.size());
    crypto_auth_hmacsha256_update(&st, ptr(msg), msg.size());
    crypto_auth_hmacsha256_final(&st, out.data());
    sodium_memzero(&st, sizeof st);
    return out;
}

Ed25519Keys ed25519_from_seed(const std::array<std::uint8_t, 32>& seed) {
    ready();
    Ed25519Keys k;
    require(crypto_sign_seed_keypair(k.pub.data(), k.secret.data(), seed.data()), "ed25519 seed keypair");
    return k;
}

Ed25519Keys ed25519_generate() {
    ready();
    Ed25519Keys k;
    require(crypto_sign_keypair(k.pub.data(), k.secret.data()), "ed25519 keypair");
    return k;
}

std::array<std::uint8_t, 64> ed25519_sign(const Ed25519Keys& keys, const Bytes& msg) {
    ready();
    std::array<std::uint8_t, 64> sig{};
    require(crypto_sign_detached(sig.data(), nullptr, ptr(msg), msg.size(), keys.secret.data()), "ed25519 sign");
    return sig;
}

bool ed25519_verify(const std::array<std::uint8_t, 32>& pub, const Bytes& msg, const std::array<std::uint8_t, 64>& sig) {
    ready();
    // crypto_sign_verify_detached (libsodium >= 1.0.16) is the strict form: it refuses a small-order R or public key, an
    // S that is not reduced mod L, and a non-canonical public key encoding.
    return crypto_sign_verify_detached(sig.data(), ptr(msg), msg.size(), pub.data()) == 0;
}

std::array<std::uint8_t, 32> x25519_public(const std::array<std::uint8_t, 32>& secret) {
    ready();
    std::array<std::uint8_t, 32> pub{};
    require(crypto_scalarmult_curve25519_base(pub.data(), secret.data()), "x25519 public key");
    return pub;
}

bool x25519_shared(const std::array<std::uint8_t, 32>& secret, const std::array<std::uint8_t, 32>& other_pub,
                   std::array<std::uint8_t, 32>& out) {
    ready();
    // (libsodium returns -1 for an all-zero result; the explicit test keeps the rule independent of that)
    const int rc = crypto_scalarmult_curve25519(out.data(), secret.data(), other_pub.data());
    if (rc != 0 || sodium_is_zero(out.data(), out.size())) {
        sodium_memzero(out.data(), out.size());
        return false;
    }
    return true;
}

Bytes seal_box(const Bytes& msg, const std::array<std::uint8_t, 32>& to_pub) {
    ready();
    Bytes out(msg.size() + crypto_box_SEALBYTES);
    // libsodium fails when the shared point is all zero (a small-order recipient key, which a guest can name in its KEYX):
    // then `out` holds a valid-looking ephemeral key and zeros, so it must not leave this function.
    if (crypto_box_seal(out.data(), ptr(msg), msg.size(), to_pub.data()) != 0) return {};
    return out;
}

bool open_seal(const Bytes& sealed, const std::array<std::uint8_t, 32>& pub, const std::array<std::uint8_t, 32>& secret,
               Bytes& out) {
    ready();
    out.clear();
    if (sealed.size() < crypto_box_SEALBYTES) return false;
    Bytes plain(sealed.size() - crypto_box_SEALBYTES);
    if (crypto_box_seal_open(plain.data(), sealed.data(), sealed.size(), pub.data(), secret.data()) != 0) {
        sodium_memzero(plain.data(), plain.size());
        return false;
    }
    out = std::move(plain);
    return true;
}

Bytes aead_seal(const std::array<std::uint8_t, 32>& key, const std::array<std::uint8_t, 24>& nonce, const Bytes& ad,
                const Bytes& plaintext) {
    ready();
    Bytes out(plaintext.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES);
    unsigned long long clen = 0;
    require(crypto_aead_xchacha20poly1305_ietf_encrypt(out.data(), &clen, ptr(plaintext), plaintext.size(), ptr(ad),
                                                       ad.size(), nullptr, nonce.data(), key.data()),
            "xchacha20poly1305 encrypt");
    out.resize(std::size_t(clen));
    return out;
}

bool aead_open(const std::array<std::uint8_t, 32>& key, const std::array<std::uint8_t, 24>& nonce, const Bytes& ad,
               const Bytes& ciphertext, Bytes& out) {
    ready();
    out.clear();
    if (ciphertext.size() < crypto_aead_xchacha20poly1305_ietf_ABYTES) return false;
    Bytes plain(ciphertext.size() - crypto_aead_xchacha20poly1305_ietf_ABYTES);
    unsigned long long mlen = 0;
    if (crypto_aead_xchacha20poly1305_ietf_decrypt(plain.data(), &mlen, nullptr, ciphertext.data(), ciphertext.size(),
                                                   ptr(ad), ad.size(), nonce.data(), key.data()) != 0) {
        sodium_memzero(plain.data(), plain.size());
        return false;
    }
    plain.resize(std::size_t(mlen));
    out = std::move(plain);
    return true;
}

void random_bytes(std::uint8_t* out, std::size_t n) {
    ready();
    if (n) randombytes_buf(out, n);
}

bool ct_equal(const std::uint8_t* a, const std::uint8_t* b, std::size_t n) {
    ready();
    return sodium_memcmp(a, b, n) == 0;
}

}  // namespace skyonline
