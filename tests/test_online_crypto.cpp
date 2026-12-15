// Online client crypto wrappers (game/src/skyonline/crypto.cpp, over libsodium) against the vectors of
// docs/superpowers/specs/online-wire.md section 8, plus the strict-verify and refusal cases the wire doc requires.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

#include "skyonline/crypto.hpp"
#include "skyonline/env.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace skyonline;

namespace {

int nibble(char c) { return c >= 'a' ? c - 'a' + 10 : c - '0'; }

Bytes hex(const std::string& s) {
    Bytes out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(std::uint8_t(nibble(s[i]) * 16 + nibble(s[i + 1])));
    return out;
}

template <size_t N>
std::array<std::uint8_t, N> hexa(const std::string& s) {
    const Bytes b = hex(s);
    std::array<std::uint8_t, N> a{};
    CHECK(b.size() == N);
    if (b.size() == N) std::memcpy(a.data(), b.data(), N);
    return a;
}

template <size_t N>
std::array<std::uint8_t, N> filled(std::uint8_t v) {
    std::array<std::uint8_t, N> a;
    a.fill(v);
    return a;
}

template <size_t N>
bool is(const std::array<std::uint8_t, N>& a, const std::string& h) {
    return Bytes(a.begin(), a.end()) == hex(h);
}

std::array<std::uint8_t, 32> seed_00_1f() {
    std::array<std::uint8_t, 32> s;
    for (size_t i = 0; i < 32; i++) s[i] = std::uint8_t(i);
    return s;
}

// A fake clock and generator: the defaults of env.hpp are real, and tests of later modules replace them.
struct FakeClock : Clock {
    std::uint64_t t = 1000;
    std::uint64_t slept = 0;
    std::uint64_t now_ms() const override { return t; }
    void sleep_ms(std::uint64_t ms) override { slept += ms; t += ms; }
};

struct CountingRng : Rng {
    void bytes(std::uint8_t* p, std::size_t n) override {
        for (std::size_t i = 0; i < n; i++) p[i] = std::uint8_t(next++);
    }
    unsigned next = 7;
};

}  // namespace

