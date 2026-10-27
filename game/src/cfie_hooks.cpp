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
}  // namespace

extern "C" void eos_os_irq_handler(NtrCpu* c) { ntr::nitro::irq_handler(c, kOsIrqTable, kReturnFromInterrupt); }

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
        {"ntr_nitro_save_context", reinterpret_cast<void*>(&ntr_nitro_save_context)},
        {"ntr_nitro_load_context", reinterpret_cast<void*>(&ntr_nitro_load_context)},
        {"ntr_nitro_init_context", reinterpret_cast<void*>(&ntr_nitro_init_context)},
    };
    for (const auto& h : kHooks)
        if (std::strcmp(h.name, name) == 0) return h.fn;
    return nullptr;
}
}  // namespace cfie
