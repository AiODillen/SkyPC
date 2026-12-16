// A scripted fake relay for the online tests: the relay's side of ONE connection with its own implementation of the key schedule of
// wire doc section 3.3 (so a bug in wire.cpp cannot cancel itself out), the sealed message builders, the reading of the client's
// member messages, credentials and a deterministic Rng. Used by test_online_relay_client.cpp (one connection, scripted by hand) and
// test_online_link.cpp (one FakeRelay per member behind a routing star).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>

#include "skyonline/crypto.hpp"
#include "skyonline/env.hpp"
#include "skyonline/wire.hpp"

namespace skyonline_fake {

using namespace skyonline;

// The generator the client draws from: deterministic, and optionally a fixed jitter (the client's jitter is one 2-byte draw).
struct ScriptRng : Rng {
    std::uint64_t s;
    bool fix = false;
    std::uint16_t jit = 0x8000;  // 0x8000 is exactly 100 %: 0 is 75 %, 0xFFFF is 124.9 %
    explicit ScriptRng(std::uint64_t s) : s(s) {}
    void bytes(std::uint8_t* out, std::size_t n) override {
        if (n == 2 && fix) {
            out[0] = std::uint8_t(jit >> 8);
            out[1] = std::uint8_t(jit & 255);
            return;
        }
        for (std::size_t i = 0; i < n; i++) {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            out[i] = std::uint8_t(s >> 56);
        }
    }
};

template <std::size_t N>
std::array<std::uint8_t, N> filled(std::uint8_t v) {
    std::array<std::uint8_t, N> a;
    a.fill(v);
    return a;
}

void put_u64(Bytes& b, std::uint64_t v) {
    for (int i = 7; i >= 0; i--) b.push_back(std::uint8_t(v >> (8 * i)));
}
std::uint64_t get_u64(const std::uint8_t* p) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
    return v;
}
Bytes mac16_of(const Key32& key, const Bytes& m) {
    const auto full = hmac_sha256(Bytes(key.begin(), key.end()), m);
    return Bytes(full.begin(), full.begin() + 16);
}

// What the fake relay makes of a datagram of the client.
struct Up {
    int type = -1;
    std::size_t len = 0;
    bool mac_ok = false;
    bool conn_ok = false;
    std::uint64_t counter = 0;
    std::uint8_t to = 0;  // DATA: to; KICK: slot
    Bytes body;           // DATA
    Id16 cookie{};        // REBIND
};

// The relay's side of one connection, with its own implementation of the key schedule of section 3.3.
struct FakeRelay {
    Key32 sec = filled<32>(0x44), pub{};
    Id16 cookie = filled<16>(0x11), conn = filled<16>(0x55);
    std::uint8_t slot = 1;
    Id16 ticket{};
    Key32 client_eph{};
    Keys keys;
    std::uint64_t rc = 0;
    ReplayWindow up_window;

    explicit FakeRelay(std::uint8_t slot) : slot(slot) { pub = x25519_public(sec); }

    Bytes cookie_msg() const {
        Bytes m = {1, 0x02};
        m.insert(m.end(), cookie.begin(), cookie.end());
        return m;
    }
    static Bytes refused() { return {1, 0x05}; }

    void derive() {
        Key32 s{};
        if (!x25519_shared(sec, client_eph, s)) std::abort();
        const Bytes salt = {'S', 'K', 'Y', 'P', 'C', '-', 'R', 'E', 'L', 'A', 'Y', '-', 'K', 'D', 'F', 0};
        const auto prk = hmac_sha256(salt, Bytes(s.begin(), s.end()));
        auto key = [&](std::uint8_t label) {
            Bytes info = {1};
            info.insert(info.end(), cookie.begin(), cookie.end());
            info.insert(info.end(), ticket.begin(), ticket.end());
            info.insert(info.end(), client_eph.begin(), client_eph.end());
            info.insert(info.end(), pub.begin(), pub.end());
            info.insert(info.end(), conn.begin(), conn.end());
            info.push_back(slot);
            info.push_back(label);
            return hmac_sha256(Bytes(prk.begin(), prk.end()), info);
        };
        keys.up = key(1);
        keys.down = key(2);
        rc = 0;
        up_window = ReplayWindow();
    }

    // A JOIN: exact length, header, our cookie, a good signature by the key inside it.
    bool on_join(const Bytes& d, const Id16* expect_ticket = nullptr) {
        if (d.size() != 248 || d[0] != 1 || d[1] != 3) return false;
        Id16 ck, tk;
        std::copy(d.begin() + 2, d.begin() + 18, ck.begin());
        std::copy(d.begin() + 18, d.begin() + 34, tk.begin());
        Key32 ed, eph;
        std::copy(d.begin() + 34, d.begin() + 66, ed.begin());
        std::copy(d.begin() + 66, d.begin() + 98, eph.begin());
        std::array<std::uint8_t, 64> sig;
        std::copy(d.begin() + 98, d.begin() + 162, sig.begin());
        if (ck != cookie || (expect_ticket && tk != *expect_ticket)) return false;
        if (!ed25519_verify(ed, join_signed_bytes(ck, tk, eph), sig)) return false;
        for (size_t i = 162; i < 248; i++)
            if (d[i] != 0) return false;
        ticket = tk;
        client_eph = eph;
        derive();
        return true;
    }
    bool on_resume(const Bytes& d, const Credential& cred) {
        if (d.size() != 551 || d[0] != 1 || d[1] != 0x12) return false;
        Id16 ck;
        std::copy(d.begin() + 2, d.begin() + 18, ck.begin());
        const Bytes c48(d.begin() + 18, d.begin() + 66);
        Key32 ed, eph;
        std::copy(d.begin() + 66, d.begin() + 98, ed.begin());
        std::copy(d.begin() + 98, d.begin() + 130, eph.begin());
        std::array<std::uint8_t, 64> sig;
        std::copy(d.begin() + 130, d.begin() + 194, sig.begin());
        const Bytes roster(d.begin() + 194, d.begin() + 294), kicked(d.begin() + 294, d.end());
        if (ck != cookie || c48 != cred.bytes48 || roster != cred.roster100) return false;
        if (!ed25519_verify(ed, resume_signed_bytes(ck, c48, eph, roster, kicked), sig)) return false;
        ticket = resume_ticket(c48);
        client_eph = eph;
        derive();
        return true;
    }

