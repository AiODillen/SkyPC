// The dungeon's team list drawn by the port over the single screen: a left-centred column of rows with the member's sprite,
// name, level and HP numbers (cut out of the game's own "Team stats" top screen, so they keep the game's font) and HP / XP
// bars from the monsters' data in guest memory. EU addresses; see docs/EOS_STATUS.md.
#pragma once

#include <cstdint>
#include <vector>

#include "ntr/runtime.hpp"
#include "video.hpp"

namespace eos {

struct TeamMember {
    int species = 0;      // the monster id
    int slot = 0;         // 0-3: which card of the top screen's team stats shows it
    int level = 0;
    int hp = 0, max_hp = 0;
    int exp = 0;          // total experience points
    int exp_level_start = -1, exp_next = -1;  // total exp to reach this level / the next one (-1: not known)
};

// The option byte "Top screen" (1 = Team stats) in the game's options (0x022AB9E0 + 2).
constexpr uint32_t kTopScreenOption = 0x022AB9E2;
constexpr uint32_t kDungeonPtr = 0x02354138;  // DUNGEON_PTR (overlay 29)

// The team members of the running dungeon (up to four), from the monster slots of the entity table. Returns how many.
int read_team(ntr::Runtime& rt, TeamMember out[4]);

// The overlay items for these members over the main view `main` (window pixels). Empty for no members.
std::vector<video::OverlayItem> team_items(const TeamMember* members, int count, const video::Rect& main);

}  // namespace eos
