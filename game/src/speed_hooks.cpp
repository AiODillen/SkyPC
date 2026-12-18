// Dungeon speed and text speed (Settings > Game; GOALS.md QoL tier 1). The game's own durations are shortened, the game does
// not run more frames: walking moves further per frame, pauses count down faster, animations and the battle log advance
// several steps a frame. The idea and the patch sites follow eos-eu-speedup (steph-lion, MIT; docs/LICENSING.md); the code is
// our own, as hooks (hooks.txt "Speed"). EU addresses from the pmd-sky build. At 1x every hook leaves the game as it is, so
// replays of dumps made before these settings stay exact.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <algorithm>
#include <atomic>
#include <vector>

#include "cfie_game.hpp"
#include "coop.hpp"
#include "bounty.hpp"
#include "invasion.hpp"
#include "native_ui_model.hpp"
#include "item_info.hpp"
#include "ntr/recomp.h"

namespace cfie {
std::atomic<int> request_move{0};
std::atomic<uint32_t> l_held_frame{0};
int dungeon_speed = 1;
int text_speed = 1;
bool no_tips = false, weather_no_stop = false, short_camera_pauses = false, fast_chimecho = false;
extern bool team_control;
}  // namespace cfie

namespace {
constexpr uint32_t kFramesSinceLaunch = 0x022A3E8C;  // FRAMES_SINCE_LAUNCH (EU)
constexpr uint32_t kUpdateAlertBox = 0x02030568;
constexpr uint32_t kSwitchAnimation = 0x0201C4F4;   // SwitchAnimationControlToNextFrame
constexpr uint32_t kTextInstant = 0x400;            // the text engine's "show all at once" step

// AdvanceFrame (ov29) only runs while a dungeon is played: the guest frame it last ran in tells animations apart from the
// ground's (cutscenes keep their timing). Guest state only, so a replay decides the same.
uint32_t last_dungeon_frame = 0xFFFF0000u;

int dungeon_mult(NtrCpu* c) {
    const int n = cfie::dungeon_speed;
    if (n <= 1) return 1;
    return ntr_rd32(c, kFramesSinceLaunch) - last_dungeon_frame <= 2 ? n : 1;
}

// Calls `fn` (whose `instead` hook is the caller) n - 1 more times after the game's own call, with the same arguments.
// `busy` stops the hook from repeating the repeated calls.
template <typename Stop>
int repeat(NtrCpu* c, uint32_t fn, bool& busy, Stop stop) {
    if (busy) return 0;
    const int n = dungeon_mult(c);
    if (n <= 1) return 0;
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    busy = true;
    for (int i = 0; i < n; ++i) {
        std::memcpy(c->r, saved, sizeof saved);
        ntr_call(c, fn);
        if (stop(saved)) break;
    }
    busy = false;
    std::memcpy(c->r, saved, sizeof saved);
    return 1;
}
}  // namespace

// AdvanceFrame (ov29 EU 0x022EA990), before: a dungeon frame.
extern "C" void eos_speed_dungeon_frame(NtrCpu* c) { last_dungeon_frame = ntr_rd32(c, kFramesSinceLaunch);
}

// Walking: "bl GetSpeedOption; cmp r0,#0; movne r1,#2; moveq r1,#1" then the store of r1 (the pixels per frame multiplier;
// a tile is 24 px, every product up to 8 divides it). Point hooks before that store.
extern "C" void eos_speed_walk(NtrCpu* c) {
    if (cfie::dungeon_speed > 1) c->r[1] *= uint32_t(cfie::dungeon_speed);
}

// WaitUntilAlertBoxPauseIsOver: before `cmp r0, #180`, r0 = the message timer (240 after LogMessage, waits while >= 180, so 60
// frames). The wait becomes 60 / n frames: r0 is compared as if the threshold were 240 - 60 / n (r0 is not used after it).
extern "C" void eos_speed_alert_pause(NtrCpu* c) {
    const int n = cfie::dungeon_speed;
    if (n > 1) c->r[0] = uint32_t(int32_t(c->r[0]) - 60 + 60 / n);
}

// HandleFloorCard: before `sub r5, r5, #1` (frames left on the floor's title card).
extern "C" void eos_speed_floor_card(NtrCpu* c) {
    if (cfie::dungeon_speed > 1) c->r[5] -= uint32_t(cfie::dungeon_speed - 1);
}

// HandleFadesDungeon: after `ldr rX, [r4, #0x94]` (brightness change per frame; the result is clamped by the game).
extern "C" void eos_speed_fade_r0(NtrCpu* c) {
    if (cfie::dungeon_speed > 1) c->r[0] *= uint32_t(cfie::dungeon_speed);
}
extern "C" void eos_speed_fade_r1(NtrCpu* c) {
    if (cfie::dungeon_speed > 1) c->r[1] *= uint32_t(cfie::dungeon_speed);
}

// TryPointCameraToMonster: before `cmp r0, #60`, r0 = frames waited before the camera moves on. Short camera pauses
// (ReduceJumpcutPauseTime, Cipnit: `cmp r0, #12`): the count goes 5 times as fast.
extern "C" void eos_speed_camera_pause(NtrCpu* c) {
    if (cfie::dungeon_speed > 1) c->r[0] *= uint32_t(cfie::dungeon_speed);
    if (cfie::short_camera_pauses || cfie::team_control || cfie::coop) c->r[0] *= 5;  // (team control has the same change)
}

// Thrown items and projectiles move a fixed step per loop round and wait a frame (`bl AdvanceFrame`) each round: only every
// n-th round waits. A nonzero return skips the call (hooks.txt `jump` to the next instruction).
extern "C" int eos_speed_projectile(NtrCpu*) {
    static int rounds = 0;
    const int n = cfie::dungeon_speed;
    if (n <= 1) return 0;
    if (++rounds >= n) {
        rounds = 0;
        return 0;
    }
    return 1;
}

// UpdateAlertBox (battle log): while it prints or scrolls (state 2/3 at contents +4) it runs n times a frame.
extern "C" int eos_speed_alert_box(NtrCpu* c) {
    static bool busy = false;
    return repeat(c, kUpdateAlertBox, busy, [c](const uint32_t* r) {
        const uint32_t box = ntr_rd32(c, r[0] + 0xC);
        const uint32_t state = box ? ntr_rd32(c, box + 4) : 0;
        return state != 2 && state != 3;
    });
}

// SwitchAnimationControlToNextFrame: n animation steps a frame in a dungeon.
extern "C" int eos_speed_animation(NtrCpu* c) {
    static bool busy = false;
    return repeat(c, kSwitchAnimation, busy, [](const uint32_t*) { return false; });
}

// AnalyzeText: before `str r0, [r4, #0x80]`, r0 = characters shown per step (0x400 = all at once, kept).
extern "C" void eos_speed_text(NtrCpu* c) {
    const int n = cfie::text_speed;
    if (n <= 1 || c->r[0] >= kTextInstant) return;
    c->r[0] = n >= 5 ? kTextInstant : c->r[0] * uint32_t(n);
}

// ---- Fewer pauses (Settings > Game). Behaviour of the SkyTemple patches of the same names (GPL-3.0, docs/LICENSING.md), as hooks.

// DisplayDungeonTip (ov29 EU 0x0234DAF0), instead: no tip (DisableTips, Frostbyte: `bx lr` at its start).
extern "C" int eos_qol_dungeon_tip(NtrCpu*) { return cfie::no_tips ? 1 : 0; }

// NoWeatherStop (Frostbyte): ActivateEndOfTurnEffects' two weather-damage calls (ApplyDamageAndEffectsWrapper) clear a flag for
// their duration; LogMessage then skips its call that stops a running player (ov29_022F2FE4) once, and sets the flag again.
namespace { bool weather_stop = true; }
extern "C" void eos_qol_weather_begin(NtrCpu*) { if (cfie::weather_no_stop) weather_stop = false; }
extern "C" void eos_qol_weather_end(NtrCpu*) { weather_stop = true; }
extern "C" int eos_qol_weather_log(NtrCpu*) {
    if (weather_stop) return 0;
    weather_stop = true;
    return 1;  // (skip `bl ov29_022F2FE4`)
}

