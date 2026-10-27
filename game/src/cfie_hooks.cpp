// Game-specific glue for the hooks listed in game/config/<release>/hooks.txt (CFIE: USA, CFIP: Europe).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <string>

#include "cfie_game.hpp"
#include "ntr/nitro.h"
#include "ntr/recomp.h"

extern "C" int ffcc_map_scroll[2];  // melonDS (patched): the ground map layers' horizontal scroll, for the wide picture

namespace cfie {
GameEvents events;
bool fast_saving = true;
AnalogMovement analog_movement = AnalogMovement::SinglePlayer;
uint16_t aspect = 0x1555;
int wide_extra = 0;
int map_extra_limit = kMaxWideExtra;
std::atomic<bool> request_warp{false};
std::atomic<bool> track_stairs{false};
std::atomic<int> leader_x{-1}, leader_y{-1}, stairs_x{-1}, stairs_y{-1};
int camera_hook_calls = 0;
int map_layer_calls = 0;
Stick stick;
bool log_sounds = false;
bool log_movies = false;
int force_movie = 0;
}  // namespace cfie

namespace {
// Explorers of Sky (C2SP, Europe). Addresses are from the pmd-sky build.
constexpr uint32_t kOsIrqTable = 0x027E0000;                 // OS_IRQTable (DTCM)
constexpr uint32_t kReturnFromInterrupt = 0x01FF9650;        // ReturnFromInterrupt (ITCM)
constexpr uint32_t kDungeonTaskIndex = 0x023741EC;
constexpr uint32_t kDungeonTaskEntry = 0x023741F0;
constexpr uint32_t kDungeonTaskSp = 0x023741F4;
constexpr uint32_t kDungeonCallerSp = 0x023741F8;
constexpr uint32_t kDungeonTasks = 0x0237420C;
constexpr uint32_t kDungeonTaskCount = 0x02351CC4;

// The dungeon runs up to four cooperative tasks inside one NitroSDK thread. Its ARM scheduler saves
// r0-r12/lr and swaps SP. Each suspended guest frame also needs its own suspended host C call stack.
void dungeon_resume_task(NtrCpu* c, uint32_t task, uint32_t state) {
    const uint32_t sp = ntr_rd32(c, task + 12), entry = ntr_rd32(c, task + 16);
    ntr_wr32(c, kDungeonTaskSp, sp);
    ntr_wr32(c, kDungeonTaskEntry, entry);
    c->r[13] = sp;
    if (state == 2) ntr::nitro::restore_stack_context(c);
    else ntr::nitro::start_stack_context(c, entry);
}
}  // namespace

extern "C" void eos_os_irq_handler(NtrCpu* c) { ntr::nitro::irq_handler(c, kOsIrqTable, kReturnFromInterrupt); }

