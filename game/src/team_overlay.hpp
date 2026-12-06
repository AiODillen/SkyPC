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

// The address of the roster row (4 team_member of 104 bytes) the names are read from: `active_roster` (the team table's pointer
// at +0x984C) when it is the start of one of the three rows of active_team_rosters, else the main team's row.
constexpr uint32_t kRosterOffset = 0x936C, kRosterStride = 104;  // active_team_rosters in the team table; sizeof(team_member)
constexpr uint32_t kActiveRosterPtr = 0x984C;                    // team_member* active_roster: the row of the team in play
inline uint32_t active_roster_row(uint32_t table, uint32_t active_roster) {
    const uint32_t first = table + kRosterOffset, end = first + 3 * 4 * kRosterStride;
    // (a pointer that is not at the start of one of the three rows is not trusted: the main team's row)
    if (active_roster < first || active_roster >= end || (active_roster - first) % (4 * kRosterStride) != 0) return first;
    return active_roster;
}

// The team members of the running dungeon (up to four), from the monster slots of the entity table. Returns how many.
int read_team(ntr::Runtime& rt, TeamMember out[4]);

// The open windows (menus, message boxes) on the dungeon's screen (SCREEN_MAIN, engine A), as DS pixel rectangles
// [x0, x1) x [y0, y1) of the 256 x 192 screen, from WINDOW_LIST. Returns how many (up to 20).
struct WindowRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
int read_main_windows(ntr::Runtime& rt, WindowRect out[20], uint32_t skip_slots = 0);  // skip_slots: bit i = leave slot i out

// The dungeon map as the game draws it on the dungeon's screen (engine A background 1, 8bpp): `cells` are the layer's tilemap
// entries as the game wrote them (cfie::minimap_cells); the map is columns 1-28, rows 1-16, so 224 x 128 pixels into `rgba`
// (premultiplied, transparent where the game draws nothing). Returns whether any of it shows.
constexpr int kMinimapW = 224, kMinimapH = 128;
// Floor tile (x, y) is at map pixel (4x, 4y + kMinimapTileY): the game's map is drawn 8 pixels higher than its columns are (measured
// against the floor's tiles on every Beach Cave floor and the leader icon sprite; tile rows 0-1, the floor's border, are off the map).
constexpr int kMinimapTileY = -8;
bool read_minimap(ntr::Runtime& rt, const uint16_t (&cells)[32][32], uint8_t* rgba);
// The same from cells whose characters were copied (pixels[y][x] = 64 palette indices; cfie::minimap_kept_px), colours as now.
bool read_minimap(ntr::Runtime& rt, const uint16_t (&cells)[32][32], const uint8_t (&pixels)[32][32][64], uint8_t* rgba);
// The part of the 56 x 32 floor its rooms and corridors (normal floor tiles) take, plus a tile around it (tiles, inclusive), for
// the map to show just that. Returns false outside a dungeon or on a floor without any.
struct FloorExtent {
    int x0 = 0, y0 = 0, x1 = 55, y1 = 31;
};
bool read_floor_extent(ntr::Runtime& rt, FloorExtent& out);

}  // namespace eos
