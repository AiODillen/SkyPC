// Game-specific glue for the hooks listed in game/config/<release>/hooks.txt (CFIE: USA, CFIP: Europe).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <string>

#include "cfie_game.hpp"
#include "ntr/nitro.h"
#include "ntr/recomp.h"

namespace cfie {
GameEvents events;
OnlineBuffer online_buffer = OnlineBuffer::Low;
bool fast_saving = true;
AnalogMovement analog_movement = AnalogMovement::SinglePlayer;
uint16_t aspect = 0x1555;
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
void request_spell(int) {}
int spell_element() { return -1; }
uint64_t spell_ticks() { return 0; }
MovieState movie() { return {}; }
bool select_release(const std::string& game_code) { return game_code == "C2SP"; }

void* find_hook(const char* name) {
    static const struct {
        const char* name;
        void* fn;
    } kHooks[] = {
        {"eos_os_irq_handler", reinterpret_cast<void*>(&eos_os_irq_handler)},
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