// FastChimecho (Chimecho Assembly, ov17; patch by "Anonymous"): the add / remove / make-leader states skip their sound and talk and
// go straight back to the list (state 0xC). Replaced instructions: `mov r3,#3` -> #0 (point hook after it), `mov r1,#0` -> #0xC,
// nop runs (jump hooks over them).
extern "C" void eos_qol_chimecho_r3(NtrCpu* c) { if (cfie::fast_chimecho) c->r[3] = 0; }
extern "C" void eos_qol_chimecho_r1(NtrCpu* c) { if (cfie::fast_chimecho) c->r[1] = 0xC; }
extern "C" void eos_qol_chimecho_r0(NtrCpu* c) { if (cfie::fast_chimecho) c->r[0] = 0xC; }
extern "C" void eos_qol_chimecho_r1eq(NtrCpu* c) { if (cfie::fast_chimecho && c->z) c->r[1] = 0xC; }  // (after `moveq r1, #0`)
extern "C" int eos_qol_chimecho_skip(NtrCpu*) { return cfie::fast_chimecho ? 1 : 0; }

// ---- Move keys (actions use_move_1..4; the idea of MoveShortcuts, Frostbyte). SetLeaderAction's per-frame button checks (EU 0x022F2694,
// before `ldr r0, =buttons`; r6 = the leader, r9 = its monster data): with a move key pending, continue at the game's own "use the set
// move" path (0x022F24D4, after L+A found the set move in r4), which checks PP and linked moves, prints the game's messages and sets
// the action. An empty slot is ignored.
// L + A/B/X/Y (setting game.move_combo; the idea of the move-shortcut ROM hacks): a point hook at the top of SetLeaderAction's
// per-frame loop (EU 0x022F1AC0, before the frame's button checks). While L is held, A/B/X/Y are taken out of DUNGEON_BUTTON_INPUT
// (held, pressed, released) so the game's own L+A / L+B / X / Y do not run; a new press asks for move 1-4, which eos_move_key below
// uses on the same frame. A press = pressed and not held on the previous leader frame (pressed alone repeats: the game derives it
// from the held bits cleared here).
namespace cfie { bool move_combo = false; }
namespace { uint16_t combo_prev_held = 0; }
extern "C" void eos_move_combo(NtrCpu* c) {
    coop::note_leader_frame(c);
    invasion::leader_frame(c);
    bounty::leader_frame(c);
    constexpr uint32_t kInput = 0x0237D294;  // DUNGEON_BUTTON_INPUT: +0 held, +2 pressed, +4, +6/+8 released
    constexpr uint16_t kL = 0x200, kFace[4] = {0x001, 0x002, 0x400, 0x800};  // A, B, X, Y
    if (ntr_rd16(c, kInput) & kL) cfie::l_held_frame.store(ntr_rd32(c, 0x022A3E8C), std::memory_order_relaxed);  // (FRAMES_SINCE_LAUNCH)
    if (!cfie::move_combo) return;
    const uint16_t held = ntr_rd16(c, kInput), pressed = ntr_rd16(c, kInput + 2);
    const uint16_t prev = combo_prev_held;
    combo_prev_held = held;
    if (!(held & kL)) return;
    for (int i = 0; i < 4; ++i)
        if ((pressed & kFace[i]) && !(prev & kFace[i])) { cfie::request_move = i + 1; break; }
    constexpr uint16_t kMask = uint16_t(~(0x001 | 0x002 | 0x400 | 0x800));
    for (uint32_t off = 0; off <= 8; off += 2) ntr_wr16(c, kInput + off, ntr_rd16(c, kInput + off) & kMask);
}

extern "C" int eos_move_key(NtrCpu* c) {
    const int n = cfie::request_move.exchange(0, std::memory_order_relaxed);
    if (n < 1 || n > 4) return 0;
    if ((ntr_rd8(c, c->r[9] + 0x124 + 8 * uint32_t(n - 1)) & 1) == 0) return 0;  // (move::flags0 bit 0: the slot holds a move)
    c->r[4] = uint32_t(n - 1);
    return 1;
}

// ---- Complete Team Control (setting game.team_control; after Cipnit's CompleteTeamControl v1.2.4, GPL-3.0 via SkyTemple). With the
// setting on, Start on the leader's turn switches manual mode: every team member's turn is played by the player, the controlled member
// being made "the leader" for its turn. Host state (manual, lockout timer, current leader), like the patch's overlay-36 bytes.
namespace {
constexpr uint32_t kDungeonPtr = 0x02354138, kLeaderPtr = 0x0235415C, kTurnTable = 0x02352E90;
constexpr uint32_t kTurnIndex = 0x02300978, kExecuteMovementBuffer = 0x02305A0C, kMovementCheck = 0x0230273C;
bool tc_manual = false;
uint8_t tc_timer = 0;
uint32_t tc_current = 0;

uint32_t first_member(NtrCpu* c) {
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    return d ? ntr_rd32(c, d + 0x12B28) : 0;
}
// The leader flag (monster +7) moves from `old_e` to `new_e`, and the leader pointer follows.
void change_leader(NtrCpu* c, uint32_t new_e, uint32_t old_e) {
    ntr_wr8(c, ntr_rd32(c, old_e + 0xB4) + 7, 0);
    ntr_wr8(c, ntr_rd32(c, new_e + 0xB4) + 7, 1);
    ntr_wr32(c, kLeaderPtr, new_e);
}
// Co-op (coop.hpp) is manual mode for good: every player-owned member's turn takes input, the AI plays the rest.
bool tc_on() { return cfie::team_control || cfie::coop; }
bool tc_manual_on() { return tc_on() && (tc_manual || cfie::coop); }
}  // namespace

namespace cfie {
bool team_control = false;
std::atomic<int> team_control_note{0};  // 1 = set to automatic, 2 = set to manual (main.cpp shows a toast)
}  // namespace cfie

// SetLeaderAction, after `ldrh r0, [r0, #2]` (buttons pressed this frame, EU 0x022F2898): Start on the first member's own turn switches
// the mode (once per 32 frames) and is used up.
extern "C" void eos_tc_mode_switch(NtrCpu* c) {
    if (!tc_on()) { tc_manual = false; return; }
    if (cfie::coop) return;  // (co-op: always manual; Start stays the game's)
    if (tc_timer > 0) --tc_timer;
    if (!(c->r[0] & 8)) return;
    const uint32_t first = first_member(c);
    if (!first || !ntr_rd32(c, first) || ntr_rd8(c, ntr_rd32(c, first + 0xB4) + 0x4A) != 0 || tc_timer > 0) return;
    tc_timer = 0x20;
    tc_manual = !tc_manual;
    cfie::team_control_note = tc_manual ? 2 : 1;
    c->r[0] = 0;
}

// RunLeaderTurn, after `ldrsh r0, [r0, r1]` (whether the leader acts this fraction, EU 0x022ECD04): a member that swapped places
// (monster flags bit 0x4000) loses this turn, as partners do in the game.
extern "C" void eos_tc_wait_check(NtrCpu* c) {
    if (!tc_on() || c->r[0] == 0) return;
    const uint32_t info = ntr_rd32(c, c->r[4] + 0xB4);
    const uint16_t f = ntr_rd16(c, info);
    if (f & 0x4000) {
        c->r[0] = 0;
        ntr_wr16(c, info, uint16_t(f & ~0x4000));
    }
}

// RunLeaderTurn around `bl ExecuteMonsterAction` (EU 0x022ECE38 / after it 0x022ECE3C): the first member is the leader while the
// action runs (a fainting member then ends the game only if it is the real leader), then control goes back.
extern "C" void eos_tc_action_begin(NtrCpu* c) {
    // (every way of choosing an action ends here, the menus' own too: this is where a turn is told to the other games)
    coop::turns::chosen(c);
    coop::turns::after_chosen(c);  // (tests only)
    if (!tc_on()) return;
    tc_current = ntr_rd32(c, kLeaderPtr);
    if (cfie::coop && tc_current && std::getenv("EOS_COOP_TRACE")) {  // (testing: which member does what, enum action)
        const uint32_t d = ntr_rd32(c, kDungeonPtr);
        int slot = -1;
        for (int i = 0; i < 4 && d; i++)
            if (ntr_rd32(c, d + 0x12B28 + 4u * uint32_t(i)) == tc_current) slot = i;
        std::fprintf(stderr, "coop: slot %d action %u (frame %u)\n", slot, ntr_rd16(c, ntr_rd32(c, tc_current + 0xB4) + 0x4A),
                     ntr_rd32(c, 0x022A3E8C));
    }
    if (!tc_manual_on()) return;  // (co-op too: the real leader leads while any member's action runs)
    const uint32_t first = first_member(c);
    if (first && tc_current) change_leader(c, first, tc_current);
}
extern "C" void eos_tc_action_end(NtrCpu* c) {
    if (!tc_manual_on()) return;
    const uint32_t now = ntr_rd32(c, kLeaderPtr);
    if (now && tc_current) change_leader(c, tc_current, now);
}

