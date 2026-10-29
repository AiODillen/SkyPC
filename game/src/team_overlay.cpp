#include "team_overlay.hpp"

#include <cstring>

namespace eos {

namespace {

bool in_ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }

// Entity table inside the dungeon struct (struct dungeon + 0x12B28), the slot list at its start; the monster info is
// entity + 0xB4. Monster fields: 0x6 is_not_team_member, 0xA level, 0x10 hp, 0x12 max_hp_stat, 0x16 max_hp_boost, 0x20 exp.
constexpr uint32_t kEntityTable = 0x12B28, kInfoOffset = 0xB4;
// The nickname is in the team table: struct team_member active_team_rosters[3][4] at +0x936C (104 bytes each; the main team is the
// first row), name[10] at +0x5E.
constexpr uint32_t kRosterOffset = 0x936C, kRosterStride = 104, kRosterName = 0x5E;

}  // namespace

int read_team(ntr::Runtime& rt, TeamMember out[4]) {
    const uint32_t dungeon = rt.peek32(kDungeonPtr);
    if (!in_ram(dungeon)) return 0;
    int n = 0;
    for (int slot = 0; slot < 4; slot++) {
        const uint32_t entity = rt.peek32(dungeon + kEntityTable + 4u * slot);
        if (!in_ram(entity)) continue;
        const uint32_t info = rt.peek32(entity + kInfoOffset);
        if (!in_ram(info) || rt.peek8(info + 0x6)) continue;  // not on the team (an ally NPC or an enemy)
        TeamMember& m = out[n++];
        std::memset(m.name, 0, sizeof m.name);
        m.slot = slot;
        m.species = int(rt.peek16(info + 0x2));
        m.level = int(rt.peek8(info + 0xA));
        m.hp = int(int16_t(rt.peek16(info + 0x10)));
        m.max_hp = int(int16_t(rt.peek16(info + 0x12))) + int(int16_t(rt.peek16(info + 0x16)));
        m.exp = int(rt.peek32(info + 0x20));
        m.leader = rt.peek8(info + 0x7) != 0;
        const uint32_t table = rt.peek32(kTeamMemberTablePtr);
        if (in_ram(table)) {
            for (int k = 0; k < 10; k++) {
                const uint8_t c = rt.peek8(table + kRosterOffset + kRosterStride * uint32_t(slot) + kRosterName + uint32_t(k));
                if (!c) break;
                m.name[k] = (c >= 0x20 && c < 0x7F) ? char(c) : '?';
            }
        }
    }
    return n;
}

// WINDOW_LIST (EU 0x022A921C): 20 windows of 0xE0 bytes; window_params at +0 (x, y, width, height in 8-pixel units at
// +4..+7, screen at +8), valid at +0xB6 (0: unused).
int read_main_windows(ntr::Runtime& rt, WindowRect out[20]) {
    constexpr uint32_t kWindowList = 0x022A921C, kWindowSize = 0xE0;
    int n = 0;
    for (uint32_t i = 0; i < 20; i++) {
        const uint32_t w = kWindowList + i * kWindowSize;
        if (!rt.peek8(w + 0xB6) || rt.peek8(w + 0x8) != 0) continue;
        const int x = rt.peek8(w + 4) * 8, y = rt.peek8(w + 5) * 8;
        out[n++] = {x, y, x + rt.peek8(w + 6) * 8, y + rt.peek8(w + 7) * 8};
    }
    return n;
}

}  // namespace eos
