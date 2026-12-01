// Co-op mode (docs/COOP.md, coop.hpp).
// Camera: with EOS_COOP_CAMERA_SLOT=N (testing only) the dungeon camera's position follows team slot N while the camera
// target (display_data::camera_target, read by many checks) stays the leader.
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "coop.hpp"
#include "ntr/recomp.h"

namespace cfie {
bool coop = false;
std::atomic<int> coop_acting_slot{-1};
std::atomic<bool> coop_enemy_in_view{false};
std::atomic<int> coop_request_pass{0};
}  // namespace cfie

namespace {
constexpr uint32_t kDungeonPtr = 0x02354138, kLeaderPtr = 0x0235415C;
constexpr uint32_t kTeamEntities = 0x12B28;  // dungeon + this: the team's 4 entity pointers

int camera_slot() {
    static const int slot = [] {
        const char* s = std::getenv("EOS_COOP_CAMERA_SLOT");
        return s ? std::atoi(s) : 0;
    }();
    return slot;
}

// In UpdateCamera r5 = the camera target. The entity whose position the camera takes instead, or 0 for the game's own.
uint32_t camera_entity(NtrCpu* c) {
    const int slot = camera_slot();
    if (slot <= 0 || slot > 3) return 0;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d || c->r[5] != ntr_rd32(c, kLeaderPtr)) return 0;
    const uint32_t e = ntr_rd32(c, d + kTeamEntities + 4u * uint32_t(slot));
    return e && ntr_rd32(c, e) == 1 ? e : 0;  // (entity type 1 = monster)
}

// The team slot (0-3) of `entity`, or -1.
int team_slot(NtrCpu* c, uint32_t entity) {
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d || !entity) return -1;
    for (int i = 0; i < 4; i++)
        if (ntr_rd32(c, d + kTeamEntities + 4u * uint32_t(i)) == entity) return i;
    return -1;
}
}  // namespace

namespace coop {
int owner(NtrCpu* c, uint32_t entity) {
    if (!cfie::coop) return -1;
    const int slot = team_slot(c, entity);
    return slot == 0 || slot == 1 ? slot : -1;
}

void note_leader_frame(NtrCpu* c) {
    switch_to(c, ntr_rd32(c, kLeaderPtr));
    if (!cfie::coop) return;
    const bool seen = enemy_in_view(c);
    if (cfie::coop_enemy_in_view.exchange(seen, std::memory_order_relaxed) != seen && std::getenv("EOS_COOP_TRACE"))
        std::fprintf(stderr, "coop: enemy %s (frame %u)\n", seen ? "in view" : "gone", ntr_rd32(c, 0x022A3E8C));
}

void switch_to(NtrCpu* c, uint32_t entity) {
    const int slot = cfie::coop ? team_slot(c, entity) : -1;
    const bool changed = cfie::coop_acting_slot.exchange(slot, std::memory_order_relaxed) != slot;
    if (changed && slot >= 0) {
        constexpr uint32_t kInput = 0x0237D294;  // DUNGEON_BUTTON_INPUT: +0 held, +2 pressed
        ntr_wr16(c, kInput, 0);
        ntr_wr16(c, kInput + 2, 0);
    }
    if (changed && std::getenv("EOS_COOP_TRACE")) {
        const uint32_t d = ntr_rd32(c, kDungeonPtr);
        int pos[2][2] = {{-1, -1}, {-1, -1}};
        for (int i = 0; i < 2 && d; i++)
            if (const uint32_t e = ntr_rd32(c, d + kTeamEntities + 4u * uint32_t(i)))
                pos[i][0] = int16_t(ntr_rd16(c, e + 4)), pos[i][1] = int16_t(ntr_rd16(c, e + 6));
        std::fprintf(stderr, "coop: slot %d acts (frame %u), slot 0 at %d,%d, slot 1 at %d,%d\n", slot, ntr_rd32(c, 0x022A3E8C),
                     pos[0][0], pos[0][1], pos[1][0], pos[1][1]);
    }
}
}  // namespace coop

