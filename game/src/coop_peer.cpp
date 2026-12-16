#include "coop_peer.hpp"

#include <algorithm>

#include "coop.hpp"
#include "netplay.hpp"

namespace {
constexpr int kSpecies = 1155, kMoves = 559, kItems = 1400, kDungeons = 256;
constexpr std::size_t kMaxSettings = 4096;
constexpr std::size_t kMaxItems = 65536;  // (they wait while the bag is full: far more than a player piles up)
unsigned u16(const std::uint8_t* p) { return unsigned(p[0]) | unsigned(p[1]) << 8; }
std::uint32_t u32(const std::uint8_t* p) { return u16(p) | u16(p + 2) << 16; }
}  // namespace

namespace coop {
bool character_ok(const std::vector<std::uint8_t>& e) {
    if (e.size() != kCharacter || !(e[0] & 1) || e[2] < 1 || e[2] > 100) return false;
    const unsigned species = u16(&e[0xC]);
    if (species < 1 || species >= kSpecies) return false;
    for (int i = 0; i < 4; ++i)  // (struct move, 8 bytes: flags, id)
        if ((e[0x1C + 8 * i] & 1) && u16(&e[0x1C + 8 * i + 4]) >= kMoves) return false;
    return !(e[0x3E] & 1) || u16(&e[0x3E + 4]) < kItems;  // (the held item)
}
}  // namespace coop

namespace coop::peer {
bool mail_ok(const Bytes& d) {
    if (d.empty()) return false;
    switch (d[0]) {
    case 'N': return d.size() - 1 <= netplay::kMaxReceive;
    case 'C': return d.size() <= 1025;  // (coop::turns::receive takes its one size only)
    case 'V': return d.size() == 4 && u16(&d[1]) < kDungeons;
    case 'A':
        if (d.size() == 2) return true;
        return d.size() == 2 + kCharacter && character_ok(Bytes(d.begin() + 2, d.end()));
    case 'K': return parse_package(Bytes(d.begin() + 1, d.end())).has_value();
    case 'P': return d.size() == 16 && u16(&d[2]) < kSpecies && std::max(u32(&d[8]) + 0x1000000u, u32(&d[12]) + 0x1000000u) < 0x2000000u;
    default: return false;
    }
}

std::optional<Package> parse_package(const Bytes& m) {
    constexpr std::size_t kHead = 2 + 3 * kCharacter + 2;
    if (m.size() < kHead) return std::nullopt;
    const std::size_t length = u16(&m[kHead - 2]);
    if (length > kMaxSettings || m.size() != kHead + length + run::kPackageSize) return std::nullopt;
    if (m[0] < 2 || m[0] > 4 || m[1] < 1 || m[1] >= m[0]) return std::nullopt;
    Package p;
    p.players = m[0], p.yours = m[1];
    for (std::size_t c = 0; c < 3; ++c) p.characters[c].assign(m.begin() + 2 + c * kCharacter, m.begin() + 2 + (c + 1) * kCharacter);
    p.settings.assign(m.begin() + kHead, m.begin() + kHead + length);
    p.state.assign(m.begin() + kHead + length, m.end());
    if (u16(p.state.data()) >= kDungeons) return std::nullopt;
    return p;
}

bool progress_ok(const Bytes& now, const Bytes& brought, const Bytes& items) {
    if (!character_ok(now) || !character_ok(brought) || u16(&now[0xC]) != u16(&brought[0xC])) return false;
    // IQ, HP (the game keeps both within 999) and experience (within 9999999; room to spare).
    if (u16(&now[6]) > 999 || u16(&now[0x10]) > 999 || u32(&now[0x18]) > 99999999u) return false;
    if (items.size() % 6 != 0 || items.size() / 6 > kMaxItems) return false;
    for (std::size_t i = 0; i < items.size(); i += 6) {  // (struct item: flags, holder, u16 quantity, u16 id)
        // The quantity is a stack's size, the number of a used TM, or for a treasure box the item inside: below kItems.
        const unsigned quantity = u16(&items[i + 2]), id = u16(&items[i + 4]);
        if (!(items[i] & 1) || id < 1 || id >= kItems || quantity >= kItems) return false;
    }
    return true;
}
}  // namespace coop::peer