// Ground mode: ov11_022EE9B0(map_render*, camera*) turns one map layer's camera position into the numbers the tilemap
// renderer works from (map_render + 0x34: x, 0x38: y, 0x3C/0x40: in tiles, 0x44/0x48: the first chunk column/row of the
// window drawn into the 512 x 256 background tilemap, 0x4C/0x50: the background's scroll within it). It is replaced by
// this version, the same except for a wide picture (cfie::wide_extra pixels more on each side of the 256-pixel screen):
//  - the camera is clamped to [extra, max - extra] (the map's width less the screen's is at map_render + 0x10; a map
//    narrower than the picture is centred), so the picture stays inside the map;
//  - the window starts early enough that the tilemap holds `extra` pixels of map left of the screen too (the game starts
//    it at the camera's chunk, which leaves 16 to 40 pixels), and the scroll is moved to match.
extern "C" void eos_ground_camera(NtrCpu* c) {
    const uint32_t mr = c->r[0], pos = c->r[1];
    int32_t x = int32_t(ntr_rd32(c, pos)), y = int32_t(ntr_rd32(c, pos + 4));
    const int mode = int16_t(ntr_rd32(c, mr) & 0xFFFF);  // map_render::chunk_dimensions
    if (std::getenv("EOS_LOG_MAP")) {
        static uint32_t last_fn[2] = {};
        const uint32_t fn = ntr_rd32(c, mr + 0x18), slot = (mr & 0x10) ? 1 : 0;
        if (fn != last_fn[slot]) {
            last_fn[slot] = fn;
            std::fprintf(stderr, "map: render %08x fn %08x mode %d num_bgs %d wrap %d w %d h %d max %d,%d\n", mr, fn, mode, int(ntr_rd32(c, mr + 4) & 0xFFFF), int(ntr_rd32(c, mr + 4) >> 16 & 0xFF), int(ntr_rd32(c, mr + 8)), int(ntr_rd32(c, mr + 12)), int(ntr_rd32(c, mr + 0x10)), int(ntr_rd32(c, mr + 0x14)));
        }
    }
    if (mode == 1) cfie::map_layer_calls++;
    int extra = std::min(cfie::wide_extra, cfie::kMaxWideExtra);  // (the 512-pixel tilemap holds at most about 96 pixels more on each side)
    if (mode == 1) {
        const int32_t max_x = int32_t(ntr_rd32(c, mr + 0x10));
        if (max_x >= 0 && max_x <= 4096) cfie::map_extra_limit = std::clamp(max_x / 2 / 8 * 8, 0, cfie::kMaxWideExtra);
    }
    if (extra > 0 && mode == 1) {
        const int32_t max_x = int32_t(ntr_rd32(c, mr + 0x10));
        if (max_x >= 0 && max_x <= 4096) {
            x = max_x < 2 * extra ? max_x / 2 : std::clamp(x, extra, max_x - extra);
            ntr_wr32(c, pos, uint32_t(x));
            cfie::camera_hook_calls++;
        } else extra = 0;
    } else extra = 0;
    auto tiles = [](int32_t v) { return (v + ((v >> 2) >> 29 & 7)) >> 3; };  // the game's signed divide by 8
    ntr_wr32(c, mr + 0x34, uint32_t(x));
    ntr_wr32(c, mr + 0x3C, uint32_t(tiles(x)));
    ntr_wr32(c, mr + 0x38, uint32_t(y));
    ntr_wr32(c, mr + 0x40, uint32_t(tiles(y)));
    if (mode == 0) {
        for (uint32_t o = 0x44; o <= 0x50; o += 4) ntr_wr32(c, mr + o, 0);
    } else if (mode == 1) {
        int32_t col = tiles(x) / 3, scroll = x % 24 + 16;
        if (extra > 0) {
            col = std::max(0, (x - extra) / 24);
            scroll = x - col * 24 + 16;
        }
        ntr_wr32(c, mr + 0x44, uint32_t(col));
        ntr_wr32(c, mr + 0x48, uint32_t(tiles(y) / 3));
        ntr_wr32(c, mr + 0x4C, uint32_t(scroll));
        ffcc_map_scroll[(mr >> 2) & 1] = scroll;  // (the two layers' structs are an odd number of words apart)
        ntr_wr32(c, mr + 0x50, uint32_t(y % 24));
    }
}

// Ground mode: four functions draw a map layer's tilemap window into the shadow tilemaps (map_render + 0x2C and, with a
// second background, + 0x30: two 32 x 32 blocks of 16-bit entries each, the second block holding tile columns 32-63):
//   ov11_022EEAAC (one background), ov11_022EEBF8 (one, wrapping around the map), ov11_022EED98 (two), ov11_022EEFC0
//   (two, wrapping). Each copies 12 chunks of 3 x 3 tiles per chunk row, from tile column 2, for 9 chunk rows: just the
// 256-pixel screen (map_render + 0x44/0x48: the first chunk column and row, + 0x24/0x28: the chunk maps, 64 entries per
// row, + 0x1C/0x20: the chunks' tiles, nine 16-bit entries each). This draws as many chunks per row as the picture's
// right edge needs (see eos_ground_camera), at most 20 (the tilemap's 64 columns); with no widening, the game's 12.
static void draw_map_window(NtrCpu* c, uint32_t mr, int layers, bool wrap) {
    const int32_t col = int32_t(ntr_rd32(c, mr + 0x44)), row = int32_t(ntr_rd32(c, mr + 0x48));
    const int32_t width = int32_t(ntr_rd32(c, mr + 8)), height = int32_t(ntr_rd32(c, mr + 12));
    int chunks = 12;
    if (cfie::wide_extra > 0) {
        const int32_t scroll = int32_t(ntr_rd32(c, mr + 0x4C));  // where the screen's left edge is in the tilemap
        chunks = std::clamp((scroll - 16 + 256 + std::min(cfie::wide_extra, cfie::kMaxWideExtra) + 23) / 24 + 1, 12, 20);
    }
    if (wrap && (width <= 0 || height <= 0)) return;
    for (int layer = 0; layer < layers; layer++) {
        const uint32_t chunk_map = ntr_rd32(c, mr + 0x24 + 4u * layer), tileset = ntr_rd32(c, mr + 0x1C + 4u * layer),
                       tilemap = ntr_rd32(c, mr + 0x2C + 4u * layer);
        for (int r = 0; r < 9; r++) {
            const int32_t cy = wrap ? (row + r) % height : row + r;
            for (int i = 0; i < chunks; i++) {
                const int32_t cx = wrap ? (col + i) % width : col + i;
                const uint32_t src = tileset + 18u * ntr_rd16(c, chunk_map + 2u * uint32_t(cx + cy * 64));
                const int tile_col = 2 + 3 * i;
                for (int k = 0; k < 3; k++) {
                    const int tile_row = 3 * r + k;
                    const uint32_t dst = tilemap + 2u * uint32_t((tile_col / 32) * 1024 + tile_row * 32 + tile_col % 32);
                    for (int t = 0; t < 3; t++) ntr_wr16(c, dst + 2u * t, ntr_rd16(c, src + 6u * k + 2u * t));
                }
            }
        }
    }
}
extern "C" void eos_map_render_1(NtrCpu* c) { draw_map_window(c, c->r[0], 1, false); }
extern "C" void eos_map_render_1w(NtrCpu* c) { draw_map_window(c, c->r[0], 1, true); }
extern "C" void eos_map_render_2(NtrCpu* c) { draw_map_window(c, c->r[0], 2, false); }
extern "C" void eos_map_render_2w(NtrCpu* c) { draw_map_window(c, c->r[0], 2, true); }