// The turn indicator's "who has a turn in this fraction": a bit per team slot of the players' members (the first, which is choosing, is
// always in), by the same speed table eos_tc_partners hands the turns on by. Called as the first member's turn begins, when the
// fraction is already the one this round runs. Only reads (no game function is called); a speed change since the member's last turn is
// not seen until then.
namespace coop {
unsigned fraction_acts(NtrCpu* c) {
    const uint32_t d = ntr_rd32(c, kDungeonPtr), first = d ? ntr_rd32(c, d + 0x12B28) : 0;
    if (!first) return 0;
    const int32_t fraction = int16_t(ntr_rd16(c, d + 0x780));
    unsigned acts = 1;
    uint32_t e = first;
    for (int i = 1;; ++i) {
        e += 0xB8;
        if (i >= 0x10 || (ntr_rd32(c, e) == 1 && ntr_rd8(c, ntr_rd32(c, e + 0xB4) + 6) != 0)) break;  // (past the team)
        if (ntr_rd32(c, e) != 1) continue;
        const int slot = owner(c, e);
        if (slot < 0) continue;
        // (CalcSpeedStageWrapper, which eos_tc_partners calls, also stores its result in the monster: this only reads the stored one,
        // statuses.speed_stage at monster + 0xA9 + 0x67, so that the indicator changes nothing in the game)
        const int32_t idx = int32_t(ntr_rd32(c, ntr_rd32(c, e + 0xB4) + 0x110));
        if (idx < 0 || idx > 4) { acts |= 1u << slot; continue; }  // (not a stage: count it in)
        if (int16_t(ntr_rd16(c, kTurnTable + uint32_t(idx * 0x32 + fraction * 2))) != 0) acts |= 1u << slot;
    }
    return acts;
}
}  // namespace coop

// RunFractionalTurn, `mov r5, #0` where the partners' turns start (EU 0x022EC728, `jump` to the round start 0x022EC6C0) and the
// instruction after it (0x022EC72C, `jump` to the enemies' turns 0x022ECA44). In manual mode the next team member that may act this
// fraction becomes the leader and the round runs again for it; after the last one the first member leads again and the partners'
// own (AI) turns are skipped.
namespace { bool tc_skip_partners = false; }
extern "C" int eos_tc_partners(NtrCpu* c) {
    tc_skip_partners = false;
    if (!tc_manual_on()) return 0;
    const uint32_t old_leader = ntr_rd32(c, kLeaderPtr);
    if (!old_leader) return 0;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    ntr_wr32(c, d + 0x1D8, 0xFFFFFFFFu);  // (touch-screen movement off: the patch's guard against a stray walk)
    const uint32_t first = ntr_rd32(c, d + 0x12B28);
    if (cfie::coop) cfie::coop_input_phase.store(false, std::memory_order_relaxed);  // (the turn indicator: the players' choosing is over for now)
    change_leader(c, first, old_leader);
    if (!cfie::coop) {  // (co-op: the moves stay pending and are shown together on player 1's next turn, coop_hooks.cpp)
        c->r[0] = 0;
        c->r[12] = kMovementCheck;
        ntr_call(c, kExecuteMovementBuffer);  // (moves made while the first member was not the leader, with it as the leader)
    }
    const uint32_t now = ntr_rd32(c, kLeaderPtr);
    if (!now) {  // (the team is gone)
        std::memcpy(c->r, saved, sizeof saved);
        return 0;
    }
    change_leader(c, old_leader, now);
    uint32_t e = old_leader;
    const int32_t fraction = int16_t(ntr_rd16(c, d + 0x780));
    for (int i = 1;; ++i) {
        e += 0xB8;
        if (i >= 0x10 || (ntr_rd32(c, e) == 1 && ntr_rd8(c, ntr_rd32(c, e + 0xB4) + 6) != 0)) break;  // (past the team)
        if (ntr_rd32(c, e) != 1) continue;
        if (cfie::coop && coop::owner(c, e) < 0) continue;  // (co-op: an AI member keeps its own turn, below)
        c->r[0] = e;
        ntr_call(c, kTurnIndex);
        const int32_t idx = int32_t(c->r[0]);
        if (int16_t(ntr_rd16(c, kTurnTable + uint32_t(idx * 0x32 + fraction * 2))) == 0) continue;
        change_leader(c, e, old_leader);
        coop::switch_to(c, e);  // (co-op: this member's player's input from here on)
        std::memcpy(c->r, saved, sizeof saved);
        c->r[1] = saved[2];  // (as the patch: its registers restored, then `mov r1, r2`)
        c->r[8] = 0;
        c->r[12] = kMovementCheck;
        return 1;
    }
    change_leader(c, first, old_leader);
    coop::switch_to(c, first);
    std::memcpy(c->r, saved, sizeof saved);
    c->r[3] = 0;
    if (cfie::coop) {  // (co-op: the partners' AI loop runs; it skips the player-owned members, coop_hooks.cpp)
        c->r[8] = first;  // (GetLeader's result, which that loop measures distances from)
        return 0;
    }
    tc_skip_partners = true;
    return 0;
}
extern "C" int eos_tc_partners_skip(NtrCpu*) {
    const bool s = tc_skip_partners;
    tc_skip_partners = false;
    return s ? 1 : 0;
}

// Instructions the patch removes while it is on (jump over them): the leader's swap-wait bit (0x022ECE70 `orrne r0, #0x4000`), the
// round counter reset on a speed boost (0x022ECFA0), partners turning to look at the leader (0x022F1B2C, 0x02305A98 -> 0x02305B8C).
extern "C" int eos_tc_skip(NtrCpu*) { return tc_on() ? 1 : 0; }

// RunFractionalTurn's `bl DecrementWindCounter` (0x022EC700): in manual mode only on the first member's turn (else on to 0x022EC710).
extern "C" int eos_tc_wind(NtrCpu* c) {
    if (!tc_manual_on()) return 0;
    const uint32_t first = first_member(c);
    return first && ntr_rd8(c, ntr_rd32(c, first + 0xB4) + 7) != 1 ? 1 : 0;
}

// HandleHeldItemSwaps / its take-item twin, after `ldrb r0, [rX, #7]` (is the receiver the leader): a member that gives itself an item
// keeps its turn, any other receiver loses one (the patch's fair equip penalty).
extern "C" void eos_tc_equip(NtrCpu* c) {
    if (tc_on()) c->r[0] = tc_current == c->r[4] ? 1 : 0;
}

// Temporary members' moves can be looked at (needed while one is controlled): before `cmp r0, #0` after IsExperienceLocked (0x02302DD8).
extern "C" void eos_tc_guest_moves(NtrCpu* c) {
    if (tc_on()) c->r[0] = 0;
}

// Orbs: allies keep the player's direction in manual mode (after `ldrb r0, [r5, #7]`, 0x0231B530).
extern "C" void eos_tc_orb(NtrCpu* c) {
    if (tc_manual_on()) c->r[0] |= 1;
}

// Team menu (ov31 TeamMenu, before `bl SetMonsterActionFields`, 0x02388154): no farewell / change leader / tactics in manual mode.
extern "C" void eos_tc_team_menu(NtrCpu* c) {
    if (tc_manual_on() && (c->r[1] == 0x34 || c->r[1] == 0x3B || c->r[1] == 0x1A)) c->r[1] = 0;
}

