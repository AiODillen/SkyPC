// Online client wire formats (game/src/skyonline/wire.cpp): every `name = hex` vector of docs/superpowers/specs/online-wire.md
// section 8 that this module can reproduce is read from the wire doc itself and asserted byte for byte; plus exact-length,
// wrong-MAC, truncation and replay-window cases for every relay message.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>

#include "skyonline/crypto.hpp"
#include "skyonline/wire.hpp"

#ifndef ONLINE_WIRE_DOC
#error "ONLINE_WIRE_DOC must name docs/superpowers/specs/online-wire.md"
#endif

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
std::array<std::uint8_t, N> arr_of(const Bytes& b) {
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

std::array<std::uint8_t, 32> seed_00_1f() {
    std::array<std::uint8_t, 32> s;
    for (size_t i = 0; i < 32; i++) s[i] = std::uint8_t(i);
    return s;
}

// section 8: every "name = hex" line of the wire doc (the "Inputs" bullets and the prose have no such line).
std::map<std::string, Bytes> load_vectors() {
    std::map<std::string, Bytes> v;
    std::ifstream f(ONLINE_WIRE_DOC);
    CHECK(f.good());
    std::string line;
    while (std::getline(f, line)) {
        const size_t eq = line.find(" = ");
        if (eq == std::string::npos || eq == 0) continue;
        const std::string name = line.substr(0, eq), val = line.substr(eq + 3);
        bool ok = !val.empty() && val.size() % 2 == 0;
        for (char c : name) ok = ok && ((c >= 'a' && c <= 'z') || c == '.' || c == '_' || (c >= '0' && c <= '9'));
        for (char c : val) ok = ok && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
        if (!ok) continue;
        if (v.count(name)) {
            std::fprintf(stderr, "wire doc vector defined twice: %s\n", name.c_str());
            failures++;
        }
        v[name] = hex(val);
    }
    return v;
}

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

Bytes be64(std::uint64_t v) {
    Bytes b(8);
    for (int i = 0; i < 8; i++) b[size_t(i)] = std::uint8_t(v >> (56 - 8 * i));
    return b;
}

// A sealed relay message built independently of wire.cpp: head (type, then fields) with the relay counter, then the MAC.
Bytes sealed(const Keys& k, std::uint8_t type, std::uint64_t counter, const Bytes& fields) {
    Bytes m = cat({Bytes{1, type}, be64(counter), fields});
    const auto mac = hmac_sha256(Bytes(k.down.begin(), k.down.end()), m);
    m.insert(m.end(), mac.begin(), mac.begin() + 16);
    return m;
}

Bytes flip_last(Bytes b) {
    b.back() ^= 0x01;
    return b;
}

Incoming sealed_rx(const Bytes& b, const Keys& k) { return parse_sealed(b.data(), b.size(), k); }

// `m` without its MAC, re-MAC'd under the down key: a message with a VALID MAC whatever its length.
Bytes remac(const Bytes& without_mac, const Keys& k) {
    const auto mac = hmac_sha256(Bytes(k.down.begin(), k.down.end()), without_mac);
    Bytes m = without_mac;
    m.insert(m.end(), mac.begin(), mac.begin() + 16);
    return m;
}

// Every sealed type: exact length, wrong MAC, one flipped bit anywhere (a flipped type byte may name another type, whose
// length or MAC then fails), every truncation, one byte more.
// `fixed_length`: the type has one exact length, so the same message one field byte longer or shorter, with a VALID MAC over
// the changed bytes, must also be refused (the length check, not the MAC, has to catch it).
void check_strict(const Bytes& good, const Keys& down, Rx expect, bool fixed_length = true) {
    CHECK(sealed_rx(good, down).type == expect);
    if (fixed_length) {
        const Bytes body(good.begin(), good.end() - 16);
        Bytes longer_body = body;
        longer_body.push_back(0);
        CHECK(sealed_rx(remac(longer_body, down), down).type == Rx::Bad);  // one byte too many, good MAC
        Bytes shorter_body = body;
        shorter_body.pop_back();
        CHECK(sealed_rx(remac(shorter_body, down), down).type == Rx::Bad);  // one byte too few, good MAC
        CHECK(sealed_rx(remac(Bytes(body.begin(), body.begin() + 2), down), down).type == Rx::Bad);  // no counter or fields
    }
    CHECK(sealed_rx(flip_last(good), down).type == Rx::Bad);  // wrong MAC
    for (size_t i = 0; i < good.size(); i++) {                // a flipped bit in every byte (type, counter, fields, MAC)
        Bytes bad = good;
        bad[i] ^= 0x01;
        CHECK(sealed_rx(bad, down).type == Rx::Bad);
    }
    for (size_t n = 0; n < good.size(); n++) CHECK(parse_sealed(good.data(), n, down).type == Rx::Bad);  // n-1 and shorter
    Bytes longer = good;
    longer.push_back(0);
    CHECK(sealed_rx(longer, down).type == Rx::Bad);  // n+1
    Keys other = down;
    other.down[0] ^= 1;
    CHECK(sealed_rx(good, other).type == Rx::Bad);  // another connection's key
}

}  // namespace

