// The team string (game/src/invasion_model.cpp): the only form a team travels in, and every range checked on the way in.
#include <cstdio>
#include <string>
#include <vector>

#include "invasion_model.hpp"

using namespace invasion;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    if (!ok) std::fprintf(stderr, "FAIL: %s\n", what.c_str()), failures++;
}
Member member(uint16_t species = 25) {
    Member m;
    m.species = species, m.level = 30, m.hp = 150, m.atk = 40, m.spa = 41, m.def = 42, m.spd = 43, m.iq = 500;
    m.skills = {0xff, 0, 1, 2, 3, 4, 5, 6, 0x80};
    m.item = 0, m.nick = "Sparky";
    m.moves = {{53, 7, 90, 100}, {127, 0, 80, 95}, {208, 99, 100, 125}, {1, 0, 0, 0}};
    return m;
}
Team team(size_t n = 4) {
    Team t;
    t.name = "Poke\xe9s";
    for (size_t i = 0; i < n; ++i) t.members.push_back(member(uint16_t(25 + i)));
    return t;
}
bool taken(const Team& t) { return parse(encode(t)).has_value(); }
// A team whose first member `change` has altered.
template <class F> Team with(F change) {
    Team t = team(1);
    change(t.members[0]);
    return t;
}
}  // namespace