    Bytes welcome() const {
        Bytes m = {1, 0x04};
        m.insert(m.end(), conn.begin(), conn.end());
        m.push_back(slot);
        m.insert(m.end(), pub.begin(), pub.end());
        const Bytes tag = mac16_of(keys.down, m);
        m.insert(m.end(), tag.begin(), tag.end());
        return m;
    }

    // A sealed message with an explicit counter (the MAC is the last 16 bytes).
    Bytes sealed_at(std::uint8_t type, std::uint64_t counter, const Bytes& fields) const {
        Bytes m = {1, type};
        put_u64(m, counter);
        m.insert(m.end(), fields.begin(), fields.end());
        const Bytes tag = mac16_of(keys.down, m);
        m.insert(m.end(), tag.begin(), tag.end());
        return m;
    }
    Bytes sealed(std::uint8_t type, const Bytes& fields) { return sealed_at(type, ++rc, fields); }
    // The fields of each type (without version, type, counter, MAC).
    static Bytes f_deliver(std::uint8_t from, std::uint64_t sender, const Bytes& body) {
        Bytes f = {from};
        put_u64(f, sender);
        f.insert(f.end(), body.begin(), body.end());
        return f;
    }
    static Bytes f_peer(std::uint8_t slot, std::uint8_t ev, const Key32& kh) {
        Bytes f = {slot, ev};
        f.insert(f.end(), kh.begin(), kh.end());
        return f;
    }
    Bytes deliver(std::uint8_t from, const Bytes& body) { return sealed(0x07, f_deliver(from, 1, body)); }
    Bytes keep_ack() { return sealed(0x09, {}); }
    Bytes peer(std::uint8_t s, std::uint8_t ev, const Key32& kh) { return sealed(0x0C, f_peer(s, ev, kh)); }
    Bytes gone(std::uint8_t reason) { return sealed(0x0E, {reason}); }
    Bytes rebound() { return sealed(0x11, Bytes(conn.begin(), conn.end())); }
    static Bytes f_credential(const Credential& c) {
        Bytes f = c.bytes48;
        f.insert(f.end(), c.roster100.begin(), c.roster100.end());
        return f;
    }
    Bytes credential(const Credential& c) { return sealed(0x13, f_credential(c)); }
    Bytes drain(std::uint16_t s) { return sealed(0x14, {std::uint8_t(s >> 8), std::uint8_t(s & 255)}); }

    // A client datagram, as the relay reads it.
    Up parse_up(const Bytes& d) const {
        Up u;
        u.len = d.size();
        if (d.size() < 26 || d[0] != 1) return u;
        u.type = d[1];
        Id16 c;
        std::copy(d.begin() + 2, d.begin() + 18, c.begin());
        u.conn_ok = c == conn;
        u.counter = get_u64(d.data() + 18);
        const Bytes tag = mac16_of(keys.up, Bytes(d.begin(), d.end() - 16));
        u.mac_ok = std::equal(tag.begin(), tag.end(), d.end() - 16);
        if (u.type == 0x06 && d.size() >= 43) {
            u.to = d[26];
            u.body.assign(d.begin() + 27, d.end() - 16);
        } else if (u.type == 0x0B && d.size() == 43) {
            u.to = d[26];
        } else if (u.type == 0x0F && d.size() == 58) {
            std::copy(d.begin() + 26, d.begin() + 42, u.cookie.begin());
        }
        return u;
    }
    // Reads a datagram and applies the counter window: true when a real relay would act on it.
    bool accept_up(const Bytes& d, Up* out = nullptr) {
        const Up u = parse_up(d);
        if (out) *out = u;
        return u.mac_ok && u.conn_ok && up_window.accept(u.counter);
    }
};

Bytes cred48(std::uint8_t slot, std::uint64_t expiry, std::uint8_t tag = 0x77) {
    Bytes c(48, tag);
    c[0] = 1;
    c[1] = slot;
    c[2] = 3;
    c[3] = 0;
    for (int i = 4; i < 8; i++) c[i] = 0;
    for (int i = 0; i < 8; i++) c[8 + i] = std::uint8_t(expiry >> (56 - 8 * i));
    return c;
}
Credential make_cred(std::uint8_t slot, std::uint64_t expiry, std::uint8_t tag = 0x77, const Bytes& roster = Bytes(100, 0)) {
    Credential c;
    if (!parse_credential(cred48(slot, expiry, tag), roster, c)) std::abort();
    return c;
}

}  // namespace skyonline_fake