int main() {
    CHECK(crypto_init());
    const auto V = load_vectors();
    auto vec = [&](const char* name) -> Bytes {
        auto it = V.find(name);
        if (it == V.end()) {
            std::fprintf(stderr, "wire doc vector missing: %s\n", name);
            failures++;
            return {};
        }
        return it->second;
    };

    const Ed25519Keys keys = ed25519_from_seed(seed_00_1f());
    const auto cookie = filled<16>(0x11), ticket = filled<16>(0x22), conn = filled<16>(0x55);
    const auto client_secret = filled<32>(0x33), relay_secret = filled<32>(0x44);
    const auto client_eph = x25519_public(client_secret), relay_eph = x25519_public(relay_secret);

    // ---- section 2.2 / 8 http.* ----
    {
        const auto id = key_id_of(keys.pub);
        const auto kh = key_hash_of(keys.pub);
        CHECK(Bytes(id.begin(), id.end()) == vec("key_id"));
        CHECK(Bytes(kh.begin(), kh.end()) == vec("key_hash"));
    }
    {
        const std::string body = "{\"tag\":\"Misty#1234\"}";
        std::array<std::uint8_t, 16> nonce;
        for (size_t i = 0; i < 16; i++) nonce[i] = std::uint8_t(i);
        const Bytes canon = canonical_request("online.skypc.test", "POST", "/v1/friends/request", Bytes(body.begin(), body.end()),
                                              1800000000000ull, nonce, key_id_of(keys.pub));
        CHECK(canon == vec("http.canonical"));
        const auto sig = ed25519_sign(keys, canon);
        CHECK(Bytes(sig.begin(), sig.end()) == vec("http.sig"));
        // no body: SHA-256 of nothing; an empty path and audience are allowed (length prefixed)
        const Bytes c0 = canonical_request("", "GET", "", Bytes{}, 0, nonce, key_id_of(keys.pub));
        CHECK(c0.size() == 10 + 1 + 8 + 8 + 3 + 8 + 32 + 8 + 16 + 8 + 0);
        CHECK(Bytes(c0.begin() + 10 + 1 + 8 + 8 + 3 + 8, c0.begin() + 10 + 1 + 8 + 8 + 3 + 8 + 32) ==
              hex("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    }

    // ---- section 3.3 relay.* : JOIN, key schedule ----
    CHECK(Bytes(client_eph.begin(), client_eph.end()) == vec("relay.client_eph"));
    CHECK(Bytes(relay_eph.begin(), relay_eph.end()) == vec("relay.relay_eph"));
    CHECK(join_signed_bytes(cookie, ticket, client_eph) == vec("relay.join_signed"));
    const Bytes join_d = join(cookie, ticket, keys, client_eph);
    CHECK(join_d.size() == 248);
    CHECK(join_d == vec("relay.join"));  // Ed25519 is deterministic
    {
        std::array<std::uint8_t, 64> sig;
        std::memcpy(sig.data(), join_d.data() + 98, 64);
        CHECK(ed25519_verify(keys.pub, join_signed_bytes(cookie, ticket, client_eph), sig));
    }
    {
        std::array<std::uint8_t, 32> shared;
        CHECK(x25519_shared(client_secret, relay_eph, shared));
        CHECK(Bytes(shared.begin(), shared.end()) == vec("relay.shared"));
    }
    Keys keys_rt;
    CHECK(derive_keys(client_secret, relay_eph, cookie, ticket, client_eph, conn, 1, keys_rt));
    CHECK(Bytes(keys_rt.up.begin(), keys_rt.up.end()) == vec("relay.up_key"));
    CHECK(Bytes(keys_rt.down.begin(), keys_rt.down.end()) == vec("relay.down_key"));
    {
        // the key depends on every transcript field
        Keys o;
        CHECK(derive_keys(client_secret, relay_eph, cookie, ticket, client_eph, conn, 2, o));
        CHECK(o.up != keys_rt.up && o.down != keys_rt.down);
        auto c2 = conn;
        c2[0] ^= 1;
        CHECK(derive_keys(client_secret, relay_eph, cookie, ticket, client_eph, c2, 1, o) && o.up != keys_rt.up);
        auto t2 = ticket;
        t2[15] ^= 1;
        CHECK(derive_keys(client_secret, relay_eph, cookie, t2, client_eph, conn, 1, o) && o.down != keys_rt.down);
        CHECK(derive_keys(client_secret, relay_eph, cookie, ticket, client_eph, conn, 1, o) && o.up == keys_rt.up);
        // an all-zero shared secret (a small-order relay key) is refused, and nothing is left in `out`
        Keys z;
        z.up.fill(7);
        z.down.fill(7);
        CHECK(!derive_keys(client_secret, filled<32>(0), cookie, ticket, client_eph, conn, 1, z));
        CHECK(z.up == filled<32>(0) && z.down == filled<32>(0));
        auto one = filled<32>(0);
        one[0] = 1;  // order-4 point u=1
        CHECK(!derive_keys(client_secret, one, cookie, ticket, client_eph, conn, 1, z));
    }

    // ---- WELCOME ----
    const Bytes welcome = vec("relay.welcome");
    CHECK(welcome.size() == 67);
    {
        Incoming w = parse_welcome(welcome.data(), welcome.size(), cookie, ticket, client_secret, client_eph);
        CHECK(w.type == Rx::Welcome);
        CHECK(w.conn == conn && w.slot == 1);
        CHECK(w.keys.up == keys_rt.up && w.keys.down == keys_rt.down);
        // one flipped bit anywhere (conn, slot, relay key, MAC), one byte short or long, wrong JOIN inputs: ignored
        for (size_t i = 0; i < welcome.size(); i++) {
            Bytes bad = welcome;
            bad[i] ^= 0x01;
            CHECK(parse_welcome(bad.data(), bad.size(), cookie, ticket, client_secret, client_eph).type == Rx::Bad);
        }
        CHECK(parse_welcome(welcome.data(), welcome.size() - 1, cookie, ticket, client_secret, client_eph).type == Rx::Bad);
        Bytes longer = welcome;
        longer.push_back(0);
        CHECK(parse_welcome(longer.data(), longer.size(), cookie, ticket, client_secret, client_eph).type == Rx::Bad);
        CHECK(parse_welcome(welcome.data(), welcome.size(), filled<16>(0x12), ticket, client_secret, client_eph).type == Rx::Bad);
        CHECK(parse_welcome(welcome.data(), welcome.size(), cookie, filled<16>(0x23), client_secret, client_eph).type == Rx::Bad);
        CHECK(parse_welcome(welcome.data(), welcome.size(), cookie, ticket, filled<32>(0x34), client_eph).type == Rx::Bad);
        CHECK(parse_welcome(nullptr, 0, cookie, ticket, client_secret, client_eph).type == Rx::Bad);
        // a small-order relay key in the WELCOME: refused (no all-zero secret)
        Bytes zero_key = welcome;
        std::memset(zero_key.data() + 19, 0, 32);
        CHECK(parse_welcome(zero_key.data(), zero_key.size(), cookie, ticket, client_secret, client_eph).type == Rx::Bad);
        // a sealed message is not a WELCOME, and WELCOME is not a sealed message
        CHECK(sealed_rx(welcome, keys_rt).type == Rx::Bad);
    }

    // ---- member messages (3.1) ----
    CHECK(keep(conn, 1, keys_rt.up) == vec("relay.keep"));
    CHECK(data(conn, 2, 0, Bytes{0x63, 0x74}, keys_rt.up) == vec("relay.data"));
    {
        auto mac_ok = [&](const Bytes& m) {
            const auto mac = hmac_sha256(Bytes(keys_rt.up.begin(), keys_rt.up.end()), Bytes(m.begin(), m.end() - 16));
            return std::memcmp(mac.data(), m.data() + m.size() - 16, 16) == 0;
        };
        const Bytes lv = leave(conn, 5, keys_rt.up), tr = transfer(conn, 6, keys_rt.up), kk = kick(conn, 7, 2, keys_rt.up),
                    rb = rebind(conn, 8, filled<16>(0x99), keys_rt.up);
        CHECK(lv.size() == 42 && lv[0] == 1 && lv[1] == 0x0A && Bytes(lv.begin() + 2, lv.begin() + 18) == Bytes(16, 0x55));
        CHECK(Bytes(lv.begin() + 18, lv.begin() + 26) == be64(5) && mac_ok(lv));
        CHECK(tr.size() == 42 && tr[1] == 0x10 && mac_ok(tr));
        CHECK(kk.size() == 43 && kk[1] == 0x0B && kk[26] == 2 && mac_ok(kk));
        CHECK(rb.size() == 58 && rb[1] == 0x0F && Bytes(rb.begin() + 26, rb.begin() + 42) == Bytes(16, 0x99) && mac_ok(rb));
        const Bytes k1 = keep(conn, 1, keys_rt.up);
        CHECK(k1.size() == 42 && k1[1] == 0x08 && mac_ok(k1));
        // DATA: 43 + n; the body is under the MAC; the biggest body is 1157 (a 1200 byte datagram); more is refused (empty)
        for (size_t n : {size_t(0), size_t(1), size_t(1157)}) {
            const Bytes d = data(conn, 9, 0xFF, Bytes(n, 0xAB), keys_rt.up);
            CHECK(d.size() == 43 + n && d[1] == 0x06 && d[26] == 0xFF && mac_ok(d));
        }
        CHECK(data(conn, 9, 0, Bytes(1158, 0), keys_rt.up).empty());
        // counters stay below 2^40 (the relay drops others)
        CHECK(!keep(conn, (1ull << 40) - 1, keys_rt.up).empty());
        CHECK(keep(conn, 1ull << 40, keys_rt.up).empty());
        CHECK(data(conn, ~0ull, 0, Bytes{}, keys_rt.up).empty());
    }
    {
        const Bytes h = hello();
        CHECK(h.size() == 64 && h[0] == 1 && h[1] == 1 && Bytes(h.begin() + 2, h.end()) == Bytes(62, 0));
    }

    // ---- relay answers: unsealed ----
    {
        const Bytes c = cat({Bytes{1, 2}, Bytes(cookie.begin(), cookie.end())});
        Incoming i = parse_unsealed(c.data(), c.size());
        CHECK(i.type == Rx::Cookie && i.cookie == cookie);
        CHECK(parse_unsealed(c.data(), c.size() - 1).type == Rx::Bad);
        Bytes c1 = c;
        c1.push_back(0);
        CHECK(parse_unsealed(c1.data(), c1.size()).type == Rx::Bad);
        Bytes cv = c;
        cv[0] = 2;
        CHECK(parse_unsealed(cv.data(), cv.size()).type == Rx::Bad);
        const Bytes r{1, 5};
        CHECK(parse_unsealed(r.data(), r.size()).type == Rx::Refused);
        const Bytes r3{1, 5, 0};
        CHECK(parse_unsealed(r3.data(), r3.size()).type == Rx::Bad);
        CHECK(parse_unsealed(r.data(), 1).type == Rx::Bad);
        CHECK(parse_unsealed(nullptr, 0).type == Rx::Bad);
        // a sealed type is not accepted as unsealed, and a COOKIE / REFUSED is not a sealed message
        const Bytes ack = vec("relay.keep_ack");
        CHECK(parse_unsealed(ack.data(), ack.size()).type == Rx::Bad);
        CHECK(sealed_rx(c, keys_rt).type == Rx::Bad && sealed_rx(r, keys_rt).type == Rx::Bad);
        CHECK(parse_unsealed(welcome.data(), welcome.size()).type == Rx::Bad);
        // REFUSED / COOKIE of other types or versions are Bad
        for (int t = 0; t < 256; t++) {
            if (t == 2 || t == 5) continue;
            const Bytes x{1, std::uint8_t(t)};
            CHECK(parse_unsealed(x.data(), x.size()).type == Rx::Bad);
        }
    }

    // ---- relay answers: sealed (3.2), the section 8 vectors ----
    {
        const Bytes ack = vec("relay.keep_ack");
        Incoming a = sealed_rx(ack, keys_rt);
        CHECK(a.type == Rx::KeepAck && a.relay_counter == 1);
        check_strict(ack, keys_rt, Rx::KeepAck);
        const Bytes del = vec("relay.deliver");
        Incoming d = sealed_rx(del, keys_rt);
        CHECK(d.type == Rx::Deliver && d.relay_counter == 2 && d.from == 1 && d.sender_counter == 2 && d.body == Bytes({0x63, 0x74}));
        check_strict(del, keys_rt, Rx::Deliver, false);  // any body length
        // DELIVER with a valid MAC: one byte longer or shorter is a longer/shorter body, but under the minimum (35) is Bad
        {
            const Bytes body(del.begin(), del.end() - 16);
            Bytes more = body;
            more.push_back(0x7E);
            CHECK(sealed_rx(remac(more, keys_rt), keys_rt).type == Rx::Deliver);
            CHECK(sealed_rx(remac(more, keys_rt), keys_rt).body == Bytes({0x63, 0x74, 0x7E}));
            const Bytes d0b = sealed(keys_rt, 7, 3, cat({Bytes{2}, be64(9)}));
            const Bytes d0body(d0b.begin(), d0b.end() - 16);
            Bytes under = d0body;
            under.pop_back();  // 34 bytes with a valid MAC
            CHECK(remac(under, keys_rt).size() == 34 && sealed_rx(remac(under, keys_rt), keys_rt).type == Rx::Bad);
            CHECK(sealed_rx(remac(Bytes(d0body.begin(), d0body.begin() + 10), keys_rt), keys_rt).type == Rx::Bad);
        }
        // DELIVER with an empty body is the minimum (35); under it is Bad; over 1200 is Bad
        const Bytes d0 = sealed(keys_rt, 7, 3, cat({Bytes{2}, be64(9)}));
        CHECK(d0.size() == 35 && sealed_rx(d0, keys_rt).type == Rx::Deliver && sealed_rx(d0, keys_rt).body.empty());
        const Bytes dmax = sealed(keys_rt, 7, 3, cat({Bytes{2}, be64(9), Bytes(1165, 0x5A)}));
        CHECK(dmax.size() == 1200 && sealed_rx(dmax, keys_rt).type == Rx::Deliver && sealed_rx(dmax, keys_rt).body.size() == 1165);
        const Bytes dbig = sealed(keys_rt, 7, 3, cat({Bytes{2}, be64(9), Bytes(1166, 0x5A)}));
        CHECK(sealed_rx(dbig, keys_rt).type == Rx::Bad);
        // a counter at or above 2^40 is Bad even with a good MAC
        CHECK(sealed_rx(sealed(keys_rt, 9, (1ull << 40) - 1, Bytes{}), keys_rt).type == Rx::KeepAck);
        CHECK(sealed_rx(sealed(keys_rt, 9, 1ull << 40, Bytes{}), keys_rt).type == Rx::Bad);
    }
    // ---- PEER, GONE, REBOUND, CREDENTIAL, DRAIN ----
    {
        const auto kh = filled<32>(0xC3);
        const Bytes peer = sealed(keys_rt, 0x0C, 4, cat({Bytes{2, 1}, Bytes(kh.begin(), kh.end())}));
        CHECK(peer.size() == 60);
        Incoming p = sealed_rx(peer, keys_rt);
        CHECK(p.type == Rx::Peer && p.relay_counter == 4 && p.slot == 2 && p.event == 1 && p.key_hash == kh);
        check_strict(peer, keys_rt, Rx::Peer);

        const Bytes gone = sealed(keys_rt, 0x0E, 5, Bytes{7});
        CHECK(gone.size() == 27);
        Incoming g = sealed_rx(gone, keys_rt);
        CHECK(g.type == Rx::Gone && g.reason == 7 && g.relay_counter == 5);
        check_strict(gone, keys_rt, Rx::Gone);

        const Bytes rebound = sealed(keys_rt, 0x11, 6, Bytes(conn.begin(), conn.end()));
        CHECK(rebound.size() == 42);
        Incoming r = sealed_rx(rebound, keys_rt);
        CHECK(r.type == Rx::Rebound && r.conn == conn);
        check_strict(rebound, keys_rt, Rx::Rebound);

        const Bytes drain = sealed(keys_rt, 0x14, 7, Bytes{0x01, 0x2C});
        CHECK(drain.size() == 28);
        Incoming dr = sealed_rx(drain, keys_rt);
        CHECK(dr.type == Rx::Drain && dr.seconds == 300);
        check_strict(drain, keys_rt, Rx::Drain);

        const Bytes cred = vec("cred.credential"), roster = vec("cred.roster");
        CHECK(cred.size() == 48 && roster.size() == 100);
        const Bytes cm = sealed(keys_rt, 0x13, 8, cat({cred, roster}));
        CHECK(cm.size() == 174);
        Incoming c = sealed_rx(cm, keys_rt);
        CHECK(c.type == Rx::Credential && c.credential.bytes48 == cred && c.credential.roster100 == roster);
        CHECK(c.credential.expiry_ms == 1800000600000ull);
        CHECK(c.credential.slot == 0);
        check_strict(cm, keys_rt, Rx::Credential);
        // a credential of another version is not one we know: Bad even with a good MAC
        Bytes cred2 = cred;
        cred2[0] = 2;
        CHECK(sealed_rx(sealed(keys_rt, 0x13, 9, cat({cred2, roster})), keys_rt).type == Rx::Bad);
        // sealed types we do not know (and the client-to-relay types) are Bad
        for (int t = 0; t < 256; t++) {
            if (t == 7 || t == 9 || t == 0x0C || t == 0x0E || t == 0x11 || t == 0x13 || t == 0x14) continue;
            CHECK(sealed_rx(sealed(keys_rt, std::uint8_t(t), 1, Bytes(16, 0)), keys_rt).type == Rx::Bad);
        }
    }

    // ---- section 4: credentials ----
    {
        const Bytes cred = vec("cred.credential"), roster = vec("cred.roster");
        Credential a;
        CHECK(parse_credential(cred, roster, a));
        CHECK(a.expiry_ms == 1800000600000ull && a.slot == 0 && !a.listing);
        Credential l;
        CHECK(parse_credential(vec("cred.credential_listing"), roster, l) && l.listing && l.expiry_ms == a.expiry_ms);
        CHECK(!parse_credential(Bytes(47, 0), roster, a) && !parse_credential(cred, Bytes(99, 0), a));
        CHECK(!parse_credential(Bytes(49, 1), roster, a) && !parse_credential(cred, Bytes(101, 0), a));
        Bytes badv = cred;
        badv[0] = 0;
        CHECK(!parse_credential(badv, roster, a));
        // newest = highest expiry; an equal one is taken too (the later answer carries the newer roster)
        Credential older = a, newer = a;
        older.expiry_ms -= 1;
        newer.expiry_ms += 1;
        CHECK(newer.newer_than(a) && a.newer_than(older) && !older.newer_than(a) && !a.newer_than(newer));
        CHECK(a.newer_than(a));
        CHECK(a.newer_than(Credential{}));  // anything beats nothing
        CHECK(cred.size() == 48 && roster.size() == 100);  // a missing vector fails above; do not index past it
        if (cred.size() >= 48) CHECK(resume_ticket(cred) == arr_of<16>(Bytes(cred.begin() + 32, cred.end())));
        const Id16 rt = resume_ticket(cred);
        CHECK(Bytes(rt.begin(), rt.end()) == vec("relay.resume_ticket"));
        CHECK(resume_ticket(Bytes(47, 0)) == filled<16>(0));  // a wrong size is not a ticket

        // ---- RESUME (3.1, 3.3, 4) ----
        const Bytes kicked = vec("cred.kicked");
        CHECK(kicked.size() == 257);
        CHECK(kicked_list({filled<32>(0xbb)}) == kicked);
        {
            std::vector<std::array<std::uint8_t, 32>> many;
            for (int i = 0; i < 10; i++) many.push_back(filled<32>(std::uint8_t(i + 1)));
            const Bytes k = kicked_list(many);  // the newest 8
            CHECK(k.size() == 257 && k[0] == 8 && k[1] == 3 && k[1 + 7 * 32] == 10);
            CHECK(kicked_list({}) == Bytes(257, 0));
        }
        CHECK(resume_signed_bytes(cookie, cred, client_eph, roster, kicked) == vec("relay.resume_signed"));
        const Bytes res = resume(cookie, cred, keys, client_eph, roster, kicked);
        CHECK(res.size() == 551 && res[0] == 1 && res[1] == 0x12);
        CHECK(Bytes(res.begin() + 2, res.begin() + 18) == Bytes(cookie.begin(), cookie.end()));
        CHECK(Bytes(res.begin() + 18, res.begin() + 66) == cred);
        CHECK(Bytes(res.begin() + 66, res.begin() + 98) == Bytes(keys.pub.begin(), keys.pub.end()));
        CHECK(Bytes(res.begin() + 98, res.begin() + 130) == Bytes(client_eph.begin(), client_eph.end()));
        CHECK(Bytes(res.begin() + 194, res.begin() + 294) == roster && Bytes(res.begin() + 294, res.end()) == kicked);
        {
            std::array<std::uint8_t, 64> sig;
            std::memcpy(sig.data(), res.data() + 130, 64);
            CHECK(ed25519_verify(keys.pub, vec("relay.resume_signed"), sig));
        }
        // wrong-size inputs build nothing (never a short datagram)
        CHECK(resume(cookie, Bytes(47, 0), keys, client_eph, roster, kicked).empty());
        CHECK(resume(cookie, cred, keys, client_eph, Bytes(99, 0), kicked).empty());
        CHECK(resume(cookie, cred, keys, client_eph, roster, Bytes(256, 0)).empty());
        // a guest sends zero roster and zero kicked
        CHECK(resume(cookie, cred, keys, client_eph, Bytes(100, 0), Bytes(257, 0)).size() == 551);
        // a RESUME's keys use the credential MAC as ticket: WELCOME checks with it
        Keys rk;
        CHECK(derive_keys(client_secret, relay_eph, cookie, resume_ticket(cred), client_eph, conn, 0, rk));
        CHECK(rk.up != keys_rt.up);
    }

    // ---- section 3.5: replay window ----
    {
        ReplayWindow w;
        CHECK(w.accept(1));  // the first packet is allowed
        CHECK(!w.accept(1));
        CHECK(!w.accept(0));  // counters start at 1
        CHECK(w.accept(5000));
        CHECK(!w.accept(5000));
        CHECK(w.accept(5000 - 1023));    // the oldest still inside (1023 below)
        CHECK(!w.accept(5000 - 1024));   // 1024 below the highest is out (the server's window is 1024 counters)
        CHECK(!w.accept(5000 - 1025));   // 1025 below
        CHECK(w.accept(5000 - 1));       // reordered, once
        CHECK(!w.accept(5000 - 1));
        CHECK(w.accept(5000 + (1 << 20)));       // 2^20 above is the farthest
        CHECK(!w.accept(5000 + (1 << 20) + (1 << 20) + 1));  // 2^20+1 above the new top
        CHECK(w.accept(5000 + (1 << 20) + (1 << 20)));       // exactly 2^20 above the new top
        CHECK(!w.accept(5000 + (1 << 20)));  // seen
        CHECK(!w.accept(5000 - 1));          // fell out of the window with the slide
    }
    {
        ReplayWindow w;
        CHECK(!w.accept((1 << 20) + 1));  // the first packet is capped as well
        CHECK(w.accept(1 << 20));
        ReplayWindow x;
        CHECK(!x.accept(1ull << 40) && !x.accept((1ull << 40) + 5) && !x.accept(~0ull));
        // walk to just below 2^40 in legal steps; 2^40 - 1 is the last good counter
        std::uint64_t c = 0;
        while (c + (1 << 20) < (1ull << 40) - 1) {
            c += 1 << 20;
            CHECK(x.accept(c));
        }
        CHECK(x.accept((1ull << 40) - 1));
        CHECK(!x.accept(1ull << 40));
    }
    {
        // a sliding window against a plain set as the reference (reordering and duplicates)
        ReplayWindow w;
        std::map<std::uint64_t, bool> seen;
        std::uint64_t top = 0, x = 7;
        seen[0] = true;
        for (int i = 0; i < 20000; i++) {
            x = x * 6364136223846793005ull + 1442695040888963407ull;
            const std::uint64_t c = top + 40 > (x >> 33) % 160 ? top + 40 - (x >> 33) % 160 : 0;
            const bool fresh = !seen.count(c) && (c > top || top - c < 1024);
            CHECK(w.accept(c) == fresh);
            if (fresh) {
                seen[c] = true;
                if (c > top) top = c;
            }
        }
    }

    // ---- never read past the buffer: every prefix of every message, from a heap block of exactly that size ----
    {
        const std::vector<Bytes> msgs = {vec("relay.welcome"), vec("relay.keep_ack"), vec("relay.deliver"), join_d};
        for (const Bytes& m : msgs) {
            for (size_t n = 0; n <= m.size(); n++) {
                std::vector<std::uint8_t> exact(m.begin(), m.begin() + std::ptrdiff_t(n));
                (void)parse_unsealed(exact.data(), exact.size());
                (void)parse_sealed(exact.data(), exact.size(), keys_rt);
                (void)parse_welcome(exact.data(), exact.size(), cookie, ticket, client_secret, client_eph);
            }
        }
        Bytes junk(1200);
        for (size_t i = 0; i < junk.size(); i++) junk[i] = std::uint8_t(i * 31 + 7);
        for (size_t n = 0; n <= junk.size(); n += 13) {
            CHECK(parse_sealed(junk.data(), n, keys_rt).type == Rx::Bad);
            CHECK(parse_unsealed(junk.data(), n).type == Rx::Bad);
        }
        CHECK(parse_sealed(junk.data(), 5000, keys_rt).type == Rx::Bad);  // longer than any datagram
    }

    if (failures) std::fprintf(stderr, "%d check(s) failed\n", failures);
    return failures ? 1 : 0;
}
