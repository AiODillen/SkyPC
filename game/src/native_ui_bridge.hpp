#pragma once
#include "native_ui_model.hpp"
struct NtrCpu;
namespace ntr { class Runtime; }
namespace eos::native_ui {
void lifecycle_new(NtrCpu* cpu);
void lifecycle_slot(int slot);
void lifecycle_clear(int slot);
void lifecycle_reset();
void glyph_completed(NtrCpu* cpu,const uint32_t* entry);
void clear_completed(NtrCpu* cpu,const uint32_t* entry);
void window_created(NtrCpu* cpu,const uint32_t* entry);
void icon_completed(NtrCpu* cpu,const uint32_t* entry);
void transfer_completed(NtrCpu* cpu,const uint32_t* entry);
std::shared_ptr<const Snapshot> capture(ntr::Runtime& runtime, uint64_t frame);
}
