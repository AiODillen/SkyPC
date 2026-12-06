#include "team_overlay.hpp"

#include <algorithm>
#include <cstring>

namespace eos {

namespace {

bool in_ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }

// Entity table inside the dungeon struct (struct dungeon + 0x12B28), the slot list at its start; the monster info is
// entity + 0xB4. Monster fields: 0x6 is_not_team_member, 0xA level, 0x10 hp, 0x12 max_hp_stat, 0x16 max_hp_boost, 0x20 exp.
constexpr uint32_t kEntityTable = 0x12B28, kInfoOffset = 0xB4;
// The nickname is in the team table: struct team_member active_team_rosters[3][4] at +0x936C (104 bytes each; the main team is the
// first row), name[10] at +0x5E.
constexpr uint32_t kRosterName = 0x5E;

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
            // The team in play: the main team, or a special episode's (Bidoof and Snover are not the hero and partner of the
            // main story; issue #2 showed the main team's names on their cards).
            const uint32_t row = active_roster_row(table, rt.peek32(table + kActiveRosterPtr));
            for (int k = 0; k < 10; k++) {
                const uint8_t c = rt.peek8(row + kRosterStride * uint32_t(slot) + kRosterName + uint32_t(k));
                if (!c) break;
                m.name[k] = (c >= 0x20 && c < 0x7F) ? char(c) : '?';
            }
        }
    }
    return n;
}

// WINDOW_LIST (EU 0x022A921C): 20 windows of 0xE0 bytes; window_params at +0 (x, y, width, height in 8-pixel units at
// +4..+7, screen at +8), valid at +0xB6 (0: unused).
int read_main_windows(ntr::Runtime& rt, WindowRect out[20], uint32_t skip_slots) {
    constexpr uint32_t kWindowList = 0x022A921C, kWindowSize = 0xE0;
    int n = 0;
    for (uint32_t i = 0; i < 20; i++) {
        const uint32_t w = kWindowList + i * kWindowSize;
        if (!rt.peek8(w + 0xB6) || rt.peek8(w + 0x8) != 0 || (skip_slots >> i & 1)) continue;
        const int x = rt.peek8(w + 4) * 8, y = rt.peek8(w + 5) * 8;
        out[n++] = {x, y, x + int(rt.peek8(w + 6)) * 8, y + int(rt.peek8(w + 7)) * 8};
    }
    return n;
}

// The colours: background 1's 8bpp characters (char base from BG1CNT 0x0400000A) use extended palette slot 1 (3 with BG1CNT
// bit 13), palette = entry >> 12, while DISPCNT bit 30 is set; else the plain BG palette at 0x05000000.
namespace {
bool draw_minimap(ntr::Runtime& rt, const uint16_t (&cells)[32][32], const uint8_t (*copied)[32][64], uint8_t* rgba);
}
bool read_minimap(ntr::Runtime& rt, const uint16_t (&cells)[32][32], uint8_t* rgba) { return draw_minimap(rt, cells, nullptr, rgba); }
bool read_minimap(ntr::Runtime& rt, const uint16_t (&cells)[32][32], const uint8_t (&pixels)[32][32][64], uint8_t* rgba) {
    return draw_minimap(rt, cells, pixels, rgba);
}
namespace {
bool draw_minimap(ntr::Runtime& rt, const uint16_t (&cells)[32][32], const uint8_t (*copied)[32][64], uint8_t* rgba) {
    std::memset(rgba, 0, size_t(kMinimapW) * kMinimapH * 4);
    const uint32_t cnt = rt.peek16(0x0400000A), chars = 0x06000000 + ((cnt >> 2) & 0xF) * 0x4000;
    const bool ext = (rt.peek32(0x04000000) & (1u << 30)) != 0;
    const uint32_t slot = (cnt & 0x2000) ? 3 : 1;
    uint32_t colours[16][256];
    bool loaded[16] = {};
    bool any = false;
    for (int row = 0; row < kMinimapH / 8; row++)
        for (int col = 0; col < kMinimapW / 8; col++) {
            const uint16_t e = cells[row + 1][col + 1];
            const uint32_t ch = e & 0x3FF, pal = e >> 12;
            if (ch == 0) continue;
            if (!loaded[pal]) {
                for (uint32_t i = 0; i < 256; i++) {
                    const uint32_t c = ext ? rt.peek_bg_ext_palette(slot * 0x2000 + pal * 512 + i * 2) : rt.peek16(0x05000000 + i * 2);
                    const uint32_t r = (c & 31) * 255 / 31, g = (c >> 5 & 31) * 255 / 31, b = (c >> 10 & 31) * 255 / 31;
                    colours[pal][i] = r | g << 8 | b << 16 | 0xFFu << 24;
                }
                loaded[pal] = true;
            }
            uint8_t pixels[64];
            if (copied) std::memcpy(pixels, copied[row + 1][col + 1], 64);
            else for (uint32_t i = 0; i < 16; i++) {
                const uint32_t w = rt.peek32(chars + ch * 64 + i * 4);
                std::memcpy(pixels + i * 4, &w, 4);
            }
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++) {
                    const uint8_t index = pixels[((e & 0x800) ? 7 - y : y) * 8 + ((e & 0x400) ? 7 - x : x)];
                    if (!index) continue;
                    std::memcpy(rgba + (size_t(row * 8 + y) * kMinimapW + size_t(col * 8 + x)) * 4, &colours[pal][index], 4);
                    any = true;
                }
        }
    return any;
}
}  // namespace

// The tiles: dungeon + 0x40E0 (gen_info + 0x1C), 32 rows of 56, 20 bytes each; terrain type in bits 0-1 (1: normal floor).
bool read_floor_extent(ntr::Runtime& rt, FloorExtent& out) {
    const uint32_t dungeon = rt.peek32(kDungeonPtr);
    if (!in_ram(dungeon)) return false;
    FloorExtent e{56, 32, -1, -1};
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 56; x++)
            if ((rt.peek16(dungeon + 0x40E0 + uint32_t(y * 56 + x) * 20) & 3) == 1) {
                e.x0 = std::min(e.x0, x), e.y0 = std::min(e.y0, y);
                e.x1 = std::max(e.x1, x), e.y1 = std::max(e.y1, y);
            }
    if (e.x1 < 0) return false;
    out = {std::max(e.x0 - 1, 0), std::max(e.y0 - 1, 0), std::min(e.x1 + 1, 55), std::min(e.y1 + 1, 31)};
    return true;
}

}  // namespace eos