extern "C" void eos_dungeon_tasks_reset(NtrCpu* c) {
    // Overlay reload has already zeroed the task descriptors on some ground -> dungeon transitions.
    // Match the allocations used by the guest initializer, not its possibly erased saved-SP fields.
    ntr::nitro::discard_stack_contexts(c, 0x027E0068, 0x027E2068);
    ntr::nitro::discard_stack_contexts(c, 0x02374290, 0x0237D290);
}

extern "C" void eos_dungeon_task_init(NtrCpu* c) {
    const uint32_t slot = c->r[0];
    if (slot == 0) ntr::nitro::discard_stack_contexts(c, 0x027E0068, 0x027E2068);
    else if (slot < 4) {
        const uint32_t base = 0x02374290 + (slot - 1) * 0x3000;
        ntr::nitro::discard_stack_contexts(c, base, base + 0x3000);
    }
}

// Testing: called from the dungeon task yield (every frame the dungeon waits), the leader is warped onto the stairs with the
// game's own TryWarp(user, target, WARP_POSITION_EXACT, &stairs), so a script can reach the next floor without exploring.
static void debug_warp(NtrCpu* c) {
    constexpr uint32_t kDungeonPtr = 0x02354138, kGetLeader = 0x022E9F30, kTryWarp = 0x02321770, kGetStairsPos = 0x02336F90;
    if (ntr_rd32(c, kDungeonPtr) == 0) return;
    if (cfie::track_stairs.load(std::memory_order_relaxed)) {  // (the `go` step: where the leader and the stairs are)
        uint32_t saved_regs[16];
        std::memcpy(saved_regs, c->r, sizeof saved_regs);
        c->r[13] -= 32;
        const uint32_t slot = c->r[13];
        ntr_call(c, kGetLeader);
        if (const uint32_t leader = c->r[0]) {
            const uint32_t pos = ntr_rd32(c, leader + 4);
            cfie::leader_x = int16_t(pos & 0xFFFF);
            cfie::leader_y = int16_t(pos >> 16);
            c->r[0] = slot;
            c->r[1] = slot + 4;
            ntr_call(c, kGetStairsPos);
            cfie::stairs_x = int(ntr_rd32(c, slot));
            cfie::stairs_y = int(ntr_rd32(c, slot + 4));
        }
        std::memcpy(c->r, saved_regs, sizeof saved_regs);
    }
    if (!cfie::request_warp.load(std::memory_order_relaxed)) return;
    cfie::request_warp = false;
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[13] -= 32;  // (a scratch frame: what the callees push goes below it)
    const uint32_t scratch = c->r[13];
    ntr_call(c, kGetLeader);
    if (const uint32_t leader = c->r[0]) {
        // WARP_POSITION_EXACT to the stairs spawn position: TryWarp reads a struct position through r3.
        c->r[0] = scratch + 8;  // x, y out
        c->r[1] = scratch + 12;
        ntr_call(c, kGetStairsPos);
        ntr_wr16(c, scratch, uint16_t(ntr_rd32(c, scratch + 8)));
        ntr_wr16(c, scratch + 2, uint16_t(ntr_rd32(c, scratch + 12)));
        c->r[0] = leader;
        c->r[1] = leader;
        c->r[2] = std::getenv("EOS_WARP_NEAR") ? 1 : 3;  // WARP_POSITION_EXACT onto the stairs, or (EOS_WARP_NEAR) WARP_STAIRS_2: within 2 tiles
        c->r[3] = scratch;
        ntr_call(c, kTryWarp);
        const uint32_t now = ntr_rd32(c, leader + 4);
        std::fprintf(stderr, "debug warp: leader %08x, stairs (%d,%d), now at (%d,%d)\n", leader, int(ntr_rd32(c, scratch + 8)), int(ntr_rd32(c, scratch + 12)),
                     int16_t(now & 0xFFFF), int16_t(now >> 16));
    }
    std::memcpy(c->r, saved, sizeof saved);
}

