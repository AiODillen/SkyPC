// The host's side of invasions (game/src/invasion_director.cpp): reading the own team from game memory, asking once per
// run, one roll per floor, and nothing from one run used in another. Pure: the memory here is a map.
#include <cstdio>
#include <map>
#include <string>

#include "invasion_director.hpp"
#include "invasion_model.hpp"

using namespace invasion;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAIL: %s\n", what), failures++;
}

constexpr uint32_t kDungeonPtr = 0x02354138, kDungeon = 0x02100000, kItemPtr = 0x020AFF78, kItems = 0x02180000;
constexpr uint32_t kMovePtr = 0x020AFFB0, kMoves = 0x02190000, kTablePtr = 0x020B138C, kTable = 0x02200000, kRoster = 0x0220936C;
constexpr uint32_t kTeamName = 0x022AC258;

struct Guest {
    std::map<uint32_t, uint8_t> bytes;
    void w8(uint32_t a, uint32_t v) { bytes[a] = uint8_t(v); }
    void w16(uint32_t a, uint32_t v) { w8(a, v), w8(a + 1, v >> 8); }
    void w32(uint32_t a, uint32_t v) { w16(a, v), w16(a + 2, v >> 16); }
    void text(uint32_t a, const std::string& s) {
        for (size_t i = 0; i < 10; ++i) w8(a + i, i < s.size() ? uint8_t(s[i]) : 0);
    }
    uint32_t r8(uint32_t a) const { const auto it = bytes.find(a); return it == bytes.end() ? 0 : it->second; }
    ledger::Mem mem() const {
        return {[this](uint32_t a) { return r8(a); }, [this](uint32_t a) { return r8(a) | r8(a + 1) << 8; },
                [this](uint32_t a) { return r8(a) | r8(a + 1) << 8 | r8(a + 2) << 16 | r8(a + 3) << 24; }};
    }
    // A team member in dungeon slot `slot`: monster struct at its own address.
    uint32_t member(int slot, uint16_t species) {
        const uint32_t e = 0x02110000 + slot * 0x1000, m = e + 0x100;
        w32(kDungeon + 0x12B28 + 4 * slot, e);
        w32(e, 1), w32(e + 0xB4, m);
        w16(m + 2, species), w8(m + 0xA, 30), w16(m + 0xC, slot), w16(m + 0xE, 500);
        w16(m + 0x12, 140), w16(m + 0x16, 10);
        w8(m + 0x1A, 40), w8(m + 0x1B, 41), w8(m + 0x1C, 42), w8(m + 0x1D, 43);
        w8(m + 0x9C, 0xff), w8(m + 0xA4, 0x80);
        w8(m + 0x124, 0x05), w16(m + 0x128, 53), w8(m + 0x12B, 7);
        w8(m + 0x12C, 0x01), w16(m + 0x130, 127), w8(m + 0x133, 0);
        w16(kRoster + slot * 0x68 + 0xC, species);
        text(kRoster + slot * 0x68 + 0x5E, "Sparky");
        return m;
    }
};
Guest guest() {
    Guest g;
    g.w32(kDungeonPtr, kDungeon), g.w32(kItemPtr, kItems), g.w32(kMovePtr, kMoves), g.w32(kTablePtr, kTable);
    g.w32(kTable + 0x984C, kRoster);
    g.w8(kItems + 20 * 16 + 4, 4);  // item 20: equipment
    g.w8(kItems + 70 * 16 + 4, 2);  // item 70: a berry
    g.w16(kMoves + 53 * 26, 90), g.w8(kMoves + 53 * 26 + 0xA, 100);
    g.w16(kMoves + 127 * 26, 80), g.w8(kMoves + 127 * 26 + 0xA, 95);
    g.text(kTeamName, "Pokes");
    return g;
}

online::Candidate candidate(const std::string& run, int chance = 100) {
    return {run, std::string(32, 'a'), "1/41/25.30.150.40.41.42.43.500.000000000000000000.0..53-0-0-0", 73, chance};
}
Director::Seen on(const std::string& run, int floor, bool cleared = true) {
    Director::Seen s;
    s.run = run, s.floor = floor, s.dungeon = true, s.cleared = cleared;
    return s;
}
const auto some_team = [] { return std::optional<std::string>("team"); };
}  // namespace

