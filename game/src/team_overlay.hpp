// The dungeon's team as data for the port's own team panel (ui::TeamPanelView, drawn by the UI over the single screen): each
// member's nickname, level, HP and experience, read from the game's memory (the monsters of the running dungeon and the team
// table). Nothing is taken from either DS screen. EU addresses; see docs/EOS_STATUS.md.
#pragma once

#include <cstdint>

#include "ntr/runtime.hpp"

namespace eos {

struct TeamMember {
    int species = 0;      // the monster id
    int slot = 0;         // 0-3: the member's place in the dungeon's entity table (and in the team)
    char name[11] = {};   // the nickname, ASCII (the game's 10 character field)
    int level = 0;
    int hp = 0, max_hp = 0;
    int exp = 0;          // total experience points
    int exp_level_start = -1, exp_next = -1;  // total exp to reach this level / the next one (-1: not known)
    bool leader = false;
};

constexpr uint32_t kDungeonPtr = 0x02354138;        // DUNGEON_PTR (overlay 29)
constexpr uint32_t kTeamMemberTablePtr = 0x020B138C;  // TEAM_MEMBER_TABLE_PTR (arm9)

// The team members of the running dungeon (up to four), from the monster slots of the entity table. Returns how many.
int read_team(ntr::Runtime& rt, TeamMember out[4]);

// The open windows (menus, message boxes) on the dungeon's screen (SCREEN_MAIN, engine A), as DS pixel rectangles
// [x0, x1) x [y0, y1) of the 256 x 192 screen, from WINDOW_LIST. Returns how many (up to 20).
struct WindowRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
int read_main_windows(ntr::Runtime& rt, WindowRect out[20]);

}  // namespace eos