// Rest menu (ov31 RestMenu, after `ldr r0, [r1, #8]`, 0x023894CC): no quicksave while another member than the first is controlled.
extern "C" void eos_tc_rest_menu(NtrCpu* c) {
    if (c->r[0] != 1 || !tc_manual_on()) return;
    const uint32_t first = first_member(c);
    if (first && ntr_rd8(c, ntr_rd32(c, first + 0xB4) + 7) != 1) c->r[0] = 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Exp. Share (setting game.exp_share, percent; after the AddExperienceShare patch by Anonymous, SkyTemple, GPL-3). When the
// team gains experience for a defeated enemy, every other recruited Pokemon below level 100 gets that percent of it too
// (not in special episodes, level-1 or no-experience dungeons). Members level up from the stored experience the next time the
// dungeon checks their levels. 0 = the game's own code.
namespace cfie {
int exp_share = 0;
}

namespace {
constexpr uint32_t kTeamMemberTablePtr = 0x020B138C;  // TEAM_MEMBER_TABLE_PTR (EU): the assembly, 0x44 bytes a member
constexpr int kTeamMembers = 0x22B;
constexpr uint32_t kGetExecuteSpecialEpisodeType = 0x0204CC70;  // -1 = the main story
constexpr uint32_t kIsLevelResetDungeon = 0x02051650;
constexpr uint32_t kIsExpEnabledInDungeon = 0x02051A54;
constexpr uint32_t kExpMax = 9999999;

uint32_t guest_call(NtrCpu* c, uint32_t fn, uint32_t a0) {
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[0] = a0;
    ntr_call(c, fn);
    const uint32_t ret = c->r[0];
    std::memcpy(c->r, saved, sizeof saved);
    return ret;
}
}  // namespace

// ov29 ApplyDamage (EU 0x0230B238), after the team got its experience (r5 = the amount).
extern "C" void eos_exp_share(NtrCpu* c) {
    const int pct = cfie::exp_share;
    if (pct <= 0) return;
    if (static_cast<int32_t>(guest_call(c, kGetExecuteSpecialEpisodeType, 0)) != -1) return;
    const uint32_t dungeon = ntr_rd32(c, kDungeonPtr);
    if (!dungeon) return;
    const uint32_t id = ntr_rd8(c, dungeon + 0x748);
    if (guest_call(c, kIsLevelResetDungeon, id) || !guest_call(c, kIsExpEnabledInDungeon, id)) return;
    const uint32_t share = static_cast<uint32_t>(static_cast<uint64_t>(c->r[5]) * pct / 100);
    if (!share) return;
    const uint32_t table = ntr_rd32(c, kTeamMemberTablePtr);
    for (int i = 0; i < kTeamMembers; ++i) {
        if (i >= 2 && i <= 4) continue;  // the special episodes' members
        const uint32_t m = table + i * 0x44;
        if (!(ntr_rd16(c, m) & 1) || ntr_rd8(c, m + 1) >= 100) continue;
        const uint32_t exp = ntr_rd32(c, m + 0x10);
        ntr_wr32(c, m + 0x10, exp + share > kExpMax || exp + share < exp ? kExpMax : exp + share);
    }
}

// ov29 (EU 0x02303228 `beq` past the level check when no experience is pending): with Exp. Share a team member's level is
// checked anyway, so shared experience levels it up. r9 = monster info, fp = pending experience.
extern "C" int eos_exp_share_check(NtrCpu* c) {
    return cfie::exp_share > 0 && c->r[11] == 0 && ntr_rd8(c, c->r[9] + 6) == 0 ? 1 : 0;
}
// ... and the "gained 0 Exp. Points" message is skipped (EU 0x0230329C -> 0x023032D8, the LevelUp call).
extern "C" int eos_exp_share_quiet(NtrCpu* c) { return cfie::exp_share > 0 && c->r[11] == 0 ? 1 : 0; }

// LevelUp (EU 0x02303AE4, `strb r5, [r7, #0xa]`): reaching level 100 sets the experience to level 100's (r0), so the summary
// does not keep surplus shared experience.
extern "C" void eos_exp_share_max(NtrCpu* c) {
    if (cfie::exp_share > 0 && c->r[5] == 100) c->r[8] = c->r[0];
}

// Summary (arm9 EU 0x0205A908): "Exp. to next level" shows 0 instead of a negative number while experience waits to level.
extern "C" void eos_exp_share_summary(NtrCpu* c) {
    if (static_cast<int32_t>(c->r[0]) < 0) c->r[0] = 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Push allies (setting game.push_allies; after the PushAllies patch by Anonymous, SkyTemple, GPL-3). Walking into an ally pushes it
// one tile on (straight, then the two diagonals ahead, then the two sides), pushing up to 3 more allies in a chain; B + direction
// swaps places as before. Nothing can move: the turn is not used. The log line is the patch's English text.
namespace cfie {
bool push_allies = false;
}

namespace {
constexpr uint32_t kHeldButtons = 0x0237D294;             // the dungeon's held-button bits (2 = B)
constexpr uint32_t kDirections = 0x02352328;              // DIRECTIONS_XY: s16 x, y per direction
constexpr uint32_t kSetMonsterActionFields = 0x022EBDB8;
constexpr uint32_t kSubstitutePlaceholder = 0x022E3418;   // SubstitutePlaceholderStringTags(slot, entity, 0)
constexpr uint32_t kLogMessageWithPopup = 0x0234C0BC;     // (entity, text)
constexpr uint32_t kCannotStandOnTile = 0x02300384;       // CannotStandOnTileNoMonsterCheck(entity, &pos)
constexpr uint32_t kCanMoveDiagonal = 0x02301A88;         // ov29_0230105C(entity, direction): corners allow the step
constexpr uint32_t kIsChargingTwoTurnMove = 0x02325084;
constexpr uint32_t kGetTile = 0x02336CCC;
constexpr uint32_t kIsExperienceLocked = 0x022FC4EC;
constexpr uint32_t kCanAct = 0x022F3F98;                  // status check the patch uses (sleep, freeze, ... -> 0)
constexpr uint8_t kPushOrder[8][4] = {{7, 1, 6, 2}, {0, 2, 7, 3}, {1, 3, 0, 4}, {2, 4, 1, 5},
                                      {3, 5, 2, 6}, {4, 6, 3, 7}, {5, 7, 4, 0}, {6, 0, 5, 1}};

uint32_t gcall(NtrCpu* c, uint32_t fn, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0) {
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[0] = a0, c->r[1] = a1, c->r[2] = a2, c->r[3] = a3;
    ntr_call(c, fn);
    const uint32_t ret = c->r[0];
    std::memcpy(c->r, saved, sizeof saved);
    return ret;
}

bool pushable(NtrCpu* c, uint32_t info) {
    const bool ally = ntr_rd8(c, info + 6) == 0;
    const uint8_t kind = ntr_rd8(c, info + 9);
    if (!ally && kind != 1 && kind != 2 && !gcall(c, kIsExperienceLocked, info) && ntr_rd8(c, info + 0xBC) != 7) return false;
    if (!gcall(c, kCanAct, info) || ntr_rd8(c, info + 0xD0) == 2) return false;
    const uint8_t tactic = ntr_rd8(c, info + 0xBD);
    return tactic == 0 || tactic == 2 || tactic == 4;
}

// Gives `e` a move action one tile in `dir` (the patch's MoveDirection).
void set_move(NtrCpu* c, uint32_t e, int dir) {
    const uint32_t info = ntr_rd32(c, e + 0xB4);
    gcall(c, kSetMonsterActionFields, info + 0x4A, 2);
    ntr_wr8(c, info + 0x4E, 0);
    ntr_wr8(c, info + 0x4C, dir);
    ntr_wr16(c, info, ntr_rd16(c, info) | 0x8000);
    ntr_wr16(c, info + 0x17E, ntr_rd16(c, e + 4));
    ntr_wr16(c, info + 0x180, ntr_rd16(c, e + 6));
}

bool try_push(NtrCpu* c, uint32_t e, int dir, uint32_t* chain, int depth) {
    for (int i = 0; i < depth; ++i)
        if (chain[i] == e) return false;
    if (depth >= 4) return false;
    chain[depth] = e;
    for (int k = 0; k < 5; ++k) {
        const int d = k == 0 ? dir : kPushOrder[dir & 7][k - 1];
        const int16_t x = static_cast<int16_t>(ntr_rd16(c, e + 4) + ntr_rd16(c, kDirections + d * 4));
        const int16_t y = static_cast<int16_t>(ntr_rd16(c, e + 6) + ntr_rd16(c, kDirections + d * 4 + 2));
        const uint32_t other = ntr_rd32(c, gcall(c, kGetTile, static_cast<uint32_t>(x), static_cast<uint32_t>(y)) + 0xC);
        c->r[13] -= 8;  // the position on the guest stack for CannotStandOnTileNoMonsterCheck
        ntr_wr16(c, c->r[13], x), ntr_wr16(c, c->r[13] + 2, y);
        const bool blocked = gcall(c, kCannotStandOnTile, e, c->r[13]) != 0;
        c->r[13] += 8;
        if (blocked || !gcall(c, kCanMoveDiagonal, e, d)) continue;
        if (other && (!pushable(c, ntr_rd32(c, other + 0xB4)) || gcall(c, kIsChargingTwoTurnMove, other, 0) ||
                      !try_push(c, other, d, chain, depth + 1)))
            continue;
        set_move(c, e, d);
        return true;
    }
    return false;
}
}  // namespace

// SetLeaderAction (EU 0x022F3034): the leader walks into an ally that may swap (r6 = leader, [sp+0x14] = ally, fp = leader info).
// Continues at 0x022F30FC with r0 = 1 (pushed, the turn is taken) or 0 (still the player's turn).
extern "C" int eos_push_ally(NtrCpu* c) {
    // (not between games that exchange turns: pushing moves Pokemon right here, which the turn's actions do not tell)
    if (!cfie::push_allies || coop::turns::active() || (ntr_rd16(c, kHeldButtons) & 2)) return 0;
    const uint32_t leader = c->r[6], ally = ntr_rd32(c, c->r[13] + 0x14), info = c->r[11];
    uint32_t chain[4] = {};
    if (!try_push(c, ally, ntr_rd8(c, info + 0x4C) & 7, chain, 0)) {
        c->r[0] = 0;
        return 1;
    }
    gcall(c, kSetMonsterActionFields, info + 0x4A, 2);
    gcall(c, kSubstitutePlaceholder, 0, leader, 0);
    gcall(c, kSubstitutePlaceholder, 1, ally, 0);
    static const char kText[] = "[string:0] pushed [string:1]!";
    c->r[13] -= (sizeof kText + 3) & ~3u;
    for (uint32_t i = 0; i < sizeof kText; ++i) ntr_wr8(c, c->r[13] + i, static_cast<uint8_t>(kText[i]));
    gcall(c, kLogMessageWithPopup, leader, c->r[13]);
    c->r[13] += (sizeof kText + 3) & ~3u;
    ntr_wr8(c, info + 0x4E, 1);
    ntr_wr16(c, info, ntr_rd16(c, info) | 0x8000);
    ntr_wr8(c, ntr_rd32(c, kDungeonPtr) + 0x10, 1);
    c->r[0] = 1;
    return 1;
}

// SetLeaderAction (EU 0x022F3078 -> 0x022F3090): with pushing on, the B + direction swap keeps the leader's flag as a plain swap.
extern "C" int eos_push_swap(NtrCpu* c) {
    if (!cfie::push_allies || coop::turns::active()) return 0;
    c->r[0] = 1, c->r[1] = 2;
    return 1;
}

// ---------------------------------------------------------------------------------------------------------------------
// Trap and floor options (all off = the game's own code):
// - game.partner_traps: partners set off hidden traps too (PartnersTriggerHiddenTraps, Cipnit). A partner that falls through a
//   pitfall is gone for the rest of the dungeon, as in the patch.
// - game.pitfall_tweak: in dungeons that go up, a pitfall drops you to the floor below instead of carrying you up, without the
//   floor's UI flash (PitfallTrapTweak, Adex).
// - game.no_one_room_mh: floors made as one big room are no longer Monster Houses (DisarmOneRoomMonsterHouses).
namespace cfie {
bool partner_traps = false, pitfall_tweak = false, no_one_room_mh = false;
}

namespace {
constexpr uint32_t kDungeonGoesUp = 0x020515C0;
bool pitfall_fell = false;  // from the pitfall until the next floor's fade (the patch's PITFALL_ACTIVE_FLAG)
}  // namespace

// CheckNonLeaderTile (EU 0x023061CC): after `ldrb r0, [r4, #0x20]` (the trap is revealed): 1 = partners set off hidden traps too.
extern "C" void eos_partner_traps(NtrCpu* c) {
    if (cfie::partner_traps) c->r[0] = 1;
}

// ApplyPitfallTrapEffect (EU 0x022EF2BC): after `strb r1, [r0, #6]` (r0 = dungeon, end the floor): going up, back one floor.
extern "C" void eos_pitfall_floor(NtrCpu* c) {
    if (!cfie::pitfall_tweak) return;
    const uint32_t d = c->r[0];
    if (!gcall(c, kDungeonGoesUp, ntr_rd8(c, d + 0x748))) return;
    const int floor = ntr_rd8(c, d + 0x749);
    ntr_wr8(c, d + 0x749, floor >= 2 ? floor - 2 : 0);
    pitfall_fell = true;
}
// DisplayUi (EU 0x0233645C): not drawn while falling.
extern "C" int eos_pitfall_ui(NtrCpu*) { return pitfall_fell ? 1 : 0; }
// RunDungeon (EU 0x022E0570): the next floor fades in.
extern "C" void eos_pitfall_reset(NtrCpu*) { pitfall_fell = false; }

// GenerateOneRoomMonsterHouseFloor (EU 0x0233D418 -> 0x0233D41C): `bl GenerateMonsterHouse` skipped.
extern "C" int eos_no_one_room_mh(NtrCpu*) { return cfie::no_one_room_mh ? 1 : 0; }

// ---------------------------------------------------------------------------------------------------------------------
// Starter options (personality test, overlay 13; all off = the game's own code):
// - game.starter: the hero's species instead of the quiz result (the idea of ChooseStarter, anonymous, SkyTemple; ours is a
//   setting, not a menu in the quiz). The species' female form (+600) when the player answered "girl".
// - game.same_type_partner: the partner list also offers Pokemon of the hero's type (SameTypePartner, Frostbyte).
namespace cfie {
int starter = 0;
bool same_type_partner = false;
}

namespace {
constexpr uint32_t kQuizState = 0x0238D9E0;  // the personality test's state pointer; +0x5F = gender (0 boy, 1 girl)
void override_starter(NtrCpu* c, int reg) {
    if (cfie::starter <= 0) return;
    const uint32_t state = ntr_rd32(c, kQuizState);
    c->r[reg] = static_cast<uint32_t>(cfie::starter + (state && ntr_rd8(c, state + 0x5F) == 1 ? 600 : 0));
}
}  // namespace

// PersonalityTestMainManager: after each `ldrsh rN, [STARTERS_HERO_IDS + ...]` (portrait, the hero, the partner filter).
extern "C" void eos_starter_r1(NtrCpu* c) { override_starter(c, 1); }
extern "C" void eos_starter_r3(NtrCpu* c) { override_starter(c, 3); }
extern "C" void eos_starter_r4(NtrCpu* c) { override_starter(c, 4); }
// PersonalityTestMainManager (EU 0x0238B900): after `ldrh r2, [r2, r3]`, the "...will be a <hero>!" string of the quiz result: the
// string of a personality whose starter is the chosen species instead (the other gender's if only that one has it).
extern "C" void eos_starter_text(NtrCpu* c) {
    if (cfie::starter <= 0) return;
    constexpr uint32_t kHeroIds = 0x0238CBF8, kStringTablePtr = 0x0238C06C;  // STARTERS_HERO_IDS; the literal holding the string ids
    const uint32_t state = ntr_rd32(c, kQuizState);
    const int girl = state && ntr_rd8(c, state + 0x5F) == 1 ? 1 : 0;
    int found = -1;
    for (int pass = 0; pass < 2 && found < 0; ++pass)
        for (int k = 0; k < 32 && found < 0; ++k) {
            const int id = static_cast<int16_t>(ntr_rd16(c, kHeroIds + k * 2));
            if ((pass == 0 ? (k & 1) == girl : true) && (id == cfie::starter || id == cfie::starter + 600)) found = k;
        }
    if (found < 0) return;
    c->r[2] = ntr_rd16(c, ntr_rd32(c, kStringTablePtr) + ((found / 2) * 3 + 1 + (found & 1)) * 2);
}
// PersonalityTestMainManager (EU 0x0238C48C -> 0x0238C490): the "shares a type with the hero" skip removed.
extern "C" int eos_same_type_partner(NtrCpu*) { return cfie::same_type_partner ? 1 : 0; }

// ---------------------------------------------------------------------------------------------------------------------
// Custom text: GetStringFromFile(buffer, string id) (EU 0x02025A54) is where every string of text_e.str is read. Ids from
// kCustomFirst up are ours (text_e.str has 18483), and a feature may stand in its own text for a game string while it runs.
// The text is English in every language, like the push allies log line.
namespace {
constexpr uint32_t kCustomFirst = 0xFF00;
constexpr uint32_t kStrAppraiseAll = kCustomFirst + 0;  // the menu entry
const char* custom_text(uint32_t id);
}  // namespace

// Item details (item_info.hpp): the bag / shop cursor reads the highlighted item's short description; its numbers are recorded.
namespace {
void record_item_info(NtrCpu* c, uint32_t id) {
    using namespace eos::item_info;
    if (id <= kShortBase || id >= kShortBase + kItemCount) return;
    constexpr uint32_t kGetItemCategory = 0x0200E8D8, kGetItemBuyPrice = 0x0200EA60, kGetItemSellPrice = 0x0200EA80,
                       kGetItemMoveId = 0x0200EB28, kGetMoveCategory = 0x02015270, kGetMoveActualAccuracy = 0x02013C38,
                       kGetMoveBasePower = 0x02013C90, kGetTypeStringId = 0x02050C88, kMoveDataPtr = 0x020AFFA8;
    Info info;
    info.item = int(id - kShortBase);
    const uint32_t item = uint32_t(info.item);
    info.category = int(gcall(c, kGetItemCategory, item) & 0xFF);
    info.buy = int(gcall(c, kGetItemBuyPrice, item));
    info.sell = int(gcall(c, kGetItemSellPrice, item));
    if (info.category == 5) {  // TM / HM: the move it teaches (move data: [0x020AFFB0] + id*26, type +2, PP +8)
        const uint32_t move = gcall(c, kGetItemMoveId, item) & 0xFFFF;
        const uint32_t data = ntr_rd32(c, kMoveDataPtr + 8);
        if (move && move < 0x22F && data) {
            info.move = int(move);
            info.move_type = ntr_rd8(c, data + move * 26 + 2);
            info.pp = ntr_rd8(c, data + move * 26 + 8);
            info.move_category = int(gcall(c, kGetMoveCategory, move) & 0xFF);
            info.accuracy = int(gcall(c, kGetMoveActualAccuracy, move));
            info.power = int(gcall(c, kGetMoveBasePower, move));
            info.type_string = gcall(c, kGetTypeStringId, uint32_t(info.move_type)) & 0xFFFF;
        }
    }
    publish(info);
}
}  // namespace

extern "C" int eos_custom_string(NtrCpu* c) {
    record_item_info(c, c->r[1] & 0xFFFF);
    if ((c->r[1] & 0xFFFF) == 286) cfie::wonder_mail_prompts.fetch_add(1, std::memory_order_relaxed);  // "Please enter the Wonder Mail S password."
    const char* s = custom_text(c->r[1] & 0xFFFF);
    if (!s) return 0;
    const uint32_t buf = c->r[0];
    uint32_t i = 0;
    for (; s[i] && i < 1023; ++i) ntr_wr8(c, buf + i, static_cast<uint8_t>(s[i]));
    ntr_wr8(c, buf + i, 0);
    return 1;
}

// ---------------------------------------------------------------------------------------------------------------------
// Appraise all (setting game.appraise_all; the idea of AppraiseAll, anonymous, SkyTemple). Xatu's appraisal menu (overlay
// 25) gets an "Appraise all" entry. It asks once for the price of every box in the bag, then opens them one after the other
// with the game's own appraisal step (state 17: payment, opening, the item into the bag): the first box with the whole
// reveal, the others with one line each. Off = the game's own code.
namespace cfie {
bool appraise_all = false;
}

namespace {
constexpr uint32_t kAppraisalState = 0x0238C120;  // ov25's state pointer: +0 state, +4 next state, +0xC box id,
                                                  // +0xE its contents, +0x28 the message arguments (+0x4C = gold_left:0)
constexpr uint32_t kBagPtr = 0x020AFF70;          // the item bag: [ptr] +0x384 = 50 items of 6 bytes (flags, -, contents, id)
constexpr uint32_t kGetItemCategory = 0x0200E8D8;
constexpr uint32_t kCreateSimpleMenuFromStringIds = 0x0202B3E0;
constexpr int kBoxCost = 150;
constexpr uint32_t kStrConfirm = 0x3DC, kStrBegin = 0x3E1, kStrRevealed = 0x3E3;

bool aa_pending = false, aa_active = false;
int aa_total = 0, aa_opened = 0;

// The bag slot of the first unopened box (categories 12-14), or 0.
uint32_t find_box(NtrCpu* c) {
    const uint32_t bag = ntr_rd32(c, kBagPtr);
    if (!bag) return 0;
    const uint32_t items = ntr_rd32(c, bag + 0x384);
    for (int i = 0; i < 50; ++i) {
        const uint32_t it = items + i * 6;
        if (!(ntr_rd8(c, it) & 1)) continue;
        const uint32_t cat = gcall(c, kGetItemCategory, static_cast<uint32_t>(static_cast<int16_t>(ntr_rd16(c, it + 4))));
        if (cat >= 12 && cat <= 14) return it;
    }
    return 0;
}
int count_boxes(NtrCpu* c) {
    const uint32_t bag = ntr_rd32(c, kBagPtr);
    if (!bag) return 0;
    const uint32_t items = ntr_rd32(c, bag + 0x384);
    int n = 0;
    for (int i = 0; i < 50; ++i) {
        const uint32_t it = items + i * 6;
        if (!(ntr_rd8(c, it) & 1)) continue;
        const uint32_t cat = gcall(c, kGetItemCategory, static_cast<uint32_t>(static_cast<int16_t>(ntr_rd16(c, it + 4))));
        n += cat >= 12 && cat <= 14;
    }
    return n;
}
void aa_select(NtrCpu* c, uint32_t st, uint32_t box) {
    ntr_wr16(c, st + 0xC, ntr_rd16(c, box + 4));
    ntr_wr16(c, st + 0xE, ntr_rd16(c, box + 2));
}

const char* custom_text(uint32_t id) {
    if (id == kStrAppraiseAll) return "Appraise all";
    if (!aa_active) return nullptr;
    if (id == kStrConfirm) return " All your boxes? And you\nwill pay [CS:G][gold_left:0][CR][M:S0]?";
    if (id == kStrRevealed && aa_opened == 1 && aa_total > 1)
        return " And so...[K]they are revealed...[C]\n Within the first box...[K]\nwas this [me_play:1][string0]!";
    if (id == kStrBegin && aa_opened >= 2) return " And within the next box...[K]\nwas this [me_play:1][string0]!";
    return nullptr;
}
}  // namespace

// ov25_0238A694 (the step that opens each screen): `bl CreateSimpleMenuFromStringIds` for the main menu (0x0238B354 ->
// 0x0238B358). The game copies the entries, so ours are built on the guest stack: Get appraisal, Appraise all, Info, Cancel.
extern "C" int eos_appraise_menu(NtrCpu* c) {
    if (!cfie::appraise_all) return 0;
    const uint32_t items[][2] = {{0x3D3, 7}, {kStrAppraiseAll, 8}, {0x3D5, 6}, {0x3D6, 1}, {0, 1}};
    const uint32_t saved_sp = c->r[13];
    c->r[13] -= 0x40;
    const uint32_t table = c->r[13] + 8;
    for (int i = 0; i < 5; ++i) ntr_wr32(c, table + i * 8, items[i][0]), ntr_wr32(c, table + i * 8 + 4, items[i][1]);
    ntr_wr32(c, c->r[13], 5);
    c->r[3] = table;
    ntr_call(c, kCreateSimpleMenuFromStringIds);
    c->r[13] = saved_sp;
    return 1;
}

// ov25_0238A140, the main menu's result (0x0238AFD4 `bne` past "Get appraisal" = 7): 8 = Appraise all takes the same checks
// (no items, no boxes) and is marked for the step below.
extern "C" int eos_appraise_choice(NtrCpu* c) {
    if (!cfie::appraise_all || c->r[0] != 8) return 0;
    aa_pending = true;
    return 1;
}

// Before `bl ov25_0238A694` with 10 (the bag list to pick a box; 0x0238B010): Appraise all asks for every box's price at once
// (step 16, the game's confirmation, with our text and the total in gold_left:0).
extern "C" void eos_appraise_start(NtrCpu* c) {
    if (!aa_pending) return;
    aa_pending = false;
    const uint32_t st = ntr_rd32(c, kAppraisalState), box = find_box(c);
    if (!st || !box) return;
    aa_active = true;
    aa_total = count_boxes(c);
    aa_opened = 0;
    aa_select(c, st, box);
    ntr_wr32(c, st + 0x4C, static_cast<uint32_t>(kBoxCost * aa_total));
    c->r[0] = 16;
}

// "Yes" to the price: `cmp r0, #150` after GetMoneyCarried (0x0238AF04): the whole price must be there.
extern "C" void eos_appraise_money(NtrCpu* c) {
    if (aa_active && static_cast<int32_t>(c->r[0]) < kBoxCost * aa_total) c->r[0] = 0;
}

// ov25_0238A694 entry (0x0238B1D4, r0 = the step): any step outside the appraisal's own ends Appraise all.
extern "C" void eos_appraise_step(NtrCpu* c) {
    if (!aa_active) return;
    const uint32_t s = c->r[0];
    if (s == 16 || s == 17 || s == 19 || s == 20 || s == 29) return;
    aa_active = false;
    if (const uint32_t st = ntr_rd32(c, kAppraisalState)) ntr_wr32(c, st + 0x4C, kBoxCost);
}

// Step 17 (the appraisal, 0x0238BAA4): the next box in the bag.
extern "C" void eos_appraise_box(NtrCpu* c) {
    if (!aa_active) return;
    const uint32_t st = ntr_rd32(c, kAppraisalState), box = find_box(c);
    if (st && box) aa_select(c, st, box);
    ++aa_opened;
}

// Step 17, before its message (0x0238BBE8; the step after is 19, "Kwah... HAH!"): from the second box on, one line each and
// on to the next box (17) or the menu (1).
extern "C" void eos_appraise_next(NtrCpu* c) {
    if (!aa_active || aa_opened < 2) return;
    const uint32_t st = ntr_rd32(c, kAppraisalState);
    if (st) ntr_wr32(c, st + 4, aa_opened < aa_total && find_box(c) ? 17 : 1);
}

// ov25_0238A140 step 20 (the first reveal), after `str r2, [r1, #4]` with 1 (0x0238B14C): on to the next box.
extern "C" void eos_appraise_loop(NtrCpu* c) {
    if (!aa_active || aa_opened >= aa_total || !find_box(c)) return;
    if (const uint32_t st = ntr_rd32(c, kAppraisalState)) ntr_wr32(c, st + 4, 17);
}

// Skip cutscenes already seen: GroundMainLoop's frame loop (EU 0x022E9764: sync with the frame task, transitions, then the logic
// block 0x022E98D4-0x022E98F0: scripts, actors, camera, menus, windows) runs the logic block again before the frame ends while
// cfie::scene_repeat allows it. Never while a map change is pending (r5 = the loop's state, +0x1C jump kind) or a window that
// takes input is open (the same rule as main.cpp scene_skip), so a choice is never made by a repeated press.
namespace cfie { std::atomic<int> scene_repeat{0}; }
namespace {
int ground_repeats = 0;
bool input_window(NtrCpu* c) {
    for (int i = 0; i < 20; i++) {
        const uint32_t w = eos::native_ui::window_list + i * eos::native_ui::window_stride;
        if (!ntr_rd8(c, w + 0xB6)) continue;
        const uint32_t fn = ntr_rd32(c, w);
        switch (eos::native_ui::window_kind(fn)) {
        case eos::native_ui::Kind::Dialogue: case eos::native_ui::Kind::Portrait: case eos::native_ui::Kind::Text:
        case eos::native_ui::Kind::Passive: case eos::native_ui::Kind::Alert: break;
        default: if (fn != 0x022FF944) return true;  // (0x022FF944: the ov11 team-info box, display only)
        }
    }
    return false;
}
}
// ---- Achievements: Wonder Mail S. WonderMailPasswordToMission (EU 0x0204E0B8) is the game's check of a typed password; r0 = 1 when
// it converted. Testing (cfie::test_wonder_mail): MissionToWonderMailPassword (0x0204E1B4) writes a password for a blank mission on
// the guest stack and WonderMailPasswordToMission reads it back, through the hooked entry as a typed password is.
extern "C" void eos_wonder_mail(NtrCpu* c, const uint32_t*) {
    if (!(c->r[0] & 0xFF)) return;
    if (cfie::wonder_mail_choice.load(std::memory_order_relaxed) != 2) {  // (the player has not agreed to lose achievements)
        c->r[0] = 0;
        cfie::wonder_mail_refused.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    cfie::wonder_mail_uses.fetch_add(1, std::memory_order_relaxed);
}
namespace {
// 1: the game fetches the password prompt (string 286) as its password screen does; 2: a blank mission is converted to a
// password and back, as typing that password does.
void test_wonder_mail(NtrCpu* c, int what) {
    constexpr uint32_t kMissionToPassword = 0x0204E1B4, kPasswordToMission = 0x0204E0B8, kGetStringFromFile = 0x02025A54;
    c->r[13] -= 0x100;
    const uint32_t mission = c->r[13], out = c->r[13] + 0x20, text = c->r[13] + 0x40;
    for (uint32_t i = 0; i < 0x100; ++i) ntr_wr8(c, c->r[13] + i, 0);
    if (what == 1) {
        gcall(c, kGetStringFromFile, text, 286);
        std::fprintf(stderr, "achievement test: the Wonder Mail S prompt\n");
    } else {
        ntr_wr8(c, mission + 4, 1), ntr_wr8(c, mission + 5, 1), ntr_wr8(c, mission + 0xE, 1);  // (rescue on a first floor)
        gcall(c, kMissionToPassword, text, mission);
        const uint32_t ok = gcall(c, kPasswordToMission, text, out);
        std::fprintf(stderr, "achievement test: wonder mail password converted: %u\n", ok & 0xFF);
    }
    c->r[13] += 0x100;
}
}  // namespace

extern "C" int eos_ground_repeat(NtrCpu* c) {
    bounty::ground_frame(c);
    coop::ground_frame(c);
    coop::ground_walk(c), coop::run::ground_frame(c);
    if (const int what = cfie::test_wonder_mail.exchange(0, std::memory_order_relaxed)) test_wonder_mail(c, what);
    const int n = cfie::scene_repeat.load(std::memory_order_relaxed);
    if (ground_repeats < n && ntr_rd32(c, c->r[5] + 0x1C) == 0 && !input_window(c)) { ++ground_repeats; return 1; }
    ground_repeats = 0;
    return 0;
}

// ---- Auto-explore (bindable action auto_explore, key E; script step `explore 1|0`). Called from eos_leader_cheats, in
// SetLeaderAction's wait for the player: on each frame of the leader's turn it picks one step and the frontend presses that
// D-pad direction on the next frame (cfie::explore_dir), so the game's own walk runs (partner swaps, item pick-up), on the shortest path (the tiles' own walkable-direction
// bits, tile +8, mobility 0) to the nearest item or tile not yet visited (tile +2 bit 1), and once there is none, to the stairs.
// It stops (cfie::explore_note) when an enemy is in sight (CanSeeTarget), HP is at a quarter or less, at the stairs, or when
// nothing is left. Visible traps, the stairs (before the end) and non-team monsters are walked around. Items the leader stood on
// are not gone back to on that floor.
namespace cfie {
std::atomic<bool> auto_explore{false};
std::atomic<int> explore_note{0};
std::atomic<int> explore_dir{-1};
}
namespace {
constexpr uint32_t kGetLeaderEntity = 0x022E9F30, kCanSeeTarget = 0x022E308C, kCanMoveInDirection = 0x023018A4;
constexpr int kMapW = 56, kMapH = 32;
constexpr int kStepX[8] = {0, 1, 1, 1, 0, -1, -1, -1}, kStepY[8] = {1, 1, 0, -1, -1, -1, 0, 1};  // (enum direction_id)
uint32_t explore_floor = 0;
std::vector<int> explore_left_items;  // tiles (y * kMapW + x) of items the leader stood on, this floor

int explore_stop(int note) {
    if (std::getenv("EOS_EXPLORE_TRACE")) std::fprintf(stderr, "EXPLORE stop %d\n", note);
    cfie::auto_explore = false;
    cfie::explore_note = note;
    return 0;
}

struct ExploreTile { uint16_t terrain = 0, vis = 0; uint8_t walk = 0; uint32_t monster = 0, object = 0; };

// The first step (direction) of the shortest path from `from` to the nearest tile `want` accepts; -1 if none.
template <class Want>
int explore_path(const std::vector<ExploreTile>& t, int from, bool team_blocks, NtrCpu* c, Want want, int* goal = nullptr) {
    std::vector<int> prev(kMapW * kMapH, -1), dir(kMapW * kMapH, -1);
    std::vector<int> queue{from};
    prev[from] = from;
    for (size_t q = 0; q < queue.size(); ++q) {
        const int at = queue[q];
        if (at != from && want(at)) {
            if (goal) *goal = at;
            int k = at;
            while (prev[k] != from) k = prev[k];
            return dir[k];
        }
        const int x = at % kMapW, y = at / kMapW;
        for (int d : {0, 2, 4, 6, 1, 3, 5, 7}) {  // (straight steps first: no zigzag between equally short paths)
            if (!(t[at].walk >> d & 1)) continue;
            const int nx = x + kStepX[d], ny = y + kStepY[d];
            if (nx < 0 || ny < 0 || nx >= kMapW || ny >= kMapH) continue;
            const int n = ny * kMapW + nx;
            if (prev[n] >= 0) continue;
            const ExploreTile& nt = t[n];
            if (nt.monster && (team_blocks || ntr_rd8(c, ntr_rd32(c, nt.monster + 0xB4) + 6))) continue;  // (+6: not on the team)
            if (nt.object && ntr_rd32(c, nt.object) == 2 && ntr_rd8(c, nt.object + 0x20) && !want(n)) continue;  // (a visible trap)
            if ((nt.terrain >> 9 & 1) && !want(n)) continue;  // (the stairs: only as the goal)
            prev[n] = at, dir[n] = d;
            queue.push_back(n);
        }
    }
    return -1;
}
}  // namespace

bool coop::enemy_in_view(NtrCpu* c) {
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return false;
    for (uint32_t s = 0; s < uint32_t(cfie::coop_players); ++s) {  // (the players' members)
        const uint32_t member = ntr_rd32(c, d + 0x12B28 + 4 * uint32_t(coop::seat(int(s))));
        if (!member || ntr_rd32(c, member) != 1) continue;
        for (uint32_t i = 4; i < 20; ++i) {  // (as eos_auto_explore)
            const uint32_t e = ntr_rd32(c, d + 0x12B78 + 4 * i);
            if (!e || ntr_rd32(c, e) != 1) continue;
            const uint32_t m = ntr_rd32(c, e + 0xB4);
            if (ntr_rd8(c, m + 8) || ntr_rd8(c, m + 9)) continue;
            if (gcall(c, kCanSeeTarget, member, e) & 0xFF) return true;
        }
    }
    return false;
}

int eos_auto_explore(NtrCpu* c) {
    if (!cfie::auto_explore.load(std::memory_order_relaxed)) return 0;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return explore_stop(0);
    const uint32_t floor = ntr_rd8(c, d + 0x748) << 8 | ntr_rd8(c, d + 0x749);
    if (floor != explore_floor) explore_floor = floor, explore_left_items.clear();
    const uint32_t leader = gcall(c, kGetLeaderEntity, 0);
    if (!leader) return explore_stop(0);
    const uint32_t info = ntr_rd32(c, leader + 0xB4);
    const int hp = int16_t(ntr_rd16(c, info + 0x10)), max_hp = int16_t(ntr_rd16(c, info + 0x12)) + int16_t(ntr_rd16(c, info + 0x16));
    if (hp * 4 <= max_hp) return explore_stop(2);
    for (uint32_t i = 4; i < 20 && !std::getenv("EOS_EXPLORE_IGNORE_ENEMIES"); ++i) {  // (slots 4-19: not the team; env: testing)
        const uint32_t e = ntr_rd32(c, d + 0x12B78 + 4 * i);
        if (!e || ntr_rd32(c, e) != 1) continue;
        const uint32_t m = ntr_rd32(c, e + 0xB4);
        if (ntr_rd8(c, m + 8) || ntr_rd8(c, m + 9)) continue;  // (an allied NPC or a shopkeeper)
        if (gcall(c, kCanSeeTarget, leader, e) & 0xFF) return explore_stop(1);
    }
    std::vector<ExploreTile> t(kMapW * kMapH);
    for (int y = 0; y < kMapH; ++y)
        for (int x = 0; x < kMapW; ++x) {
            const uint32_t p = ntr_rd32(c, d + uint32_t(y) * 0xE0 + uint32_t(x) * 4 + 0xD2E4);  // (GetTile's table)
            ExploreTile& e = t[y * kMapW + x];
            e.terrain = ntr_rd16(c, p), e.vis = ntr_rd16(c, p + 2), e.walk = ntr_rd8(c, p + 8);
            e.monster = ntr_rd32(c, p + 0xC), e.object = ntr_rd32(c, p + 0x10);
        }
    const uint32_t pos = ntr_rd32(c, leader + 4);
    const int lx = int16_t(pos & 0xFFFF), ly = int16_t(pos >> 16);
    if (lx < 0 || ly < 0 || lx >= kMapW || ly >= kMapH) return explore_stop(0);
    const int here = ly * kMapW + lx;
    if (t[here].object && ntr_rd32(c, t[here].object) == 3 &&
        std::find(explore_left_items.begin(), explore_left_items.end(), here) == explore_left_items.end())
        explore_left_items.push_back(here);
    auto item = [&](int k) {
        return t[k].object && ntr_rd32(c, t[k].object) == 3 && (t[k].vis & 2) && !(t[k].terrain >> 5 & 1) &&
               std::find(explore_left_items.begin(), explore_left_items.end(), k) == explore_left_items.end();
    };
    auto unexplored = [&](int k) { return !(t[k].vis & 2) || item(k); };
    auto stairs = [&](int k) { return (t[k].terrain >> 9 & 1) != 0; };
    // A first step onto a team member is fine (the D-pad swaps places); otherwise the game must allow it.
    auto can_step = [&](int d) {
        const ExploreTile& n = t[(ly + kStepY[d]) * kMapW + lx + kStepX[d]];
        if (n.monster && !ntr_rd8(c, ntr_rd32(c, n.monster + 0xB4) + 6)) return true;
        return (gcall(c, kCanMoveInDirection, leader, uint32_t(d)) & 0xFF) != 0;
    };
    int goal = -1, dir = -1;
    for (int pass = 0; pass < 2 && dir < 0; ++pass) {
        dir = explore_path(t, here, pass == 1, c, unexplored, &goal);
        if (dir >= 0 && !can_step(dir)) dir = -1;
    }
    bool to_stairs = false;
    if (dir < 0) {
        if (stairs(here)) return explore_stop(3);
        for (int pass = 0; pass < 2 && dir < 0; ++pass) {
            dir = explore_path(t, here, pass == 1, c, stairs, &goal);
            if (dir >= 0 && !can_step(dir)) dir = -1;
        }
        if (dir < 0) return explore_stop(4);
        to_stairs = true;
    }
    if (std::getenv("EOS_EXPLORE_TRACE"))
        std::fprintf(stderr, "EXPLORE f=%u at (%d,%d) goal (%d,%d)%s dir %d\n", ntr_rd32(c, kFramesSinceLaunch), lx, ly, goal % kMapW,
                     goal / kMapW, to_stairs ? " stairs" : item(goal) ? " item" : "", dir);
    cfie::explore_dir = dir;  // (the frontend presses it next frame)
    const int nx = lx + kStepX[dir], ny = ly + kStepY[dir];
    if (to_stairs && ny * kMapW + nx == goal) explore_stop(3);  // (the step onto the stairs: the game's stairs prompt follows)
    return 0;
}

// ---- Move stats (game.move_stats, Settings > Game): the exact number after the game's stars in a move's description (ChangeMoveStatsDisplay
// does bars in a modified font instead). SetStringAccuracy (EU 0x020245C0) / SetStringPower (0x02024688) take (buffer, string id of the
// move's description = 0x27A4 + move id) and fill the buffer with star glyphs, or with "Sure shot" / "No damage" (then nothing is added),
// or return the empty string for other ids. `after` hooks: r0 = the returned buffer, entry r0/r1 = buffer and id.
namespace cfie { bool move_stats = false; }
namespace {
constexpr uint32_t kMoveDescFirst = 0x27A4, kMoveDescEnd = 0x29C3, kGetMoveActualAccuracy = 0x02013C38, kGetMoveBasePower = 0x02013C90;
void append_stat(NtrCpu* c, const uint32_t* entry, uint32_t fn, bool percent) {
    if (!cfie::move_stats || c->r[0] != entry[0] || entry[1] < kMoveDescFirst || entry[1] >= kMoveDescEnd) return;
    const uint32_t buf = entry[0];
    uint32_t n = 0;
    while (n < 512 && ntr_rd8(c, buf + n)) ++n;
    if (n >= 512 || ntr_rd8(c, buf) != '[') return;  // (only after star glyphs, "[M:..]"; not after the Sure shot / No damage text)
    char text[16];
    const int v = int(gcall(c, fn, (entry[1] - kMoveDescFirst) & 0xFFFF));
    std::snprintf(text, sizeof text, percent ? " %d%%" : " %d", v);
    for (size_t i = 0; i <= std::strlen(text); ++i) ntr_wr8(c, buf + n + uint32_t(i), uint8_t(text[i]));
}
}  // namespace
extern "C" void eos_move_stat_accuracy(NtrCpu* c, const uint32_t* entry) { append_stat(c, entry, kGetMoveActualAccuracy, true); }
extern "C" void eos_move_stat_power(NtrCpu* c, const uint32_t* entry) { append_stat(c, entry, kGetMoveBasePower, false); }
