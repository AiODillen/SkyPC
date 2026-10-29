// Passive EU discovery probes. Output contains game-derived data: keep it outside git.
#pragma once
#include <cstdint>
namespace ntr { class Runtime; }
struct NtrCpu;
namespace eos::observe {
void event(NtrCpu* cpu, const char* name);
void frame(ntr::Runtime& runtime, uint64_t frame);
}