int main() {
    {   // reads_the_team_as_it_is
        Guest g = guest();
        const uint32_t a = g.member(0, 25), b = g.member(1, 393);
        g.w8(a + 0x62, 1), g.w16(a + 0x66, 20);
        g.w8(b + 0x62, 1), g.w16(b + 0x66, 70);
        const auto t = read_own_team(g.mem());
        check(t && t->name == "Pokes" && t->members.size() == 2, "name and both members");
        if (t && t->members.size() == 2) {
            const Member& m = t->members[0];
            check(m.species == 25 && m.level == 30 && m.hp == 150 && m.atk == 40 && m.spa == 41 && m.def == 42 && m.spd == 43 && m.iq == 500,
                  "level, hp with its boost, stats, iq");
            check(m.skills[0] == 0xff && m.skills[8] == 0x80, "IQ skills");
            check(m.nick == "Sparky", "nickname");
            check(m.moves.size() == 2 && m.moves[0] == Move{53, 7, 90, 100} && m.moves[1] == Move{127, 0, 80, 95}, "moves");
            check(m.item == 20 && t->members[1].item == 0, "equipment is shared, a berry is not");
            check(parse(encode(*t)).has_value(), "what is read is a team the others accept");
        }
    }
    {   // leaves_out_what_cannot_be_shared
        Guest g = guest();
        const uint32_t guest_member = g.member(0, 25), decoy = g.member(1, 553), plain = g.member(2, 393);
        g.w8(guest_member + 0x161, 1);
        (void)decoy;
        g.text(kRoster + 2 * 0x68 + 0x5E, "a[CS:x]");
        g.w16(plain + 0x12, 2000), g.w16(plain + 0xE, 0);
        const auto t = read_own_team(g.mem());
        check(t && t->members.size() == 1 && t->members[0].species == 393, "no guest, no decoy");
        check(t && t->members[0].nick.find('[') == std::string::npos && t->members[0].hp == 999 && t->members[0].iq == 1,
              "text tags dropped, numbers held in range");
        check(t && parse(encode(*t)).has_value(), "still a good team");
        g.w8(plain + 0x161, 1);
        check(!read_own_team(g.mem()), "nobody left: no team");
    }
    {   // no_dungeon_no_team
        Guest g = guest();
        g.w32(kDungeonPtr, 0);
        check(!read_own_team(g.mem()), "no dungeon");
    }
    {   // asks_once_per_run_when_the_team_has_been_there_a_while
        Director d;
        int asks = 0, at = -1;
        bool candidates = false;
        for (int f = 0; f < 200; ++f)
            if (const auto a = d.entry(on("r1", 769), true, true, some_team)) asks++, at = f, candidates = a->candidates;
        check(asks == 1 && at == 60 && candidates, "once, after a second on the floor");
        for (int f = 0; f < 200; ++f)
            if (d.entry(on("r1", 770), true, true, some_team)) asks++;
        check(asks == 1, "not again on the next floor");
        for (int f = 0; f < 200; ++f)
            if (const auto a = d.entry(on("r2", 769, false), true, true, some_team)) asks++, candidates = a->candidates;
        check(asks == 2 && !candidates, "the next run asks again; an uncleared dungeon asks for nobody");
    }
    {   // bounties_alone_ask_too_and_not_in_coop
        Director d;
        std::optional<Director::Ask> ask;
        for (int f = 0; f < 200; ++f)
            if (const auto a = d.entry(on("r1", 769, false), false, false, some_team, true)) ask = a;
        check(ask && ask->bounties && !ask->candidates, "asked for wanted teams, in any dungeon");
        Director e;
        auto seen = on("r2", 769);
        seen.coop = true, ask.reset();
        for (int f = 0; f < 200; ++f)
            if (const auto a = e.entry(seen, true, false, some_team, true)) ask = a;
        check(ask && !ask->bounties, "not in co-op");
    }
    {   // nothing_is_asked_with_both_settings_off
        Director d;
        bool read = false, asked = false;
        for (int f = 0; f < 200; ++f)
            asked |= bool(d.entry(on("r1", 769), false, false, [&] { read = true; return some_team(); }));
        check(!asked && !read, "not even read");
        Director shares;
        std::optional<Director::Ask> ask;
        for (int f = 0; f < 200; ++f)
            if (auto a = shares.entry(on("r1", 769), true, false, some_team)) ask = a;
        check(ask && !ask->candidates, "sharing alone asks for nobody");
    }
    {   // one_roll_per_floor
        Director d;
        d.entry(on("r1", 769), true, true, some_team);
        d.offer(candidate("r1", 50));
        check(!d.roll(on("r1", 769), true, 1, 99), "a roll of 99 against 50: nobody");
        check(!d.roll(on("r1", 769), true, 1, 0), "one roll per floor");
        const auto what = d.roll(on("r1", 770), true, 1, 49);
        check(what && *what == std::string(32, 'a') + " 73 " + candidate("r1").team, "the next floor: a team, as `invade` takes it");
        check(d.roll(on("r1", 771), true, 1, 0).has_value(), "refused by the game: still held for a later floor");
        d.arrived(std::string(32, 'a'));
        check(!d.roll(on("r1", 772), true, 1, 0), "arrived: used up");
    }
    {   // the_rate_scales_the_chance
        const auto wins = [](int rate, int chance, uint32_t random) {
            Director d;
            d.entry(on("r1", 769), true, true, some_team);
            d.offer(candidate("r1", chance));
            return d.roll(on("r1", 769), true, rate, random).has_value();
        };
        check(wins(1, 40, 39) && !wins(1, 40, 40), "normal: as is");
        check(wins(0, 40, 19) && !wins(0, 40, 20), "rare: halved");
        check(wins(2, 40, 79) && !wins(2, 40, 80), "often: doubled");
        check(wins(2, 80, 99) && wins(1, 40, 139), "at most certain; the random number is taken modulo 100");
        check(!wins(1, 0, 0), "chance 0: never");
    }
    {   // late_and_stale_answers_are_dropped
        Director d;
        d.entry(on("r1", 769), true, true, some_team);
        Director::Seen town;
        d.entry(town, true, true, some_team);
        d.offer(candidate("r1"));
        check(!d.roll(town, true, 1, 0), "in town nothing appears");
        d.entry(on("r2", 769), true, true, some_team);
        check(!d.roll(on("r2", 769), true, 1, 0), "an answer for the last run is not used in this one");
        d.offer(candidate("r2"));
        d.entry(on("r3", 769), true, true, some_team);
        check(!d.roll(on("r3", 769), true, 1, 0), "nor one that was held when the run ended");
    }
    {   // never_in_uncleared_or_when_off
        Director d;
        d.entry(on("r1", 769, false), true, true, some_team);
        d.offer(candidate("r1"));
        check(!d.roll(on("r1", 769, false), true, 1, 0), "uncleared: nothing");
        check(!d.roll(on("r1", 770), false, 1, 0), "invasions off: nothing");
    }
    if (failures) return 1;
    std::puts("invasion_director: ok");
    return 0;
}