extern "C" void eos_dungeon_tasks_dispatch(NtrCpu* c) {
    ntr::nitro::save_stack_context(c);
    ntr_wr32(c, kDungeonCallerSp, c->r[13]);
    const uint32_t count = ntr_rd32(c, kDungeonTaskCount);
    for (uint32_t i = 0; i < count; ++i) {
        ntr_wr32(c, kDungeonTaskIndex, i);
        const uint32_t task = kDungeonTasks + i * 32, state = ntr_rd16(c, task);
        if (state != 1 && state != 2) continue;
        ntr_wr32(c, 0x0237428C, i);
        c->cycles += 40;
        dungeon_resume_task(c, task, state);
        return;
    }
    ntr_wr32(c, kDungeonTaskIndex, count);
    ntr::nitro::restore_stack_context(c);
}

extern "C" void eos_dungeon_task_yield(NtrCpu* c) {
    debug_warp(c);
    ntr::nitro::save_stack_context(c);
    const uint32_t sp = c->r[13], index = ntr_rd32(c, kDungeonTaskIndex);
    const uint32_t task = kDungeonTasks + index * 32;
    ntr_wr32(c, kDungeonTaskSp, sp);
    if (ntr_rd16(c, task) == 1) ntr_wr32(c, task, 2);
    ntr_wr32(c, task + 12, sp);
    ntr_wr32(c, task + 16, ntr_rd32(c, kDungeonTaskEntry));
    const uint32_t count = ntr_rd32(c, kDungeonTaskCount);
    for (uint32_t i = index + 1; i < count; ++i) {
        ntr_wr32(c, kDungeonTaskIndex, i);
        const uint32_t next = kDungeonTasks + i * 32, state = ntr_rd16(c, next);
        if (state != 1 && state != 2) continue;
        c->cycles += 40;
        dungeon_resume_task(c, next, state);
        return;
    }
    ntr_wr32(c, kDungeonTaskIndex, count);
    c->r[13] = ntr_rd32(c, kDungeonCallerSp);
    ntr::nitro::restore_stack_context(c);
}

// The frontend features below were written for another game and are inert until EoS versions exist.
namespace cfie {
void queue_sound(uint16_t) {}
MovieState movie() { return {}; }
bool select_release(const std::string& game_code) { return game_code == "C2SP"; }

void* find_hook(const char* name) {
    static const struct {
        const char* name;
        void* fn;
    } kHooks[] = {
        {"eos_os_irq_handler", reinterpret_cast<void*>(&eos_os_irq_handler)},
        {"eos_ground_camera", reinterpret_cast<void*>(&eos_ground_camera)},
        {"eos_map_render_1", reinterpret_cast<void*>(&eos_map_render_1)},
        {"eos_map_render_1w", reinterpret_cast<void*>(&eos_map_render_1w)},
        {"eos_map_render_2", reinterpret_cast<void*>(&eos_map_render_2)},
        {"eos_map_render_2w", reinterpret_cast<void*>(&eos_map_render_2w)},
        {"eos_dungeon_tasks_reset", reinterpret_cast<void*>(&eos_dungeon_tasks_reset)},
        {"eos_dungeon_task_init", reinterpret_cast<void*>(&eos_dungeon_task_init)},
        {"eos_dungeon_tasks_dispatch", reinterpret_cast<void*>(&eos_dungeon_tasks_dispatch)},
        {"eos_dungeon_task_yield", reinterpret_cast<void*>(&eos_dungeon_task_yield)},
        {"ntr_nitro_save_context", reinterpret_cast<void*>(&ntr_nitro_save_context)},
        {"ntr_nitro_load_context", reinterpret_cast<void*>(&ntr_nitro_load_context)},
        {"ntr_nitro_init_context", reinterpret_cast<void*>(&ntr_nitro_init_context)},
    };
    for (const auto& h : kHooks)
        if (std::strcmp(h.name, name) == 0) return h.fn;
    return nullptr;
}
}  // namespace cfie
