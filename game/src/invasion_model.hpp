#pragma once
// Another player's team (docs/superpowers/specs/2026-12-02-soft-online-design.md, 1d) and the one string it travels in:
// to the server and back, on the input timeline and in recordings. Pure: no guest memory, files or network.
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace invasion {

struct Move {
    uint16_t id = 0;
    uint8_t boost = 0;
    uint16_t power = 0;    // (power and accuracy are for the server's strength score; a received team's are not used)
    uint8_t accuracy = 0;
    bool operator==(const Move&) const = default;
};
struct Member {
    uint16_t species = 0;
    uint8_t level = 0;
    uint16_t hp = 0;
    uint8_t atk = 0, spa = 0, def = 0, spd = 0;
    uint16_t iq = 0;
    std::array<uint8_t, 9> skills{};  // IQ skill bits
    uint16_t item = 0;                // 0: none
    std::string nick;                 // the game's bytes, 0-10
    std::vector<Move> moves;          // 1-4
    bool operator==(const Member&) const = default;
};
struct Team {
    std::string name;  // the game's bytes, 1-10
    std::vector<Member> members;  // 1-4
    bool operator==(const Team&) const = default;
};

constexpr size_t kMaxText = 2048, kMaxMembers = 4, kMaxMoves = 4, kMaxName = 10;

// "1/<name hex>/<member>(/<member>)", characters [0-9a-f./_-]. encode writes what it is given; parse takes nothing out of
// range (the plan's table), nothing longer than kMaxText and nothing it did not use up.
std::string encode(const Team& t);
std::optional<Team> parse(std::string_view text);
// The same team with a fixed team name and no nicknames: for a question that needs only its strength. Not a team: "".
std::string without_names(std::string_view text);
bool excluded_species(uint16_t species);  // entries of the monster table that are not Pokemon
bool name_ok(std::string_view bytes);     // printable in the game's set, no text tags, at most kMaxName

}  // namespace invasion