// Simultaneous moves (COOP.md step 2b): the game shows pending moves (DisplayActions) before each leader turn, and team control
// before each member's turn, with a camera move to the member. In co-op player 2's turn skips both: player 1's move stays
// pending, player 2 chooses on the same picture, and both moves (with the AI's) are shown together on player 1's next turn.
static bool player2_turn(NtrCpu* c) {
    return cfie::coop && team_slot(c, ntr_rd32(c, kLeaderPtr)) == 1;
}
extern "C" int eos_coop_skip_display(NtrCpu* c) {  // RunLeaderTurn 0x022ECD48 `bl DisplayActions` (r0 = shown anything)
    if (!player2_turn(c)) return 0;
    c->r[0] = 0;
    return 1;
}
extern "C" int eos_coop_skip_camera(NtrCpu* c) {  // SetLeaderAction 0x022F18E0 `bl TryPointCameraToMonster` (the leader)
    return player2_turn(c) ? 1 : 0;
}

// SetLeaderAction's frame loop, after its top (0x022F1AC4, `jump` to the pass-turn path 0x022F1D48: SetLeaderActionFields(1),
// dungeon::pass_turn): free roam's pass for the acting slot, when main.cpp asked for it (cfie::coop_request_pass).
extern "C" int eos_coop_pass(NtrCpu* c) {
    const int want = cfie::coop_request_pass.load(std::memory_order_relaxed);
    if (!want || !cfie::coop) return 0;
    cfie::coop_request_pass.store(0, std::memory_order_relaxed);
    if (want - 1 != team_slot(c, ntr_rd32(c, kLeaderPtr))) return 0;  // (stale: another slot's turn by now)
    if (std::getenv("EOS_COOP_TRACE")) std::fprintf(stderr, "coop: slot %d passes (frame %u)\n", want - 1, ntr_rd32(c, 0x022A3E8C));
    return 1;
}

// RunFractionalTurn's partner AI loops skip a monster whose "leader" flag (monster +7) is set: a player-owned member is
// skipped the same way, its turns come from its player (eos_tc_partners).
extern "C" void eos_coop_ai_skip_r4(NtrCpu* c) {  // 0x022EC75C `cmp r0, #0` (entity r4)
    if (coop::owner(c, c->r[4]) >= 0) c->r[0] = 1;
}
extern "C" void eos_coop_ai_skip_r7(NtrCpu* c) {  // 0x022EC8FC `cmp r0, #0` (entity r7)
    if (coop::owner(c, c->r[7]) >= 0) c->r[0] = 1;
}


// UpdateCamera (EU 0x022E3874), before each store of the camera's position (r2 = the target's value):
extern "C" void eos_coop_camera_tile_x(NtrCpu* c) {   // 0x022E38FC `strh r2, [r4]`
    if (const uint32_t e = camera_entity(c)) c->r[2] = uint32_t(int32_t(int16_t(ntr_rd16(c, e + 4))));
}
extern "C" void eos_coop_camera_tile_y(NtrCpu* c) {   // 0x022E3904 `strh r2, [r4, #2]`
    if (const uint32_t e = camera_entity(c)) c->r[2] = uint32_t(int32_t(int16_t(ntr_rd16(c, e + 6))));
}
extern "C" void eos_coop_camera_pixel_x(NtrCpu* c) {  // 0x022E3914 `strh r2, [r4, #8]`
    if (const uint32_t e = camera_entity(c)) c->r[2] = uint32_t((int32_t(ntr_rd32(c, e + 0xC)) >> 8) - 0x80);
}
extern "C" void eos_coop_camera_pixel_y(NtrCpu* c) {  // 0x022E3924 `strh r2, [r4, #0xa]`
    if (const uint32_t e = camera_entity(c)) c->r[2] = uint32_t((int32_t(ntr_rd32(c, e + 0x10)) >> 8) - 0x6C);
}