int main() {
    CHECK(crypto_init());
    CHECK(crypto_init());  // idempotent

    // ---- section 1 and 8: identity key, key hash ----
    const Ed25519Keys keys = ed25519_from_seed(seed_00_1f());
    CHECK(is(keys.pub, "03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8"));
    // libsodium's secret key is seed || public
    CHECK(std::memcmp(keys.secret.data(), seed_00_1f().data(), 32) == 0);
    CHECK(std::memcmp(keys.secret.data() + 32, keys.pub.data(), 32) == 0);
    {
        const auto h = sha256_32(keys.pub.data(), keys.pub.size());
        CHECK(is(h, "56475aa75463474c0285df5dbf2bcab73da651358839e9b77481b2eab107708c"));  // key_hash; key_id is its first 8 bytes
    }

    // ---- SHA-256, HMAC-SHA-256 ----
    CHECK(sha256(Bytes{}) == hex("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    CHECK(sha256(hex("616263")) == hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));  // "abc"
    {
        const std::string body = "{\"tag\":\"Misty#1234\"}";
        const Bytes b(body.begin(), body.end());
        CHECK(sha256(b) == hex("4554ac9c0ad7dcb783d976426b6685540cf392ab67f036893218617cd6b2d355"));  // http.body_sha256
        const auto h = sha256_32(b.data(), b.size());
        CHECK(is(h, "4554ac9c0ad7dcb783d976426b6685540cf392ab67f036893218617cd6b2d355"));
    }
    {
        // RFC 4231 test case 2 (short key "Jefe") and 6 (key longer than the block: 131 x aa)
        const std::string k = "Jefe", m = "what do ya want for nothing?";
        CHECK(is(hmac_sha256(Bytes(k.begin(), k.end()), Bytes(m.begin(), m.end())),
                 "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
        const std::string m6 = "Test Using Larger Than Block-Size Key - Hash Key First";
        CHECK(is(hmac_sha256(Bytes(131, 0xaa), Bytes(m6.begin(), m6.end())),
                 "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));
        // an empty key and an empty message are allowed
        CHECK(hmac_sha256(Bytes{}, Bytes{}).size() == 32);
    }

    // ---- section 8: signed request ----
    const Bytes canonical = hex(
        "534b5950432d524551000100000000000000116f6e6c696e652e736b7970632e746573740000000000000004504f535400000000000000132f76"
        "312f667269656e64732f726571756573744554ac9c0ad7dcb783d976426b6685540cf392ab67f036893218617cd6b2d355000001a3185c500000"
        "0102030405060708090a0b0c0d0e0f56475aa75463474c");
    const auto http_sig = hexa<64>(
        "96833d3ac1ce60291b74f4df9a8e46fceeecd18c450b9d5399e51fdbfc506d3ea02deef67329eb1ec9c702299e9c7966f62a1c6ab66eef3d3840d8"
        "47b46fce0e");
    {
        const auto sig = ed25519_sign(keys, canonical);
        CHECK(sig == http_sig);
        CHECK(ed25519_verify(keys.pub, canonical, sig));
        // a flipped bit anywhere in the signature or the message is refused
        for (size_t i = 0; i < 64; i += 7) {
            auto bad = sig;
            bad[i] ^= 0x01;
            CHECK(!ed25519_verify(keys.pub, canonical, bad));
        }
        auto bad_msg = canonical;
        bad_msg[3] ^= 0x80;
        CHECK(!ed25519_verify(keys.pub, bad_msg, sig));
        // a different key does not verify
        CHECK(!ed25519_verify(ed25519_from_seed(filled<32>(9)).pub, canonical, sig));
    }

    // ---- verify_strict: small-order keys, non-canonical S, small-order R ----
    {
        std::array<std::uint8_t, 32> zero_pub{};  // the identity point: a small-order key
        CHECK(!ed25519_verify(zero_pub, canonical, http_sig));
        // the all-zero key with an all-zero signature is the classic forgery of non-strict verifiers
        CHECK(!ed25519_verify(zero_pub, canonical, std::array<std::uint8_t, 64>{}));
        // order-2 point (0, -1): y = p - 1 = ec ff .. ff 7f
        auto order2 = filled<32>(0xff);
        order2[0] = 0xec;
        order2[31] = 0x7f;
        CHECK(!ed25519_verify(order2, canonical, http_sig));
        // a small-order R (identity: 01 00 ..) with a real key: refused
        auto small_r = http_sig;
        std::memset(small_r.data(), 0, 32);
        small_r[0] = 1;
        CHECK(!ed25519_verify(keys.pub, canonical, small_r));
        // a non-canonical public key encoding: y = p + 1 (ec ff .. ff 7f + 1 = ee ff .. ff 7f) is the identity again
        // (small-order, too), and y = p + 3 is y = 3 written past the field modulus; both are refused
        auto noncanon = filled<32>(0xff);
        noncanon[0] = 0xee;
        noncanon[31] = 0x7f;
        CHECK(!ed25519_verify(noncanon, canonical, http_sig));
        noncanon[0] = 0xf0;  // p + 3 (p = ed ff .. ff 7f)
        CHECK(!ed25519_verify(noncanon, canonical, http_sig));
        // S + L (the group order) is the same scalar but not canonical: refused
        static const std::uint8_t L[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                                           0xa2, 0xde, 0xf9, 0xde, 0x14, 0,    0,    0,    0,    0,    0,
                                           0,    0,    0,    0,    0,    0,    0,    0,    0,    0x10};
        auto malleable = http_sig;
        unsigned carry = 0;
        for (size_t i = 0; i < 32; i++) {
            const unsigned v = unsigned(malleable[32 + i]) + L[i] + carry;
            malleable[32 + i] = std::uint8_t(v);
            carry = v >> 8;
        }
        CHECK(carry == 0);  // S < 2^252 + 2^252 stays inside 32 bytes
        CHECK(!ed25519_verify(keys.pub, canonical, malleable));
    }

    // ---- generated keys: fresh and usable ----
    {
        const Ed25519Keys a = ed25519_generate(), b = ed25519_generate();
        CHECK(a.pub != b.pub);
        const Bytes msg = hex("00112233");
        CHECK(ed25519_verify(a.pub, msg, ed25519_sign(a, msg)));
        CHECK(!ed25519_verify(b.pub, msg, ed25519_sign(a, msg)));
    }

    // ---- X25519: relay handshake vectors ----
    const auto client_secret = filled<32>(0x33);
    {
        const auto pub = x25519_public(client_secret);
        CHECK(is(pub, "7b0d47d93427f8311160781c7c733fd89f88970aef490d8aa0ee19a4cb8a1b14"));  // relay.client_eph
        const auto relay_eph = hexa<32>("ff2ee45601ec1b67310c7790404585ae697331eee1c1f8cf2419731c1fff3e6b");
        CHECK(x25519_public(filled<32>(0x44)) == relay_eph);
        std::array<std::uint8_t, 32> shared{};
        CHECK(x25519_shared(client_secret, relay_eph, shared));
        CHECK(is(shared, "3c528e9fd39731b15d10de8feb5f71d3f65b73c993581dedb03315a9ed177730"));  // relay.shared
        std::array<std::uint8_t, 32> shared2{};
        CHECK(x25519_shared(filled<32>(0x44), pub, shared2));
        CHECK(shared2 == shared);
    }
    {
        // an all-zero result (a small-order peer key) is refused, and the output is not left holding a secret
        std::array<std::uint8_t, 32> out = filled<32>(0x5a);
        CHECK(!x25519_shared(client_secret, std::array<std::uint8_t, 32>{}, out));
        CHECK(out == (std::array<std::uint8_t, 32>{}));
        // point of order 1 (y = 1) as well
        auto one = std::array<std::uint8_t, 32>{};
        one[0] = 1;
        CHECK(!x25519_shared(client_secret, one, out));
    }
    {
        // RFC 7748 section 6.1
        const auto alice = hexa<32>("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
        const auto bob = hexa<32>("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
        const auto alice_pub = x25519_public(alice), bob_pub = x25519_public(bob);
        CHECK(is(alice_pub, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"));
        CHECK(is(bob_pub, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"));
        std::array<std::uint8_t, 32> k1{}, k2{};
        CHECK(x25519_shared(alice, bob_pub, k1) && x25519_shared(bob, alice_pub, k2));
        CHECK(is(k1, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"));
        CHECK(k1 == k2);

        // ---- section 8: sealed box ----
        const Bytes sealed = hex(
            "14ca9e4d387bccf35746e0407daaacc6b28a4f8445ef5a5158894db983e24070dfdeccef2a7729f239606bdd0fc10c3e54451542fe9fe23f6344"
            "544a455e934d336d47de8af16ea809bdd4dba3ddaabd");
        CHECK(sealed.size() == 80);
        Bytes opened;
        CHECK(open_seal(sealed, bob_pub, bob, opened));
        const std::string expect = "session key here 32 bytes long!!";
        CHECK(opened == Bytes(expect.begin(), expect.end()));
        // wrong key, damaged box, truncated box: refused with an empty output
        Bytes junk{1, 2, 3};
        CHECK(!open_seal(sealed, alice_pub, alice, junk));
        CHECK(junk.empty());
        auto dam = sealed;
        dam[60] ^= 1;
        CHECK(!open_seal(dam, bob_pub, bob, opened));
        CHECK(!open_seal(Bytes(sealed.begin(), sealed.begin() + 47), bob_pub, bob, opened));
        CHECK(!open_seal(Bytes{}, bob_pub, bob, opened));

        // our own seal round trips (random ephemeral key: two seals of one message differ)
        const Bytes msg = hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
        const Bytes s1 = seal_box(msg, bob_pub), s2 = seal_box(msg, bob_pub);
        CHECK(s1.size() == msg.size() + 48);
        CHECK(s1 != s2);
        Bytes back;
        CHECK(open_seal(s1, bob_pub, bob, back) && back == msg);
        CHECK(!open_seal(s1, alice_pub, alice, back));

        // a small-order recipient key (a guest's KEYX can name one): no box, an empty result, never a buffer of zeros
        const std::array<std::uint8_t, 32> zero_key{};
        CHECK(seal_box(msg, zero_key).empty());
        auto one_pt = std::array<std::uint8_t, 32>{};
        one_pt[0] = 1;  // u = 1: order 4
        CHECK(seal_box(msg, one_pt).empty());
        auto order8 = hexa<32>("e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800");  // order 8
        CHECK(seal_box(msg, order8).empty());
        auto p_minus_1 = filled<32>(0xff);  // u = p - 1 (order 2)
        p_minus_1[0] = 0xec;
        p_minus_1[31] = 0x7f;
        CHECK(seal_box(msg, p_minus_1).empty());
        CHECK(seal_box(Bytes{}, bob_pub).size() == 48);  // an empty message still seals
    }

    // ---- section 6 / 8: APP AEAD (xchacha20poly1305_ietf) ----
    {
        const auto key = filled<32>(0x99);
        // nonce = from slot u8 || epoch u32 || zero 11 || counter u64 ; AD = 0x01 || 0x03 || from slot || epoch || counter
        const auto nonce = hexa<24>("01" "00000001" "0000000000000000000000" "0000000000000001");
        const Bytes ad = hex("01" "03" "01" "00000001" "0000000000000001");
        const std::string pt = "hello";
        const Bytes plain(pt.begin(), pt.end());
        const Bytes ct = aead_seal(key, nonce, ad, plain);
        CHECK(ct == hex("958d6c9f4911027a1eb9684d3654178436d802e979"));  // tail of e2e.app
        CHECK(ct.size() == plain.size() + 16);
        Bytes out;
        CHECK(aead_open(key, nonce, ad, ct, out) && out == plain);
        // any change of key, nonce, AD or ciphertext is refused and leaves an empty output
        auto bad_key = key;
        bad_key[0] ^= 1;
        CHECK(!aead_open(bad_key, nonce, ad, ct, out) && out.empty());
        auto bad_nonce = nonce;
        bad_nonce[0] = 2;  // from slot
        CHECK(!aead_open(key, bad_nonce, ad, ct, out));
        auto bad_ad = ad;
        bad_ad[2] = 2;
        CHECK(!aead_open(key, nonce, bad_ad, ct, out));
        auto bad_ct = ct;
        bad_ct[0] ^= 1;
        CHECK(!aead_open(key, nonce, ad, bad_ct, out));
        CHECK(!aead_open(key, nonce, ad, Bytes(ct.begin(), ct.begin() + 15), out));  // shorter than the tag
        CHECK(!aead_open(key, nonce, ad, Bytes{}, out));
        // empty plaintext and empty AD work: tag only
        const Bytes tag_only = aead_seal(key, nonce, Bytes{}, Bytes{});
        CHECK(tag_only.size() == 16);
        CHECK(aead_open(key, nonce, Bytes{}, tag_only, out) && out.empty());
    }

    // ---- random and constant-time compare ----
    {
        std::uint8_t a[32] = {}, b[32] = {};
        random_bytes(a, sizeof a);
        random_bytes(b, sizeof b);
        CHECK(std::memcmp(a, b, sizeof a) != 0);  // 2^-256
        CHECK(std::memcmp(a, std::array<std::uint8_t, 32>{}.data(), 32) != 0);
        random_bytes(a, 0);  // no-op
        std::memcpy(b, a, sizeof a);
        CHECK(ct_equal(a, b, sizeof a));
        b[31] ^= 1;
        CHECK(!ct_equal(a, b, sizeof a));
        b[31] ^= 1;
        b[0] ^= 0x80;
        CHECK(!ct_equal(a, b, sizeof a));
        CHECK(ct_equal(a, b, 0));  // nothing to compare
    }

    // ---- env.hpp: clock and generator ----
    {
        Clock& c = system_clock();
        const std::uint64_t t0 = c.now_ms();
        const auto wall = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch()).count();
        CHECK(t0 > 1700000000000ull);  // after 2023: real wall-clock ms since the Unix epoch
        CHECK(std::uint64_t(wall) - t0 < 5000);
        c.sleep_ms(30);
        const std::uint64_t t1 = c.now_ms();
        CHECK(t1 >= t0 + 25 && t1 < t0 + 3000);
        c.sleep_ms(0);

        Rng& r = system_rng();
        std::uint8_t x[32] = {}, y[32] = {};
        r.bytes(x, sizeof x);
        r.bytes(y, sizeof y);
        CHECK(std::memcmp(x, y, sizeof x) != 0);
        CHECK(&system_clock() == &c && &system_rng() == &r);

        FakeClock fc;  // the interfaces are overridable
        Clock& fcc = fc;
        fcc.sleep_ms(250);
        CHECK(fcc.now_ms() == 1250 && fc.slept == 250);
        CountingRng cr;
        Rng& crr = cr;
        std::uint8_t z[4];
        crr.bytes(z, 4);
        CHECK(z[0] == 7 && z[3] == 10);
    }

    // Sha256Stream equals the one-shot hash for every split of the input, and a copied state goes on separately
    {
        Bytes data(1000);
        for (std::size_t i = 0; i < data.size(); i++) data[i] = std::uint8_t(i * 7 + 3);
        for (std::size_t len : {0u, 1u, 55u, 56u, 63u, 64u, 65u, 72u, 128u, 1000u}) {
            const Bytes part(data.begin(), data.begin() + len);
            const auto want = sha256(part);
            Sha256Stream whole;
            whole.update(part.data(), part.size());
            CHECK(std::memcmp(whole.final().data(), want.data(), 32) == 0);
            for (std::size_t cut : {std::size_t(0), len / 3, len / 2, len}) {  // two updates at any split point
                Sha256Stream two;
                two.update(part.data(), cut);
                two.update(part.data() + cut, len - cut);
                CHECK(std::memcmp(two.final().data(), want.data(), 32) == 0);
            }
            Sha256Stream prefix;  // copy after a prefix: both copies finish independently
            prefix.update(part.data(), len / 2);
            Sha256Stream copy = prefix;
            prefix.update(part.data() + len / 2, len - len / 2);
            CHECK(std::memcmp(prefix.final().data(), want.data(), 32) == 0);
            copy.update(part.data() + len / 2, len - len / 2);
            CHECK(std::memcmp(copy.final().data(), want.data(), 32) == 0);
            Sha256Stream base;  // an unspent state copied: both give the same hash
            base.update(part.data(), len);
            Sha256Stream again = base;
            CHECK(again.final() == base.final());
        }
    }

    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("online crypto: ok");
    return 0;
}
