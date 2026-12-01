#pragma once
// Co-op (docs/COOP.md; coop_hooks.cpp): two players in a dungeon. Team slot 0 (the leader) is player 1, slot 1 player 2,
// slots 2-3 the AI. Built on Complete Team Control's manual mode (speed_hooks.cpp eos_tc_*), which co-op keeps on.
#include <atomic>
#include <cstdint>

struct NtrCpu;

namespace cfie {
extern bool coop;                         // setting game.coop (an emulation setting: it changes the game)
extern std::atomic<int> coop_acting_slot;  // the team slot whose turn takes input now (SetLeaderAction); -1 none
}  // namespace cfie

namespace coop {
// The player (0 = player 1, 1 = player 2) who plays team member `entity`, or -1 for the AI (and when co-op is off).
int owner(NtrCpu* c, uint32_t entity);
// SetLeaderAction's per-frame loop (speed_hooks.cpp eos_move_combo): publishes the acting slot for the input router. On the
// first frame of another slot's turn the dungeon input (DUNGEON_BUTTON_INPUT) is cleared: this frame's input was routed for
// the slot before (the router learns the slot only now), so the turn waits a frame and takes its own player's input.
void note_leader_frame(NtrCpu* c);
// Team control hands the turn to `entity` (speed_hooks.cpp eos_tc_partners): the same publish and clear at once, since the
// next turn may read its input in this same frame.
void switch_to(NtrCpu* c, uint32_t entity);
}  // namespace coop
