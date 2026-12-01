// Co-op mode (docs/COOP.md). Step 1, the camera check: with EOS_COOP_CAMERA_SLOT=N (testing only) the dungeon camera's
// position follows team slot N while the camera target (display_data::camera_target, read by many checks) stays the leader.
#include <cstdint>
#include <cstdlib>

#include "ntr/recomp.h"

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
}  // namespace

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
