#pragma once
// Wanted-team bounties (docs/superpowers/specs/2026-12-04-bounties-design.md): the state that travels as one string (the
// sidecar and the `bounties` step), which job takes a team, and when a bounty is over. Pure: no guest memory or network.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "invasion_store.hpp"  // invasion::Invader

namespace bounty {

struct Job {  // the fields of the game's struct mission that bounties look at
    uint8_t status = 0, type = 0, subtype = 0, dungeon = 0, floor = 0;
    int32_t description = 0;
    uint16_t client = 0, target = 0;
    bool same(const Job& o) const {
        return type == o.type && dungeon == o.dungeon && floor == o.floor && description == o.description &&
               client == o.client && target == o.target;
    }
    bool operator==(const Job&) const = default;
};
constexpr uint8_t kStatusBoard = 4, kStatusAccepted = 5, kStatusCompleted = 7, kTypeArrest = 10;
constexpr uint8_t kLastPlainArrest = 3;  // 4-7: escort, fleeing, hideout, Monster House

struct Bounty {
    Job job;           // status and subtype are not kept
    std::string token;
    uint16_t item = 0;  // the bonus beating this team pays (0: none)
    bool attempted = false;
    std::string team;
    bool operator==(const Bounty&) const = default;
};
struct Run {  // the team on a floor
    uint16_t floor_key = 0;  // dungeon << 8 | floor
    bool pending = false;    // the game's completion is waiting to be announced
    std::string token;
    std::vector<invasion::Invader> up;  // the outlaw and followers still up
    uint8_t waiting = 0;                // followers not yet placed
    bool operator==(const Run&) const = default;
};
struct State {
    bool made_today = false;
    std::vector<Bounty> list;
    std::optional<Run> run;
    bool operator==(const State&) const = default;
};

constexpr size_t kMaxBounties = 8, kMaxState = 20000;

std::string encode(const State& s);
std::optional<State> parse(std::string_view text);  // nothing out of range, nothing left over
// Species ids to try with the game's job check, best first: the species, for a female id the female of its ordinary
// form, then the ordinary form (spike results, Q3).
std::vector<uint16_t> species_candidates(uint16_t species);
// The first plain arrest job of the board in a cleared dungeon.
std::optional<size_t> choose(std::span<const Job> board, const std::function<bool(uint8_t)>& cleared);
// Forgets bounties whose job is on neither list, and a run of a forgotten bounty.
void prune(State& s, std::span<const Job> board, std::span<const Job> accepted);
// Slots of the job list holding a bounty that was tried and not completed, highest first.
std::vector<size_t> failed(const State& s, std::span<const Job> accepted);

}  // namespace bounty