int main() {
    {   // round_trip_four_members
        const Team t = team();
        const std::string s = encode(t);
        check(s.find_first_not_of("0123456789abcdef./_-") == std::string::npos, "only the documented characters");
        const auto back = parse(s);
        check(back && *back == t, "four members come back unchanged");
        check(back && encode(*back) == s, "and encode the same");
    }
    {   // one_member_one_move (the documented layout)
        Team t;
        t.name = "AB";
        Member m = member();
        m.skills = {}, m.nick = "", m.item = 73, m.moves = {{53, 1, 2, 3}};
        t.members = {m};
        const std::string s = "1/4142/25.30.150.40.41.42.43.500.000000000000000000.73..53-1-2-3";
        check(encode(t) == s, "the documented string");
        const auto back = parse(s);
        check(back && *back == t, "one member with one move");
    }
    {   // rejects_out_of_range: each field at its limits and one past them
        const auto inside = [](auto change, const char* what) { check(taken(with(change)), std::string("accepted: ") + what); };
        const auto outside = [](auto change, const char* what) { check(!taken(with(change)), std::string("refused: ") + what); };
        outside([](Member& m) { m.species = 0; }, "species 0");
        inside([](Member& m) { m.species = 1; }, "species 1");
        inside([](Member& m) { m.species = 1152; }, "species 1152 (secondary gender)");
        outside([](Member& m) { m.species = 600; }, "species 600");
        outside([](Member& m) { m.species = 555; }, "species 555");
        outside([](Member& m) { m.species = 1155; }, "species 1155");
        outside([](Member& m) { m.species = 9999; }, "species 9999");
        outside([](Member& m) { m.level = 0; }, "level 0");
        inside([](Member& m) { m.level = 100; }, "level 100");
        outside([](Member& m) { m.level = 101; }, "level 101");
        outside([](Member& m) { m.hp = 0; }, "hp 0");
        inside([](Member& m) { m.hp = 999; }, "hp 999");
        outside([](Member& m) { m.hp = 1000; }, "hp 1000");
        inside([](Member& m) { m.atk = m.spa = m.def = m.spd = 255; }, "stats 255");
        outside([](Member& m) { m.iq = 0; }, "iq 0");
        outside([](Member& m) { m.iq = 1000; }, "iq 1000");
        inside([](Member& m) { m.item = 1399; }, "item 1399");
        outside([](Member& m) { m.item = 1400; }, "item 1400");
        outside([](Member& m) { m.moves[0].id = 0; }, "move 0");
        inside([](Member& m) { m.moves[0].id = 558; }, "move 558");
        outside([](Member& m) { m.moves[0].id = 559; }, "move 559");
        outside([](Member& m) { m.moves[0].boost = 100; }, "boost 100");
        outside([](Member& m) { m.moves[0].power = 1000; }, "power 1000");
        outside([](Member& m) { m.moves[0].accuracy = 126; }, "accuracy 126");
        inside([](Member& m) { m.nick = "ABCDEFGHIJ"; }, "nickname of 10");
        outside([](Member& m) { m.nick = "ABCDEFGHIJK"; }, "nickname of 11");
        // (numbers too large for their field must not wrap into range)
        const std::string good = "1/41/25.30.150.40.41.42.43.500.000000000000000000.0..53-0-0-0";
        check(parse(good).has_value(), "the base string");
        const auto swapped = [&](const std::string& from, const std::string& to) {
            std::string s = good;
            s.replace(s.find(from), from.size(), to);
            return parse(s).has_value();
        };
        check(!swapped(".30.", ".286."), "level 286 does not wrap to 30");
        check(!swapped("/25.", "/65561."), "species 65561 does not wrap to 25");
        check(!swapped(".40.", ".296."), "attack 296 does not wrap to 40");
        check(!swapped(".30.", ".4294967326."), "level beyond 32 bits");
        check(!swapped(".30.", ".-30."), "negative");
        check(!swapped(".30.", ".+30."), "a sign");
        check(!swapped(".30.", "..30."), "an extra field");
        check(!swapped("000000000000000000", "0000000000000000"), "skills of 16");
        check(!swapped("000000000000000000", "00000000000000000g"), "skills not hex");
        check(!swapped("/41/", "/4/"), "half a name byte");
        check(!swapped("/41/", "//"), "a team without a name");
        check(!swapped("1/41", "2/41"), "another version");
    }
    {   // rejects_five_members_and_none
        check(taken(team(4)), "four members");
        check(!taken(team(5)), "five members");
        check(!parse("1/41"), "no member");
        check(!parse("1/41/"), "an empty member");
    }
    {   // rejects_five_moves_and_repeated_move
        check(!taken(with([](Member& m) { m.moves.push_back({2, 0, 0, 0}); })), "five moves");
        check(!taken(with([](Member& m) { m.moves.clear(); })), "no move");
        check(!taken(with([](Member& m) { m.moves[1].id = m.moves[0].id; })), "a move twice");
    }
    {   // rejects_text_tags_and_control_bytes
        for (const char* bad : {"[CS:A]", "a]b", "a\nb", "a\x7f", "a\x80", "a\xa0", "a\x01"}) {
            check(!taken(with([&](Member& m) { m.nick = bad; })), std::string("nickname ") + bad);
            Team t = team(1);
            t.name = bad;
            check(!taken(t), std::string("team name ") + bad);
        }
        check(!taken(with([](Member& m) { m.nick = std::string("a\0b", 3); })), "a zero byte");
        check(name_ok("Pok\xe9mon \xff"), "the game's accented characters");
    }
    {   // rejects_over_2048
        const std::string s = encode(team());
        check(s.size() <= 2048, "a full team is short enough");
        std::string padded = s;
        padded += std::string(2049 - s.size(), '0');
        check(!parse(padded), "2049 characters");
        check(!parse(std::string(100000, '1')), "100 KB");
    }
    {   // rejects_trailing_rubbish_and_empty
        const std::string s = encode(team(1));
        for (const std::string& bad : {s + "/", s + " ", s + ".", s + "_", s + "-1", " " + s, std::string(), std::string("1"),
                                       std::string("1/"), s.substr(0, s.size() - 2)})
            check(!parse(bad), "refused: '" + bad + "'");
    }
    {   // rejects_non_pokemon_both_genders (EU names: 537-551 "??????????", 553 Decoy, 554 Statue)
        for (int id : {537, 544, 551, 553, 554})
            for (int s : {id, id + 600}) {
                check(excluded_species(uint16_t(s)), "not a Pokemon: " + std::to_string(s));
                check(!taken(with([&](Member& m) { m.species = uint16_t(s); })), "refused species " + std::to_string(s));
            }
    }
    {   // accepts_forms: Castform, Kecleon, Deoxys, Cherrim, Shaymin; also Giratina and Primal Dialga
        for (int id : {379, 380, 381, 382, 383, 384, 418, 419, 420, 421, 460, 461, 534, 535, 536, 552})
            for (int s : {id, id + 600}) check(taken(with([&](Member& m) { m.species = uint16_t(s); })), "accepted species " + std::to_string(s));
    }
    {   // without_names: what a question about opponents sends (the score needs only numbers)
        Team t = team(2);
        const auto bare = parse(without_names(encode(t)));
        check(bare && bare->name == "Team" && bare->members.size() == 2 && bare->members[0].nick.empty() && bare->members[1].nick.empty(),
              "no team name, no nicknames");
        if (bare) {
            for (Member& m : t.members) m.nick.clear();
            t.name = "Team";
            check(*bare == t, "everything else as it was");
        }
        check(without_names("nonsense").empty(), "not a team: nothing");
    }
    if (failures) return 1;
    std::puts("invasion_model: ok");
    return 0;
}
