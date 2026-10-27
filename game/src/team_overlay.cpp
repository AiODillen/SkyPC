#include "team_overlay.hpp"

#include <algorithm>

namespace eos {

namespace {

bool in_ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }

// Entity table inside the dungeon struct (struct dungeon + 0x12B28), the slot list at its start; the monster info is
// entity + 0xB4. Monster fields: 0x6 is_not_team_member, 0xA level, 0x10 hp, 0x12 max_hp_stat, 0x16 max_hp_boost, 0x20 exp.
constexpr uint32_t kEntityTable = 0x12B28, kInfoOffset = 0xB4;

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
        m.slot = slot;
        m.species = int(rt.peek16(info + 0x2));
        m.level = int(rt.peek8(info + 0xA));
        m.hp = int(int16_t(rt.peek16(info + 0x10)));
        m.max_hp = int(int16_t(rt.peek16(info + 0x12))) + int(int16_t(rt.peek16(info + 0x16)));
        m.exp = int(rt.peek32(info + 0x20));
    }
    return n;
}

std::vector<video::OverlayItem> team_items(const TeamMember* members, int count, const video::Rect& main) {
    std::vector<video::OverlayItem> items;
    if (count <= 0 || main.w <= 0) return items;
    const float rh = main.h * 0.14f, pad = rh * 0.07f, panel_w = main.w * 0.30f, gap = rh * 0.08f;
    const float x0 = main.x + main.w * 0.012f;
    float y = main.y + (main.h - (rh * count + gap * (count - 1))) / 2;
    const float sprite = rh - 2 * pad, ra = panel_w - sprite - 3 * pad;  // the right column's width
    auto bar = [&](float x, float yy, float w, float h, float r, float g, float b) {
        video::OverlayItem it;
        it.kind = video::OverlayItem::Bar;
        it.dst = {x, yy, w, h};
        it.r = r, it.g = g, it.b = b;
        items.push_back(it);
    };
    auto region = [&](float x, float yy, float w, float h, video::Rect src) {
        video::OverlayItem it;
        it.kind = video::OverlayItem::Region;
        it.dst = {x, yy, w, h};
        it.screen = 0;  // the top screen: where the game draws the team stats
        it.src = src;
        items.push_back(it);
    };
    for (int i = 0; i < count; i++, y += rh + gap) {
        const TeamMember& m = members[i];
        const float ox = 2 + (m.slot % 2) * 128, oy = 2 + (m.slot / 2) * 96;  // the card on the top screen
        bar(x0, y, panel_w, rh, 0.07f, 0.09f, 0.15f);                          // row background
        bar(x0 + pad - 1, y + pad - 1, sprite + 2, sprite + 2, 0.55f, 0.62f, 0.78f);  // sprite frame
        region(x0 + pad, y + pad, sprite, sprite, {ox + 71, oy + 7, 46, 46});
        const float k = ra / 110.0f, rx = x0 + 2 * pad + sprite;
        float ry = y + pad;
        region(rx, ry, 82 * k, 11 * k, {ox + 6, oy + 55, 82, 11});  // name and gender
        ry += 11 * k + pad * 0.5f;
        region(rx, ry, ra, 13 * k, {ox + 6, oy + 70, 110, 13});     // Lv and HP numbers
        ry += 13 * k + pad;
        const float bh = std::max(4.0f, rh * 0.07f);
        const float f = m.max_hp > 0 ? std::clamp(float(m.hp) / float(m.max_hp), 0.0f, 1.0f) : 0.0f;
        bar(rx, ry, ra, bh, 0.15f, 0.15f, 0.17f);
        if (f > 0) {
            if (f > 0.5f) bar(rx, ry, ra * f, bh, 0.25f, 0.85f, 0.30f);
            else if (f > 0.25f) bar(rx, ry, ra * f, bh, 0.95f, 0.80f, 0.20f);
            else bar(rx, ry, ra * f, bh, 0.90f, 0.20f, 0.20f);
        }
        ry += bh + pad * 0.6f;
        if (m.exp_next > m.exp_level_start && m.exp_level_start >= 0) {  // the experience bar, when the level table is known
            const float xf = std::clamp(float(m.exp - m.exp_level_start) / float(m.exp_next - m.exp_level_start), 0.0f, 1.0f);
            bar(rx, ry, ra, bh * 0.7f, 0.15f, 0.15f, 0.17f);
            if (xf > 0) bar(rx, ry, ra * xf, bh * 0.7f, 0.30f, 0.55f, 1.0f);
        }
    }
    return items;
}

}  // namespace eos
