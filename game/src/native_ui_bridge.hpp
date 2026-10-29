#pragma once
#include "native_ui_model.hpp"
struct NtrCpu;
namespace ntr { class Runtime; }
namespace eos::native_ui {
void lifecycle_new(NtrCpu* cpu);
void lifecycle_slot(int slot);
void lifecycle_reset();
std::shared_ptr<const Snapshot> capture(ntr::Runtime& runtime, uint64_t frame);
}
