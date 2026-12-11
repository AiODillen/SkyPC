// A co-op guest's own character (docs/COOP.md "Own characters"): its entry takes a place in the host's dungeon team.
// The team table (Europe): TEAM_MEMBER_TABLE_PTR; members[555] (0x44 each) are the save's Pokemon, +0x936C the active
// rosters (team_member, 0x68), +0x984C / +0x9870 point at the current team's roster and member indexes, +0x9850 counts
// the main team's.
#include "coop.hpp"
#include "ntr/recomp.h"

#include <cstdlib>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <vector>

namespace coop {
void set_character(int slot, const std::vector<uint8_t>& entry);
}
namespace {
constexpr uint32_t kTablePtr = 0x020B138C, kMember = 0x44, kEntry = coop::kCharacter;
constexpr int kSpare = 550;  // (the last stored members: never recruited in practice; put back after the dungeon)

std::array<std::vector<uint8_t>, 4> characters;  // by player slot; empty: none
std::array<coop::Progress, 4> progress_;         // by player slot: that character now, and the items it earned

struct Replaced {  // what the host's team was, while guests are in it
    uint32_t table = 0, roster = 0, indexes = 0;
    std::array<uint8_t, 4 * kEntry> entries{};
    std::array<uint8_t, 8> numbers{};
    std::array<uint8_t, 3 * kMember> spares{};
    uint16_t count = 0;
    std::array<uint16_t, 4> guest_species{};  // what is at each place that a guest's character took (0: not one)
    std::array<int, 4> from{-1, -1, -1, -1};  // by place: the host's member that was moved there
} replaced;
std::array<int, 4> seats{0, 1, 2, 3};  // by player: the team slot

void read(NtrCpu* c, uint32_t from, uint8_t* to, size_t n) {
    for (size_t i = 0; i < n; ++i) to[i] = uint8_t(ntr_rd8(c, from + uint32_t(i)));
}
void write(NtrCpu* c, uint32_t to, const uint8_t* from, size_t n) {
    for (size_t i = 0; i < n; ++i) ntr_wr8(c, to + uint32_t(i), from[i]);
}
uint16_t half(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

void note(int k, const std::vector<uint8_t>& entry) {
    if (progress_[size_t(k)].entry == entry) return;
    progress_[size_t(k)].entry = entry;
    ++progress_[size_t(k)].revision;
}

// The character as its dungeon monster stands (monster: level +0xA, iq +0xE, max HP +0x12, stats +0x1A, experience
// +0x20, held item +0x62, moves +0x124): what is kept if the player leaves in the middle.
void watch(NtrCpu* c, int k, int place) {
    const uint32_t d = ntr_rd32(c, 0x02354138);
    const uint32_t e = d ? ntr_rd32(c, d + 0x12B28 + 4u * uint32_t(place)) : 0;
    const uint32_t m = e && ntr_rd32(c, e) == 1 ? ntr_rd32(c, e + 0xB4) : 0;
    if (!m || ntr_rd16(c, m + 2) != replaced.guest_species[size_t(place)]) return;
    std::vector<uint8_t> now = characters[size_t(k)];
    now[2] = uint8_t(ntr_rd8(c, m + 0xA));
    read(c, m + 0xE, &now[6], 2);
    read(c, m + 0x12, &now[0x10], 2);
    read(c, m + 0x1A, &now[0x12], 4);
    read(c, m + 0x20, &now[0x18], 4);
    read(c, m + 0x124, &now[0x1C], 32);
    if (coop::character_ok(now)) note(k, now);
}

void load_test_character() {  // testing: without netplay, EOS_TEST_CHARACTER=<file> is player 2's
    if (const char* file = std::getenv("EOS_TEST_CHARACTER"); file && characters[1].empty()) {  // testing: without netplay
        std::vector<uint8_t> entry(coop::kCharacter);
        if (std::FILE* f = std::fopen(file, "rb")) {
            if (std::fread(entry.data(), 1, entry.size(), f) == entry.size()) coop::set_character(1, entry);
            std::fclose(f);
        }
    }
}
}  // namespace

namespace coop {
bool character_ok(const std::vector<uint8_t>& e) {
    if (e.size() != kEntry || !(e[0] & 1) || e[2] < 1 || e[2] > 100) return false;
    const uint16_t species = half(&e[0xC]);
    if (species < 1 || species >= 1155) return false;
    for (int i = 0; i < 4; ++i)  // (struct move, 8 bytes: flags, id)
        if ((e[0x1C + 8 * i] & 1) && half(&e[0x1C + 8 * i + 4]) >= 559) return false;
    return !(e[0x3E] & 1) || half(&e[0x3E + 4]) < 1400;  // (the held item)
}

int seat(int player) { return player >= 0 && player < 4 ? seats[size_t(player)] : player; }

uint32_t character_species(int player) {
    load_test_character();
    if (player < 1 || player >= 4 || characters[size_t(player)].empty()) return 0;
    return half(&characters[size_t(player)][0xC]);
}

const Progress& progress(int slot) { return progress_[size_t(slot >= 0 && slot < 4 ? slot : 0)]; }

void set_character(int slot, const std::vector<uint8_t>& entry) {
    if (slot >= 1 && slot < 4 && character_ok(entry)) characters[size_t(slot)] = entry;
}
}  // namespace coop

// As a dungeon starts (RunDungeon) the guests' characters join the team after the host's own members; of those, who no
// longer fits stays out of this dungeon (owner's decision, 2026-12-10).
extern "C" void eos_coop_team(NtrCpu* c) {
    coop::run::dungeon_begins(c);  // (seamless: the package out, or in, before the team is touched)
    if (!cfie::coop) return;
    ++cfie::coop_dungeons;
    load_test_character();
    if (replaced.table) return;
    bool any = false;
    for (int k = 1; k < cfie::coop_players; ++k) any |= !characters[size_t(k)].empty();
    const uint32_t table = ntr_rd32(c, kTablePtr);
    if (!any || !table) return;
    Replaced was;
    was.table = table, was.roster = ntr_rd32(c, table + 0x984C), was.indexes = ntr_rd32(c, table + 0x9870);
    read(c, was.roster, was.entries.data(), was.entries.size());
    read(c, was.indexes, was.numbers.data(), was.numbers.size());
    read(c, table + kSpare * kMember, was.spares.data(), was.spares.size());
    was.count = uint16_t(ntr_rd16(c, table + 0x9850));
    std::array<uint8_t, 4 * kEntry> team{};
    std::array<uint16_t, 4> numbers{0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    // The game itself puts the hero first and the partner second, so the host's members come first and the guests'
    // characters after them; who plays which place is the seats'.
    std::vector<int> own, guests;
    for (int i = 0; i < 4; ++i)
        if (was.entries[size_t(i) * kEntry] & 1) own.push_back(i);
    for (int k = 1; k < cfie::coop_players; ++k)
        if (!characters[size_t(k)].empty()) guests.push_back(k);
    // No AI party members (owner, 2026-12-11): the host's hero, and only as many more of the host's members as there are
    // players without a character of their own (tests and old saves) to play them.
    const int without = std::max(0, cfie::coop_players - 1 - int(guests.size()));
    const int kept = std::min({int(own.size()), 1 + without, 4 - int(guests.size())});
    std::array<int, 4> seat{-1, -1, -1, -1};
    int place = 0;
    for (; place < kept; ++place) {
        std::memcpy(&team[size_t(place) * kEntry], &was.entries[size_t(own[size_t(place)]) * kEntry], kEntry);
        numbers[size_t(place)] = half(&was.numbers[size_t(own[size_t(place)]) * 2]);
        was.from[size_t(place)] = own[size_t(place)];
    }
    for (const int k : guests) {
        uint8_t* to = &team[size_t(place) * kEntry];
        std::memcpy(to, characters[size_t(k)].data(), kEntry);
        const int spare = kSpare + k - 1;
        to[1] = 0;  // not the leader
        to[8] = uint8_t(spare), to[9] = uint8_t(spare >> 8);
        numbers[size_t(place)] = uint16_t(spare);
        was.guest_species[size_t(place)] = half(to + 0xC);
        // The stored member behind it, so that nothing of the host's is written when the dungeon is over.
        uint8_t stored[kMember];
        read(c, table, stored, kMember);  // (members[0], the hero's, for what is not set below)
        stored[1] = to[2];                                  // level
        std::memcpy(stored + 4, to + 0xC, 2);               // species
        std::memcpy(stored + 0x3A, to + 0x5E, 10);          // name
        write(c, table + uint32_t(spare) * kMember, stored, kMember);
        seat[size_t(k)] = place++;
    }
    const int count = place;
    // Players without a character of their own control the host's members in order; the other places go to nobody.
    std::array<bool, 4> taken{};
    for (const int s : seat)
        if (s >= 0) taken[size_t(s)] = true;
    for (int k = 0; k < 4; ++k)
        for (int s = 0; seat[size_t(k)] < 0 && s < 4; ++s)
            if (!taken[size_t(s)]) seat[size_t(k)] = s, taken[size_t(s)] = true;
    seats = seat;
    for (int i = 0; i < count; ++i) {
        uint8_t* to = &team[size_t(i) * kEntry];
        to[0xA] = uint8_t(i), to[0xB] = 0;
        if (std::getenv("EOS_COOP_TRACE"))
            std::fprintf(stderr, "coop: team place %d species %u level %u%s\n", i, unsigned(half(to + 0xC)), unsigned(to[2]),
                         was.guest_species[size_t(i)] ? " (a guest's)" : "");
    }
    replaced = was;
    write(c, was.roster, team.data(), team.size());
    for (int i = 0; i < 4; ++i) ntr_wr16(c, was.indexes + 2u * uint32_t(i), numbers[size_t(i)]);
    ntr_wr16(c, table + 0x9850, uint16_t(count));
}

namespace coop {
// A resumed quicksave brings its own team after RunDungeon began: then nobody's character joins this dungeon.
void check_team(NtrCpu* c) {
    if (!replaced.table) return;
    for (int k = 1; k < cfie::coop_players; ++k)
        if (const int place = seats[size_t(k)]; !characters[size_t(k)].empty() && replaced.guest_species[size_t(place)])
            watch(c, k, place);
    for (uint32_t place = 0; place < 4; ++place)
        if (replaced.guest_species[place] && ntr_rd16(c, replaced.roster + place * kEntry + 0xC) != replaced.guest_species[place]) {
            replaced = {};
            seats = {0, 1, 2, 3};
            return;
        }
}

// The dungeon is over: the host's team is who it was, with what the dungeon gave those who were in it (level, experience,
// moves, items); who stayed out is unchanged.
void restore_team(NtrCpu* c, bool cleared, uint32_t guest_bags) {
    const std::array<int, 4> was_seated = seats;
    seats = {0, 1, 2, 3};
    if (!replaced.table || replaced.table != ntr_rd32(c, kTablePtr)) {
        replaced = {};
        return;
    }
    std::array<uint8_t, 4 * kEntry> now{};
    read(c, replaced.roster, now.data(), now.size());
    std::array<uint8_t, 4 * kEntry> team = replaced.entries;
    for (int place = 0; place < 4; ++place) {
        const int from = replaced.from[size_t(place)];
        const uint8_t* is = &now[size_t(place) * kEntry];
        if (std::getenv("EOS_COOP_TRACE") && (from >= 0 || replaced.guest_species[size_t(place)]))
            std::fprintf(stderr, "coop: team back place %d species %u level %u exp %u\n", place, unsigned(half(is + 0xC)), unsigned(is[2]),
                         unsigned(half(is + 0x18) | uint32_t(half(is + 0x1A)) << 16));
        if (from < 0) continue;
        uint8_t* to = &team[size_t(from) * kEntry];
        const uint8_t where[2] = {to[0xA], to[0xB]};
        std::memcpy(to, is, kEntry);
        std::memcpy(to + 0xA, where, 2);
    }
    for (int k = 1; k < 4; ++k) {
        const int place = was_seated[size_t(k)];
        if (characters[size_t(k)].empty() || !replaced.guest_species[size_t(place)]) continue;
        std::vector<uint8_t> after(&now[size_t(place) * kEntry], &now[size_t(place) * kEntry] + kEntry);
        const std::vector<uint8_t>& before = characters[size_t(k)];
        if (!(after[0] & 1)) after[0] = before[0];
        if (!character_ok(after)) continue;
        // Items: what is in this player's bag, and a newly held one, when the dungeon was cleared (a defeat loses them,
        // as in the game). The held item brought along stays at home as it was.
        std::vector<std::array<uint8_t, 6>> got;
        for (uint32_t i = 0; cleared && guest_bags && i < 50; ++i) {
            std::array<uint8_t, 6> item{};
            read(c, guest_bags + 300u * uint32_t(k - 1) + 6u * i, item.data(), item.size());
            if (item[0] & 1) got.push_back(item);
        }
        if (cleared && (after[0x3E] & 1)) {
            std::array<uint8_t, 6> held{};
            std::memcpy(held.data(), &after[0x3E], 6);
            got.push_back(held);
        }
        if (cleared && (before[0x3E] & 1))
            for (auto it = got.begin(); it != got.end(); ++it)
                if (half(it->data() + 4) == half(&before[0x3E + 4])) {
                    got.erase(it);
                    break;
                }
        std::memcpy(&after[0x3E], &before[0x3E], 6);
        for (const auto& item : got) progress_[size_t(k)].items.insert(progress_[size_t(k)].items.end(), item.begin(), item.end());
        if (std::getenv("EOS_COOP_TRACE"))
            std::fprintf(stderr, "coop: player %d takes home level %u, %zu items%s\n", k + 1, unsigned(after[2]), got.size(),
                         cleared ? "" : " (not cleared)");
        ++progress_[size_t(k)].revision;
        note(k, after);
        characters[size_t(k)] = after;  // the next dungeon of this session starts from here
    }
    write(c, replaced.roster, team.data(), team.size());
    write(c, replaced.indexes, replaced.numbers.data(), replaced.numbers.size());
    write(c, replaced.table + kSpare * kMember, replaced.spares.data(), replaced.spares.size());
    ntr_wr16(c, replaced.table + 0x9850, replaced.count);
    replaced = {};
}
}  // namespace coop
