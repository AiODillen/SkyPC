// Friend rescue (SOS and A-OK mail) is removed (owner, 2026-12-04). Europe. No dungeon allows rescue attempts, so a defeat
// asks nothing, and the title menu has no "Friend Rescue" and no "Go Rescue". The title entries of a save that is already
// waiting for rescue, was rescued or is on a rescue stay (0x0A, 0x0B, 0x0D, 0x0E), so that it can get out of that state.
// EOS_RESCUE_TRACE=1 logs both.
#include <cstdio>
#include <cstdlib>

#include "ntr/recomp.h"

namespace {
constexpr uint32_t kDungeonIdMask = 0xff, kFriendRescue = 0x0F, kGoRescue = 0x0C;
bool tracing() {
    static const bool on = std::getenv("EOS_RESCUE_TRACE") != nullptr;
    return on;
}
}  // namespace

extern "C" int eos_no_rescue_attempts(NtrCpu* c) {  // GetMaxRescueAttempts(dungeon): -1, rescues are off
    if (tracing()) std::fprintf(stderr, "rescue: none offered (dungeon %u)\n", unsigned(c->r[0] & kDungeonIdMask));
    c->r[0] = 0xffffffff;
    return 1;
}
extern "C" int eos_no_rescue_menu(NtrCpu* c) {  // AddMainMenuOption(action, enabled)
    if (c->r[0] != kFriendRescue && c->r[0] != kGoRescue) return 0;
    if (tracing()) std::fprintf(stderr, "rescue: menu entry %u hidden\n", unsigned(c->r[0]));
    return 1;
}
