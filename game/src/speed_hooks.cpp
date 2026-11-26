// Dungeon speed and text speed (Settings > Game; GOALS.md QoL tier 1). The game's own durations are shortened, the game does
// not run more frames: walking moves further per frame, pauses count down faster, animations and the battle log advance
// several steps a frame. The idea and the patch sites follow eos-eu-speedup (steph-lion, MIT; docs/LICENSING.md); the code is
// our own, as hooks (hooks.txt "Speed"). EU addresses from the pmd-sky build. At 1x every hook leaves the game as it is, so
// replays of dumps made before these settings stay exact.
#include <cstdint>
#include <cstring>

#include <atomic>

#include "cfie_game.hpp"
#include "ntr/recomp.h"

namespace cfie {
std::atomic<int> request_move{0};
int dungeon_speed = 1;
int text_speed = 1;
bool no_tips = false, weather_no_stop = false, short_camera_pauses = false, fast_chimecho = false;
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
extern "C" void eos_speed_dungeon_frame(NtrCpu* c) { last_dungeon_frame = ntr_rd32(c, kFramesSinceLaunch); }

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
    if (cfie::short_camera_pauses) c->r[0] *= 5;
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
extern "C" int eos_move_key(NtrCpu* c) {
    const int n = cfie::request_move.exchange(0, std::memory_order_relaxed);
    if (n < 1 || n > 4) return 0;
    if ((ntr_rd8(c, c->r[9] + 0x124 + 8 * uint32_t(n - 1)) & 1) == 0) return 0;  // (move::flags0 bit 0: the slot holds a move)
    c->r[4] = uint32_t(n - 1);
    return 1;
}
