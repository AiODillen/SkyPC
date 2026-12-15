#include "skyonline/crypto.hpp"

#include <sodium.h>

namespace skyonline {

namespace {

// libsodium wants a valid pointer even for a length of 0.
const std::uint8_t* ptr(const Bytes& b) {
    static const std::uint8_t none = 0;
    return b.empty() ? &none : b.data();
}

}  // namespace

bool crypto_init() {
    static const bool ok = sodium_init() >= 0;  // (a function-local static: thread-safe, run once)
    return ok;
}

Bytes sha256(const Bytes& data) {
    crypto_init();
    Bytes out(crypto_hash_sha256_BYTES);
    crypto_hash_sha256(out.data(), ptr(data), data.size());
    return out;
}

std::array<std::uint8_t, 32> sha256_32(const std::uint8_t* data, std::size_t n) {
    crypto_init();
    static const std::uint8_t none = 0;
    std::array<std::uint8_t, 32> out{};
    crypto_hash_sha256(out.data(), data ? data : &none, n);
    return out;
}

std::array<std::uint8_t, 32> hmac_sha256(const Bytes& key, const Bytes& msg) {
    crypto_init();
    std::array<std::uint8_t, 32> out{};
    crypto_auth_hmacsha256_state st;  // (the streaming form takes a key of any length; the one-shot wants exactly 32)
    crypto_auth_hmacsha256_init(&st, ptr(key), key.size());
    crypto_auth_hmacsha256_update(&st, ptr(msg), msg.size());
    crypto_auth_hmacsha256_final(&st, out.data());
    sodium_memzero(&st, sizeof st);
    return out;
}

Ed25519Keys ed25519_from_seed(const std::array<std::uint8_t, 32>& seed) {
    crypto_init();
    Ed25519Keys k;
    crypto_sign_seed_keypair(k.pub.data(), k.secret.data(), seed.data());
    return k;
}

Ed25519Keys ed25519_generate() {
    crypto_init();
    Ed25519Keys k;
    crypto_sign_keypair(k.pub.data(), k.secret.data());
    return k;
}

std::array<std::uint8_t, 64> ed25519_sign(const Ed25519Keys& keys, const Bytes& msg) {
    crypto_init();
    std::array<std::uint8_t, 64> sig{};
    crypto_sign_detached(sig.data(), nullptr, ptr(msg), msg.size(), keys.secret.data());
    return sig;
}

bool ed25519_verify(const std::array<std::uint8_t, 32>& pub, const Bytes& msg, const std::array<std::uint8_t, 64>& sig) {
    crypto_init();
    // crypto_sign_verify_detached (libsodium >= 1.0.16) is the strict form: it refuses a small-order R or public key, an
    // S that is not reduced mod L, and a non-canonical public key encoding.
    return crypto_sign_verify_detached(sig.data(), ptr(msg), msg.size(), pub.data()) == 0;
}

std::array<std::uint8_t, 32> x25519_public(const std::array<std::uint8_t, 32>& secret) {
    crypto_init();
    std::array<std::uint8_t, 32> pub{};
    crypto_scalarmult_curve25519_base(pub.data(), secret.data());
    return pub;
}

bool x25519_shared(const std::array<std::uint8_t, 32>& secret, const std::array<std::uint8_t, 32>& other_pub,
                   std::array<std::uint8_t, 32>& out) {
    crypto_init();
    // (libsodium returns -1 for an all-zero result; the explicit test keeps the rule independent of that)
    const int rc = crypto_scalarmult_curve25519(out.data(), secret.data(), other_pub.data());
    if (rc != 0 || sodium_is_zero(out.data(), out.size())) {
        sodium_memzero(out.data(), out.size());
        return false;
    }
    return true;
}

Bytes seal_box(const Bytes& msg, const std::array<std::uint8_t, 32>& to_pub) {
    crypto_init();
    Bytes out(msg.size() + crypto_box_SEALBYTES);
    crypto_box_seal(out.data(), ptr(msg), msg.size(), to_pub.data());
    return out;
}

bool open_seal(const Bytes& sealed, const std::array<std::uint8_t, 32>& pub, const std::array<std::uint8_t, 32>& secret,
               Bytes& out) {
    crypto_init();
    out.clear();
    if (sealed.size() < crypto_box_SEALBYTES) return false;
    Bytes plain(sealed.size() - crypto_box_SEALBYTES);
    if (crypto_box_seal_open(plain.data(), sealed.data(), sealed.size(), pub.data(), secret.data()) != 0) return false;
    out = std::move(plain);
    return true;
}

Bytes aead_seal(const std::array<std::uint8_t, 32>& key, const std::array<std::uint8_t, 24>& nonce, const Bytes& ad,
                const Bytes& plaintext) {
    crypto_init();
    Bytes out(plaintext.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES);
    unsigned long long clen = 0;
    crypto_aead_xchacha20poly1305_ietf_encrypt(out.data(), &clen, ptr(plaintext), plaintext.size(), ptr(ad), ad.size(),
                                               nullptr, nonce.data(), key.data());
    out.resize(std::size_t(clen));
    return out;
}

bool aead_open(const std::array<std::uint8_t, 32>& key, const std::array<std::uint8_t, 24>& nonce, const Bytes& ad,
               const Bytes& ciphertext, Bytes& out) {
    crypto_init();
    out.clear();
    if (ciphertext.size() < crypto_aead_xchacha20poly1305_ietf_ABYTES) return false;
    Bytes plain(ciphertext.size() - crypto_aead_xchacha20poly1305_ietf_ABYTES);
    unsigned long long mlen = 0;
    if (crypto_aead_xchacha20poly1305_ietf_decrypt(plain.data(), &mlen, nullptr, ciphertext.data(), ciphertext.size(),
                                                   ptr(ad), ad.size(), nonce.data(), key.data()) != 0)
        return false;
    plain.resize(std::size_t(mlen));
    out = std::move(plain);
    return true;
}

void random_bytes(std::uint8_t* out, std::size_t n) {
    crypto_init();
    if (n) randombytes_buf(out, n);
}

bool ct_equal(const std::uint8_t* a, const std::uint8_t* b, std::size_t n) {
    crypto_init();
    return sodium_memcmp(a, b, n) == 0;
}

}  // namespace skyonline
